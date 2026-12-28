import 'dart:async';

import 'package:flutter/foundation.dart';

import 'api/client.dart';
import 'api/eq.dart';
import 'api/status.dart';

/// A setting that the user drags: one request at a time, the newest value always goes last.
/// [value] is what to show until the speaker's own answer has caught up.
class Dragged<T extends Object> {
  Dragged(this._send, this._changed);

  final Future<void> Function(T) _send;
  final void Function(AriaException?) _changed;
  T? value;
  T? _next;
  bool _busy = false;
  int _version = 0;

  Future<void> set(T v) async {
    value = _next = v;
    _version++;
    _changed(null);
    if (_busy) return;
    _busy = true;
    AriaException? error;
    try {
      while (_next != null) {
        final v = _next!;
        _next = null;
        await _send(v);
      }
    } on AriaException catch (e) {
      _next = value = null;
      error = e;
    }
    _busy = false;
    _changed(error);
  }

  /// Call before asking for the status, and the result after it: a status asked for after
  /// the last change has it.
  void Function() catchUp() {
    final v = _version, settled = !_busy;
    return () {
      if (settled && v == _version) value = null;
    };
  }
}

/// One speaker: where it is, what it last said, and what the user just asked of it.
class Speaker extends ChangeNotifier {
  Speaker(this._name, this.client, {this._id = ''});

  AriaClient client;
  String _name;
  String _id;

  /// The name it announces itself with: another one than [name] if that was taken.
  String service = '';
  Status? status;

  /// What it plays as `tcp` or `phone` is the sound of this phone (PhoneSound).
  bool playsPhone = false;

  /// Null until it has answered or failed to.
  bool? online;
  int _failures = 0;
  Future<void>? _refreshing;
  bool _commanding = false, _disposed = false;

  bool? _wantPlaying;
  DateTime _wantUntil = DateTime(0);

  /// The last thing that went wrong, for a message; whoever shows it clears it.
  final problem = ValueNotifier<String?>(null);

  String get name => status?.name.isNotEmpty == true ? status!.name : _name;

  /// Fixed ID; empty until a speaker with new enough firmware has answered.
  String get id => _id;
  String get host => client.host;
  int get port => client.port;
  String get address => port == 80 ? host : '$host:$port';

  late final _volume = Dragged<int>((v) => client.setVolume(v), _settingChanged);
  late final _muted = Dragged<bool>((v) => client.setMute(v), _settingChanged);
  late final _brightness = Dragged<int>((v) => client.setBrightness(v), _settingChanged);
  late final _chime = Dragged<bool>((v) => client.setChime(v), _settingChanged);
  late final _lineIn = Dragged<bool>((v) => client.setLineIn(v), _settingChanged);
  late final _mixLineIn = Dragged<bool>((v) => client.setMixLineIn(v), _settingChanged);
  late final _optical = Dragged<bool>((v) => client.setOptical(v), _settingChanged);
  late final _outputDelay = Dragged<int>((v) => client.setOutputDelay(v), _settingChanged);

  late final _touch = Dragged<bool>((v) => client.setTouch(v), _settingChanged);
  late final _touchTurned = Dragged<bool>((v) => client.setTouchTurned(v), _settingChanged);
  late final _displayTurned = Dragged<bool>((v) => client.setDisplayTurned(v), _settingChanged);
  late final _autoBrightness = Dragged<bool>((v) => client.setAutoBrightness(v), _settingChanged);
  late final _bluetooth = Dragged<bool>((v) => client.setBluetooth(v), _settingChanged);
  late final _playsHere = Dragged<bool>((v) => client.setPlaysHere(v), _settingChanged);
  late final _followsNoise = Dragged<bool>((v) => client.setFollowsNoise(v), _settingChanged);
  late final _pairing = Dragged<bool>((v) => client.setPairing(v), _settingChanged);

  int get volume => _volume.value ?? status?.volume ?? 0;
  bool get muted => _muted.value ?? status?.muted ?? false;
  int? get brightness => status?.brightness == null ? null : _brightness.value ?? status!.brightness;
  bool? get chime => status?.chime == null ? null : _chime.value ?? status!.chime;
  bool? get lineIn => status?.lineIn == null ? null : _lineIn.value ?? status!.lineIn;
  bool? get mixLineIn => status?.mixLineIn == null ? null : _mixLineIn.value ?? status!.mixLineIn;
  bool? get optical => status?.optical == null ? null : _optical.value ?? status!.optical;
  int? get outputDelay => status?.outputDelay == null ? null : _outputDelay.value ?? status!.outputDelay;

