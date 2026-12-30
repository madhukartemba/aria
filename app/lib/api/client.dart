import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:http/http.dart' as http;
import 'package:http/io_client.dart';

import '../firmware.dart';
import 'eq.dart';
import 'status.dart';

/// Something went wrong; [message] is written for people.
class AriaException implements Exception {
  const AriaException(this.message, {this.unreachable = false});

  final String message;

  /// The speaker did not answer at all.
  final bool unreachable;

  @override
  String toString() => message;
}

/// The HTTP API of one speaker (firmware/main/control.c).
class AriaClient {
  AriaClient(this.host, {this.port = 80, http.Client? client, this.patience = const Duration(seconds: 5)})
    : _http = client ?? _defaultClient();

  final String host;
  final int port;
  final http.Client _http;

  /// How long to wait for an ordinary answer.
  final Duration patience;

  /// The speaker serves one request at a time and has few sockets: use only one, and give
  /// it back before the server closes it.
  static http.Client _defaultClient() => IOClient(
    HttpClient()
      ..connectionTimeout = const Duration(seconds: 3)
      ..maxConnectionsPerHost = 1
      ..idleTimeout = const Duration(seconds: 4),
  );

  void close() => _http.close();

  Future<Status> status() async => Status.fromJson(_object(await _send('GET', '/status')));

  /// Sets the volume, 0 to 100.
  Future<void> setVolume(int level) => _send('GET', '/volume', query: {'level': '${level.clamp(0, 100)}'});

  Future<void> setMute(bool on) => _send('GET', '/mute', query: {'on': on ? '1' : '0'});

  Future<void> playPause() => _control({'cmd': 'playpause'});
  Future<void> next() => _control({'cmd': 'next'});
  Future<void> previous() => _control({'cmd': 'prev'});
  Future<void> seek(Duration to) => _control({'cmd': 'seek', 'ms': '${to.inMilliseconds}'});

  /// An AirPlay sender may take some seconds to answer the speaker.
  Future<void> _control(Map<String, String> query) =>
      _send('POST', '/api/control', query: query, timeout: const Duration(seconds: 10));

  Future<Eq> eq() async => _eq(await _send('GET', '/api/eq'));
  Future<Eq> setEq(Eq eq) async => _eq(await _send('POST', '/api/eq', body: eq.toText()));

  Future<Group> group() async => Group.fromJson(_object(await _send('GET', '/api/group')));

  /// Makes the speakers at these addresses play along, and only them.
  Future<Group> setGroup(Iterable<String> addresses) async =>
      Group.fromJson(_object(await _send('POST', '/api/group', body: addresses.join(' '))));

  /// The saved groups as the speaker keeps them (`SavedList`).
  Future<String> savedGroups() => _send('GET', '/api/groups');

  /// It refuses a list that is older than its own.
  Future<void> setSavedGroups(String text) => _send('POST', '/api/groups', body: text);

  /// Line-in reaches the group with a low delay ([Group.low]).
  Future<Group> setLowDelay(bool on) async =>
      Group.fromJson(_object(await _send('POST', '/api/group', query: {'low': on ? '1' : '0'})));

  /// Renames the speaker and returns the name it has now.
  Future<String> rename(String name) async {
    final problem = nameProblem(name);
    if (problem != null) throw AriaException(problem);
    return _object(await _send('POST', '/name', body: name.trim()))['name'] as String? ?? name;
  }

  Future<void> setChime(bool on) => _send('POST', '/api/chime', query: {'on': on ? '1' : '0'});

  Future<void> setLineIn(bool on) => _send('POST', '/api/linein', query: {'on': on ? '1' : '0'});

  Future<void> setMixLineIn(bool on) => _send('POST', '/api/linein', query: {'mix': on ? '1' : '0'});

  Future<void> setOptical(bool on) => _send('POST', '/api/optical', query: {'on': on ? '1' : '0'});

  /// How late the sound of what is connected to the speaker's output is, 0 to 500 ms.
  Future<void> setOutputDelay(int ms) => _send('POST', '/api/delay', query: {'ms': '${ms.clamp(0, 500)}'});

  Future<void> setTouch(bool on) => _send('POST', '/api/touch', query: {'on': on ? '1' : '0'});
  Future<void> setTouchTurned(bool turned) => _send('POST', '/api/touch', query: {'turned': turned ? '1' : '0'});

  Future<void> setDisplayTurned(bool turned) => _send('POST', '/api/display', query: {'turned': turned ? '1' : '0'});
  Future<void> setAutoBrightness(bool on) => _send('POST', '/api/display', query: {'auto': on ? '1' : '0'});

  Future<void> setBluetooth(bool on) => _send('POST', '/api/bluetooth', query: {'on': on ? '1' : '0'});

  /// Headphones and Bluetooth speakers: the ones it remembers, then those it found.
  Future<List<Sink>> sinks() async {
    final list = _object(await _send('GET', '/api/bluetooth'))['sinks'];
    return [
      if (list is List)
        for (final s in list)
          if (s is Map<String, dynamic>) Sink.fromJson(s),
    ];
  }

  /// Looks for headphones for ten seconds. This and [playOn] turn Bluetooth on if needed, and cut off a phone.
  Future<void> searchSinks() => _send('POST', '/api/bluetooth', query: {'search': '1'});

