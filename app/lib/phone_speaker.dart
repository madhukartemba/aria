import 'dart:async';
import 'dart:math';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'api/client.dart';
import 'api/status.dart';
import 'speaker.dart';

/// This phone as a speaker in a group (PhoneSpeaker.kt, PhoneSpeakerService.kt). It only plays
/// along: its volume is the phone's own, and it is not in the list of speakers.
class PhoneSpeaker extends ChangeNotifier {
  PhoneSpeaker(this._prefs);

  static const _channel = MethodChannel('aria/phone_speaker');
  static const _idKey = 'phone_speaker_id', _leaderKey = 'phone_speaker_leader', _addressKey = 'phone_speaker_address';
  final SharedPreferences _prefs;

  /// From Android 8 on.
  bool supported = false;
  bool running = false;

  /// Whether these two are known yet.
  bool asked = false;

  Completer<void>? _started;

  /// Told why it has ended by itself.
  void Function(String why)? onProblem;

  /// What the leader knows this phone by, as a speaker's MAC address; made up once.
  String get id {
    final known = _prefs.getString(_idKey);
    if (known != null) return known;
    final r = Random.secure();
    final id = '02${[for (var i = 0; i < 5; i++) r.nextInt(256).toRadixString(16).padLeft(2, '0')].join()}'
        .toUpperCase();
    unawaited(_prefs.setString(_idKey, id));
    return id;
  }

  /// This phone's address in the group, and its leader's; kept until it has left the group.
  String get address => _prefs.getString(_addressKey) ?? '';
  String get leader => _prefs.getString(_leaderKey) ?? '';

  bool playsWith(Speaker s) => running && leader == s.address;

  /// The address it had last, also after it has left: a group's leader may still name it.
  String _last = '';

  bool isMember(GroupMember m) => m.id.isNotEmpty
      ? m.id == _prefs.getString(_idKey)
      : m.address.isNotEmpty && (m.address == address || m.address == _last);

  /// It goes on without the app, so it may have started long ago, or ended meanwhile.
  Future<void> look() async {
    _channel.setMethodCallHandler((call) async {
      if (call.method != 'changed') return;
      final started = _started;
      if (call.arguments case final String why) {
        if (started == null) onProblem?.call(why);
        if (started?.isCompleted == false) started!.completeError(AriaException(why));
      } else if (started?.isCompleted == false) {
        started!.complete();
      }
      await _look();
    });
    await _look();
  }

  Future<void> _look() async {
    try {
      supported = await _channel.invokeMethod<bool>('supported') ?? false;
      running = await _channel.invokeMethod<bool>('running') ?? false;
    } on MissingPluginException {
      supported = running = false;
    }
    asked = true;
    notifyListeners();
  }

  bool get starting => _started != null;

  /// Gets ready to play what [s] sends. Returns the address it has to send to.
  Future<String> start(Speaker s) async {
    final started = _started = Completer<void>()..future.ignore();
    try {
      final at = await _channel.invokeMethod<String>('start', {'id': id, 'host': s.host, 'name': s.name});
      if (at == null) throw const AriaException('This phone cannot play along');
      await started.future.timeout(
        const Duration(seconds: 5),
        onTimeout: () => throw const AriaException('This phone cannot play along'),
      );
      await _look();
      await _prefs.setString(_addressKey, at);
      await _prefs.setString(_leaderKey, s.address);
      return at;
    } on PlatformException catch (e) {
      throw AriaException(e.message ?? 'This phone cannot play along');
    } finally {
      _started = null;
    }
  }

  Future<void> stop() async {
    await _channel.invokeMethod<void>('stop');
    await _look();
  }

  /// [s] leads its group now, and sends to it.
  Future<void> follow(Speaker s) async {
    await _prefs.setString(_leaderKey, s.address);
    notifyListeners();
  }

  /// The leader does not send to this phone any more.
  Future<void> left() async {
    _last = address;
    await _prefs.remove(_addressKey);
    await _prefs.remove(_leaderKey);
    notifyListeners();
  }
}