  bool? get touch => status?.touch == null ? null : _touch.value ?? status!.touch;
  bool get touchTurned => _touchTurned.value ?? status?.touchTurned ?? false;

  bool? get displayTurned => status?.displayTurned == null ? null : _displayTurned.value ?? status!.displayTurned;
  bool? get autoBrightness => status?.autoBrightness == null ? null : _autoBrightness.value ?? status!.autoBrightness;
  bool? get bluetooth => status?.bluetooth == null ? null : _bluetooth.value ?? status!.bluetooth;

  bool get playsHere => _playsHere.value ?? status?.playsHere ?? false;
  bool? get followsNoise => status?.followsNoise == null ? null : _followsNoise.value ?? status!.followsNoise;

  /// Right after a press, what was asked for: the sender takes a moment.
  bool get playing =>
      _wantPlaying != null && DateTime.now().isBefore(_wantUntil) ? _wantPlaying! : status?.playing ?? false;

  bool get reachable => online ?? false;

  void setVolume(int v) => unawaited(_volume.set(v.clamp(0, 100)));
  void setMuted(bool v) => unawaited(_muted.set(v));
  void setBrightness(int v) => unawaited(_brightness.set(v.clamp(1, 100)));
  void setChime(bool v) => unawaited(_chime.set(v));
  void setLineIn(bool v) => unawaited(_lineIn.set(v));
  void setMixLineIn(bool v) => unawaited(_mixLineIn.set(v));
  void setOptical(bool v) => unawaited(_optical.set(v));
  void setTouch(bool v) => unawaited(_touch.set(v));
  void setTouchTurned(bool v) => unawaited(_touchTurned.set(v));
  void setDisplayTurned(bool v) => unawaited(_displayTurned.set(v));
  void setAutoBrightness(bool v) => unawaited(_autoBrightness.set(v));
  void setBluetooth(bool v) => unawaited(_bluetooth.set(v));
  void setPlaysHere(bool v) => unawaited(_playsHere.set(v));
  void setFollowsNoise(bool v) => unawaited(_followsNoise.set(v));
  void setPairing(bool v) => unawaited(_pairing.set(v));
  void setOutputDelay(int v) => unawaited(_outputDelay.set(v.clamp(0, 500)));

  Future<void> playPause() {
    if (_commanding) return Future.value();
    _wantPlaying = !playing;
    _wantUntil = DateTime.now().add(const Duration(seconds: 4));
    _notify();
    return _command(client.playPause);
  }

  Future<void> next() => _command(client.next);
  Future<void> previous() => _command(client.previous);
  Future<void> seek(Duration to) => _command(() => client.seek(to));

  Future<void> _command(Future<void> Function() send) async {
    if (_commanding) return;
    _commanding = true;
    try {
      await send();
    } on AriaException catch (e) {
      _wantPlaying = null;
      _report(e);
    }
    _commanding = false;
    await refreshAfterChange();
  }

  Future<void> rename(String name) async {
    _name = await client.rename(name);
    await refreshAfterChange();
  }

  Future<void> setSleep(int minutes) => _try(() => client.setSleep(minutes));
  Future<void> restart() => _try(client.restart);
  Future<void> searchSinks() => _try(client.searchSinks);
  Future<void> playOn(String? id, {bool on = true}) => _try(() => client.playOn(id, on: on));
  Future<void> forgetBluetooth() => _try(client.forgetBluetooth);
  Future<void> checkSound() => _try(client.checkSound);
  Future<void> forgetBrightness() => _try(client.forgetBrightness);

  /// Two notes, to hear which speaker this is.
  Future<void> playSound() async {
    if (muted || volume == 0) return _report(AriaException('$name is ${muted ? 'muted' : 'turned all the way down'}'));
    await _try(() async {
      await client.tone(660, 250);
      await client.tone(880, 450);
    });
  }

  Future<void> _try(Future<void> Function() send) async {
    try {
      await send();
    } on AriaException catch (e) {
      return _report(e);
    }
    await refreshAfterChange();
  }

