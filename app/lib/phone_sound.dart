import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'speaker.dart';

/// Plays what this phone's other apps play on a speaker (PhoneSound.kt, PhoneSoundService.kt).
class PhoneSound extends ChangeNotifier {
  PhoneSound(this._prefs);

  static const _channel = MethodChannel('aria/phone_sound');
  static const _key = 'phone_sound_explained', _lowKey = 'phone_sound_low';
  final SharedPreferences _prefs;

  /// From Android 10 on.
  bool supported = false;

  /// Android's questions are on the screen.
  bool asking = false;
  String? _to;
  Speaker? _asked;

  bool playsOn(Speaker s) => _to != null && _to == s.address;

  /// Whether the user has read what Android is about to ask.
  bool get explained => _prefs.getBool(_key) ?? false;

  /// As soon as possible, for videos and games, instead of half a second late and safe from gaps.
  /// The service takes the other way for a speaker that cannot do it.
  bool get low => _prefs.getBool(_lowKey) ?? false;

  Future<void> setLow(bool on) async {
    unawaited(_prefs.setBool(_lowKey, on));
    notifyListeners();
    if (_to != null) await _channel.invokeMethod('low', on);
  }

  /// It goes on without the app, so it may have started long ago.
  Future<void> look() async {
    _channel.setMethodCallHandler((call) async {
      if (call.method != 'changed') return;
      final a = call.arguments as Map<Object?, Object?>;
      _set(a['to'] as String?, a['problem'] as String?);
    });
    try {
      supported = await _channel.invokeMethod<bool>('supported') ?? false;
      _to = await _channel.invokeMethod<String>('to');
    } on MissingPluginException {
      supported = false;
    }
    notifyListeners();
  }

  Future<void> start(Speaker s) async {
    if (asking) return;
    asking = true;
    _asked = s;
    notifyListeners();
    try {
      final going = await _channel.invokeMethod<bool>('start', {
        'address': s.address,
        'host': s.host,
        'name': s.name,
        'low': low && s.status?.liveDelay != null,
      });
      if (going ?? false) unawaited(_prefs.setBool(_key, true));
    } on PlatformException catch (e) {
      s.problem.value = e.message;
    }
    asking = false;
    notifyListeners();
  }

  Future<void> stop() => _channel.invokeMethod('stop');

  void _set(String? to, String? problem) {
    _to = to;
    if (problem != null) _asked?.problem.value = problem;
    unawaited(_asked?.refreshAfterChange());
    notifyListeners();
  }
}
