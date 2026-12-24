import 'package:flutter/services.dart';

/// Brings the phone onto a new speaker's own network, "Aria-Setup-XXXX", and back
/// (SetupWifi.kt). Only this app's traffic goes there.
class SetupWifi {
  const SetupWifi();

  static const _channel = MethodChannel('aria/setup_wifi');

  /// Android lists the setup networks around and the user picks one. False when none was
  /// picked, or when this Android version cannot do it (before 10).
  Future<bool> pick() async => await _channel.invokeMethod<bool>('pick') ?? false;

  /// The user has joined the network in the phone's settings: use it although it has no
  /// internet.
  Future<bool> useCurrent() async => await _channel.invokeMethod<bool>('useCurrent') ?? false;

  Future<void> leave() => _channel.invokeMethod('leave');
}
