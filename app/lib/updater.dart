import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:crypto/crypto.dart';
import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';
import 'package:http/http.dart' as http;
import 'package:shared_preferences/shared_preferences.dart';

/// "1.10.0" is newer than "1.9.3". Anything else than three numbers is not newer than anything.
bool isNewer(String version, String than) {
  List<int>? parts(String s) =>
      RegExp(r'^\d{1,6}\.\d{1,6}\.\d{1,6}$').hasMatch(s) ? s.split('.').map(int.parse).toList() : null;
  final a = parts(version), b = parts(than);
  if (a == null || b == null) return false;
  for (var i = 0; i < 3; i++) {
    if (a[i] != b[i]) return a[i] > b[i];
  }
  return false;
}

/// What app-manifest.json of a release says; made by tools/release_app.sh.
class AppRelease {
  const AppRelease({required this.version, required this.sha256, required this.size, required this.changes});

  /// Null when it is not a manifest of this app.
  static AppRelease? read(String text) {
    try {
      final j = jsonDecode(text) as Map<String, dynamic>;
      final version = j['version'] as String, sha = (j['sha256'] as String).toLowerCase(), size = j['size'] as int;
      if (j['app'] != 'aria' || !isNewer(version, '0.0.0') || !RegExp(r'^[0-9a-f]{64}$').hasMatch(sha) || size <= 0) {
        return null;
      }
      return AppRelease(version: version, sha256: sha, size: size, changes: (j['changes'] as List).cast<String>());
    } on FormatException {
      return null;
    } on TypeError {
      return null;
    }
  }

  final String version, sha256;
  final int size;
  final List<String> changes;
}

/// Finds newer versions of this app and installs them (Updater.kt). Android itself refuses one that
/// is not signed with the same key as this app.
class Updater extends ChangeNotifier {
  Updater(this._prefs, {http.Client Function()? connect}) : _connect = connect ?? http.Client.new;

  static const _channel = MethodChannel('aria/updater');
  static const _foundKey = 'update_found', _laterKey = 'update_later';

  /// While the app is open; it is one small file, which GitHub does not count.
  static const every = Duration(minutes: 15);

  /// Both lead to the manifest of the newest release; the second is for when the website is down.
  static const manifests = [
    'https://aria.madhukartemba.in/app.json',
    'https://github.com/madhukartemba/aria/releases/latest/download/app-manifest.json',
  ];

  static String apk(String version) => 'https://github.com/madhukartemba/aria/releases/download/app-v$version/Aria.apk';

  final SharedPreferences _prefs;
  final http.Client Function() _connect;

  /// Of this app; empty where it cannot update itself.
  String version = '';
  String _folder = '';
  AppRelease? _newest;
  bool checking = false;

  /// 0 to 1 while an update is being downloaded.
  double? progress;
  http.Client? _download;

  /// The update there is, if any.
  AppRelease? get update => _newest != null && isNewer(_newest!.version, version) ? _newest : null;

  /// Whether to point the user to it: not after "Later".
  bool get offered => update != null && _prefs.getString(_laterKey) != update!.version;

  Timer? _timer;
  DateTime? _asked;

  /// The app is on screen: see whether there is something new, now and then.
  void show() {
    unawaited(look());
    _timer ??= Timer.periodic(every, (_) => unawaited(check()));
  }

  void hide() {
    _timer?.cancel();
    _timer = null;
  }

  /// Not again within a minute, for someone who goes back and forth between apps.
  Future<void> look() async {
    if (version.isEmpty) {
      try {
        final about = await _channel.invokeMapMethod<String, String>('about');
        _folder = about!['folder']!;
        version = about['version']!;
      } on MissingPluginException {
        return;
      }
      _newest = AppRelease.read(_prefs.getString(_foundKey) ?? '');
      if (update == null) await _clear(); // the last one has been installed
      notifyListeners();
    }
    if (_asked == null || DateTime.now().difference(_asked!).abs() > const Duration(minutes: 1)) await check();
  }

  /// False when nobody could be asked.
  Future<bool> check() async {
    if (checking || version.isEmpty) return true;
    checking = true;
    _asked = DateTime.now();
    notifyListeners();
    final text = await _manifest();
    final found = AppRelease.read(text ?? '');
    if (found != null) {
      _newest = found;
      await _prefs.setString(_foundKey, text!);
    }
    checking = false;
    notifyListeners();
    return found != null;
  }

  Future<String?> _manifest() async {
    final client = _connect();
    try {
      for (final url in manifests) {
        try {
          final r = await client.get(Uri.parse(url)).timeout(const Duration(seconds: 15));
          final text = utf8.decode(r.bodyBytes, allowMalformed: true);
          if (r.statusCode == 200 && AppRelease.read(text) != null) return text;
        } on Exception {
          // The next one.
        }
      }
      return null;
    } finally {
      client.close();
    }
  }

  void later() {
    if (update != null) unawaited(_prefs.setString(_laterKey, update!.version));
    notifyListeners();
  }

  /// Downloads the update and opens Android's installer. Returns what went wrong, null if nothing
  /// did or the user has stopped it.
  Future<String?> install() async {
    final to = update;
    if (to == null || progress != null) return null;
    final file = File('$_folder/Aria-${to.version}.apk');
    progress = 0;
    notifyListeners();
    final client = _download = _connect();
    try {
      if (!await _isWhole(file, to)) {
        await _clear();
        await Directory(_folder).create(recursive: true);
        await _fetch(client, to, file);
        if (!await _isWhole(file, to)) {
          await _clear();
          return 'The download was damaged. Please try again.';
        }
      }
      if (_download != client) return null;
      await _channel.invokeMethod<void>('install', file.path);
      return null;
    } on PlatformException catch (e) {
      return e.message ?? 'Android could not open the installer';
    } on Exception {
      return _download == client ? 'The download failed. Is the phone online?' : null;
    } finally {
      client.close();
      _download = null;
      progress = null;
      notifyListeners();
    }
  }

  void stop() {
    final client = _download;
    _download = null;
    client?.close();
  }

  Future<void> _fetch(http.Client client, AppRelease to, File file) async {
    final r = await client.send(http.Request('GET', Uri.parse(apk(to.version)))).timeout(const Duration(seconds: 30));
    if (r.statusCode != 200) throw HttpException('${r.statusCode}');
    final out = file.openWrite();
    var got = 0;
    try {
      await out.addStream(
        r.stream.timeout(const Duration(seconds: 30)).map((part) {
          got += part.length;
          if (_download != client || got > to.size) throw const HttpException('stopped');
          final now = got / to.size;
          if (now - progress! >= .01 || got == to.size) {
            progress = now;
            notifyListeners();
          }
          return part;
        }),
      );
    } finally {
      await out.close();
    }
  }

  static Future<bool> _isWhole(File file, AppRelease r) async =>
      await file.exists() && await file.length() == r.size && '${await sha256.bind(file.openRead()).first}' == r.sha256;

  Future<void> _clear() async {
    final folder = Directory(_folder);
    if (await folder.exists()) await folder.delete(recursive: true);
  }
}