  /// Plays on these headphones, or with null on the speaker itself again. [on]: whether Bluetooth stays on then.
  Future<void> playOn(String? id, {bool on = true}) =>
      _send('POST', '/api/bluetooth', query: {'connect': id ?? 'none', if (id == null && !on) 'on': '0'});

  Future<void> setPlaysHere(bool on) => _send('POST', '/api/bluetooth', query: {'here': on ? '1' : '0'});
  Future<void> forgetBluetooth() => _send('POST', '/api/bluetooth', query: {'forget': '1'});

  Future<void> setFollowsNoise(bool on) => _send('POST', '/api/mic', query: {'follow': on ? '1' : '0'});

  /// Plays a short sound and listens for it; the status has the result.
  Future<void> checkSound() => _send('POST', '/api/mic', query: {'check': '1'});
  Future<void> forgetBrightness() => _send('POST', '/api/display', query: {'forget': '1'});

  /// Lets new phones find and use the speaker for three minutes.
  Future<void> setPairing(bool open) => _send('POST', '/api/bluetooth', query: {'pair': open ? '1' : '0'});

  /// It never gets louder than this, 10 to 100.
  Future<void> setVolumeLimit(int level) => _send('POST', '/api/limit', query: {'volume': '${level.clamp(10, 100)}'});

  /// Which side of the music it plays ([Status.channel]).
  Future<void> setChannel(String channel) => _send('POST', '/api/channel', query: {'play': channel});

  Future<void> setBrightness(int percent) =>
      _send('POST', '/api/display', query: {'brightness': '${percent.clamp(1, 100)}'});

  /// The music fades out and pauses after this time; 0 turns the timer off.
  Future<void> setSleep(int minutes) => _send('POST', '/api/sleep', query: {'minutes': '$minutes'});

  Future<void> tone(int hertz, int ms) => _send('GET', '/tone', query: {'freq': '$hertz', 'ms': '$ms'});

  Future<void> restart() => _send('POST', '/api/reboot');

  Future<Firmware> firmware() async => Firmware.fromJson(_object(await _send('GET', '/api/update')));
  Future<Firmware> _update(String key, String value) async =>
      Firmware.fromJson(_object(await _send('POST', '/api/update', query: {key: value})));

  /// Looks for new firmware, in the background.
  Future<Firmware> checkFirmware() => _update('cmd', 'check');

  /// Installs the newest now, whatever plays, in the background.
  Future<Firmware> installFirmware() => _update('cmd', 'install');
  Future<Firmware> setAutoUpdate(bool on) => _update('auto', on ? '1' : '0');

  /// Networks the speaker sees, strongest first. It looks for some seconds.
  Future<List<WifiNetwork>> scanWifi() async {
    final list = _decode(await _send('GET', '/api/wifi/scan', timeout: const Duration(seconds: 15)));
    if (list is! List) throw _strange;
    return [for (final n in list) WifiNetwork.fromJson(n as Map<String, dynamic>)];
  }

  /// Makes the speaker try a network; [Status.join] tells how it went.
  Future<void> joinWifi(String ssid, String password) => _send(
    'POST',
    '/api/wifi',
    body:
        'ssid=${Uri.encodeQueryComponent(ssid)}'
        '&password=${Uri.encodeQueryComponent(password)}',
  );

  static const _strange = AriaException('This does not answer like an Aria');

  Future<String> _send(
    String method,
    String path, {
    Map<String, String>? query,
    String? body,
    Duration? timeout,
  }) async {
    // A request that is given up must be aborted: it would keep the only connection busy.
    final giveUp = Completer<void>();
    final timer = Timer(timeout ?? patience, giveUp.complete);
    final url = Uri(scheme: 'http', host: host, port: port, path: path, queryParameters: query);
    final request = http.AbortableRequest(method, url, abortTrigger: giveUp.future)..followRedirects = false;
    if (body != null) request.bodyBytes = utf8.encode(body);
    final http.Response response;
    try {
      response = await _http.send(request).then(http.Response.fromStream);
    } on Exception {
      throw const AriaException('Could not reach the speaker', unreachable: true);
    } finally {
      timer.cancel();
    }
    // Track names are cut at a fixed number of bytes, maybe inside a character.
    final text = utf8.decode(response.bodyBytes, allowMalformed: true);
    if (response.statusCode == 200) return text;
    final message = text.trim();
    final readable = message.isNotEmpty && message.length < 200 && !message.contains('<');
    throw AriaException(readable ? message : 'The speaker answered with error ${response.statusCode}');
  }

  static Object? _decode(String text) {
    try {
      return jsonDecode(text);
    } on FormatException {
      throw _strange;
    }
  }

  static Map<String, dynamic> _object(String text) {
    final j = _decode(text);
    if (j is! Map<String, dynamic>) throw _strange;
    return j;
  }

  static Eq _eq(String text) {
    try {
      return Eq.fromJson(_object(text));
    } on TypeError {
      throw _strange;
    }
  }
}

/// Why the speaker would refuse this name, or null.
String? nameProblem(String name) {
  final n = name.trim();
  if (n.isEmpty) return 'Enter a name';
  if (utf8.encode(n).length > 48) return 'This name is too long';
  if (n.codeUnits.any((c) => c < 0x20 || c == 0x7f)) return 'This name has characters that do not work';
  return null;
}

/// Why this cannot be a Wi-Fi password, or null.
String? passwordProblem(String password) {
  final n = utf8.encode(password).length;
  return n < 8 || n > 63 ? 'Wi-Fi passwords have 8 to 63 characters' : null;
}