  Future<Eq> eq() => client.eq();
  Future<Eq> setEq(Eq eq) => client.setEq(eq);

  /// Asks for the status, unless that is going on already.
  Future<void> refresh() => _refreshing ??= _ask().whenComplete(() => _refreshing = null);

  /// A status asked for before the change would not have it.
  Future<void> refreshAfterChange() async {
    await _refreshing;
    await refresh();
  }

  /// One lost answer does not yet make a speaker unreachable.
  Future<void> _ask() async {
    if (_disposed) return;
    final from = client;
    final caughtUp = [
      for (final d in [
        _volume,
        _muted,
        _brightness,
        _chime,
        _lineIn,
        _mixLineIn,
        _optical,
        _outputDelay,
        _touch,
        _touchTurned,
        _displayTurned,
        _autoBrightness,
        _bluetooth,
        _pairing,
        _playsHere,
        _followsNoise,
      ])
        d.catchUp(),
    ];
    try {
      final s = await from.status();
      if (from == client) {
        status = s;
        if (s.id.isNotEmpty) _id = s.id;
        online = true;
        _failures = 0;
        for (final f in caughtUp) {
          f();
        }
        if (_wantPlaying == s.playing) _wantPlaying = null;
      }
    } on AriaException {
      if (from == client && (++_failures >= 2 || online == null)) online = false;
    }
    _notify();
  }

  /// Whether anything answers at its address right now.
  Future<bool> answers() async {
    try {
      await client.status();
      return true;
    } on AriaException {
      return false;
    }
  }

  /// The speaker has a new address.
  void moveTo(AriaClient c) {
    client.close();
    client = c;
    online = null;
    _failures = 0;
    _notify();
  }

  void _settingChanged(AriaException? e) {
    if (e != null) _report(e);
    _notify();
  }

  void _report(AriaException e) {
    if (!_disposed) problem.value = e.message;
  }

  void _notify() {
    if (!_disposed) notifyListeners();
  }

  @override
  void dispose() {
    _disposed = true;
    client.close();
    problem.dispose();
    super.dispose();
  }
}

/// What to show as "now playing", in the words of the web app. [leader] is the speaker that
/// this one plays along with (Speakers.leaderOf).
({String source, String title, String subtitle}) describe(Speaker speaker, [Speaker? leader]) {
  final s = speaker.status;
  if (s?.source == 'sync' && leader?.status != null) {
    final d = describe(leader!);
    return (source: 'With ${leader.name}', title: d.title, subtitle: d.subtitle);
  }
  if (s == null || !s.active) {
    return (source: 'Ready', title: 'Nothing playing', subtitle: 'Waiting for AirPlay, DLNA or USB');
  }
  final by = [s.artist, s.album].where((t) => t.isNotEmpty).join(' — ');
  final (source, title, subtitle) = switch (s.activeSource) {
    'airplay' => (
      'AirPlay',
      s.title.isEmpty ? 'Streaming' : s.title,
      by.isEmpty && s.airplayName.isNotEmpty ? 'from ${s.airplayName}' : by,
    ),
    'dlna' => ('DLNA', s.title.isEmpty ? 'Playing' : s.title, by),
    'usb' when s.usbHost != 'macos' => ('USB', 'Playing over USB', ''),
    'usb' => ('USB', 'Your computer', 'Playing over USB'),
    'bluetooth' => (
      'Bluetooth',
      s.title.isEmpty ? 'Streaming' : s.title,
      by.isEmpty && s.bluetoothName.isNotEmpty ? 'from ${s.bluetoothName}' : by,
    ),
    'linein' => ('Line-in', 'What is plugged in', ''),
    'tcp' || 'phone' when speaker.playsPhone => ('This phone', 'Your apps', 'Pick the music in any of them'),
    'phone' => ('Phone', "A phone's sound", ''),
    'tcp' => ('Stream', 'Sound from the network', ''),
    'sync' => ('Group', 'Playing together', 'In time with ${s.syncLeader}'),
    final other => (other, 'Playing', ''),
  };
  final state = !speaker.playing && s.state != 'buffering'
      ? ' · paused'
      : s.state == 'buffering'
      ? ' · buffering'
      : '';
  return (source: '$source$state', title: title, subtitle: subtitle);
}
