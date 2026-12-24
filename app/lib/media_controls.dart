import 'dart:async';

import 'package:audio_service/audio_service.dart';

import 'speaker.dart';
import 'speakers.dart';

/// The media notification and lock-screen controls of the speaker that plays. The phone's
/// volume keys set the speaker's volume while it is the one shown.
///
/// Android allows starting this only while the app is visible, so it begins with a speaker
/// that plays then and lasts until the speaker has been quiet for [_giveUp].
class MediaControls extends BaseAudioHandler {
  static const _giveUp = Duration(minutes: 5);
  static const _step = 3;

  late final Speakers _speakers;
  Speaker? _shown, _dismissed;
  DateTime _lastPlaying = DateTime(0);
  bool _visible = false;

  static Future<MediaControls> start(Speakers speakers) async {
    final c = await AudioService.init(
      builder: MediaControls.new,
      config: const AudioServiceConfig(
        androidNotificationChannelId: 'org.ariaspeaker.aria.playing',
        androidNotificationChannelName: 'Now playing',
        androidNotificationIcon: 'drawable/ic_notification',
        // It could not become a foreground service again from the background.
        androidStopForegroundOnPause: false,
        androidResumeOnClick: false,
      ),
    );
    c._speakers = speakers;
    speakers.addListener(c._update);
    return c;
  }

  set visible(bool v) {
    _visible = v;
    if (v) _dismissed = null;
    _update();
  }

  void _update() {
    final now = DateTime.now();
    var s = _shown;
    if (s != null && _speakers.all.contains(s)) s = _lead(s);
    if (s != null && s.reachable && s.playing) _lastPlaying = now;
    if (s != null && (!_speakers.all.contains(s) || now.difference(_lastPlaying) > _giveUp || _over(s))) {
      _end();
      s = null;
    }
    if (_dismissed?.playing == false) _dismissed = null;
    if (_visible) {
      // The speaker on screen comes first. A paused one stays, so that it can be resumed.
      bool plays(Speaker x) => x.reachable && x.playing && x != _dismissed && _lead(x) == x;
      final open = _speakers.focus, focus = open == null ? null : _lead(open);
      if (focus != null && plays(focus)) {
        s = focus;
      } else if (s == null || (!s.playing && s != focus)) {
        s = _speakers.all.where(plays).firstOrNull ?? s;
      }
      if (s != null && s.playing) _lastPlaying = now;
    }
    _shown = _speakers.background = s;
    if (s != null) _show(s);
  }

  /// Of a group the leader is shown: the others have no controls.
  Speaker _lead(Speaker s) => s.status?.source == 'sync' ? _speakers.leaderOf(s) ?? s : s;

  /// Nothing left that could be resumed.
  bool _over(Speaker s) => s.reachable && !s.status!.active;

  void _show(Speaker s) {
    final d = describe(s), c = s.status!.controls;
    final item = MediaItem(
      id: s.address,
      title: d.title,
      artist: d.subtitle.isEmpty ? s.name : d.subtitle,
      album: s.name,
      duration: c.duration == Duration.zero ? null : c.duration,
    );
    final old = mediaItem.value;
    if (old != item || old?.title != item.title || old?.artist != item.artist || old?.duration != item.duration) {
      mediaItem.add(item);
    }

    final state = PlaybackState(
      controls: [
        if (c.prev) MediaControl.skipToPrevious,
        if (c.available) s.playing ? MediaControl.pause : MediaControl.play,
        if (c.next) MediaControl.skipToNext,
      ],
      androidCompactActionIndices: [
        for (var i = 0; i < (c.available ? 1 : 0) + (c.prev ? 1 : 0) + (c.next ? 1 : 0); i++) i,
      ],
      systemActions: {if (c.seek) MediaAction.seek},
      processingState: AudioProcessingState.ready,
      playing: s.playing,
      updatePosition: c.position,
    );
    final was = playbackState.value;
    final same =
        was.processingState == state.processingState &&
        was.playing == state.playing &&
        was.controls.length == state.controls.length &&
        was.systemActions.length == state.systemActions.length &&
        (was.position - state.updatePosition).abs() < const Duration(seconds: 2);
    if (!same) playbackState.add(state);

    final volume = RemoteAndroidPlaybackInfo(
      volumeControlType: AndroidVolumeControlType.absolute,
      maxVolume: 100,
      volume: s.muted ? 0 : s.volume,
    );
    if (androidPlaybackInfo.valueOrNull != volume) androidPlaybackInfo.add(volume);
  }

  void _end() {
    _shown = _speakers.background = null;
    playbackState.add(PlaybackState());
  }

  @override
  Future<void> play() async => _shown?.playing == false ? _shown!.playPause() : null;
  @override
  Future<void> pause() async => _shown?.playing == true ? _shown!.playPause() : null;
  @override
  Future<void> skipToNext() async => _shown?.next();
  @override
  Future<void> skipToPrevious() async => _shown?.previous();
  @override
  Future<void> seek(Duration position) async => _shown?.seek(position);

  @override
  Future<void> androidSetRemoteVolume(int volumeIndex) async => _shown?.setVolume(volumeIndex);

  @override
  Future<void> androidAdjustRemoteVolume(AndroidVolumeDirection direction) async {
    final s = _shown;
    if (s == null || direction == AndroidVolumeDirection.same) return;
    if (s.muted) s.setMuted(false);
    s.setVolume(s.volume + (direction == AndroidVolumeDirection.raise ? _step : -_step));
  }

  /// Swiped away: leave the speaker playing, and stay away until it pauses or the app opens.
  @override
  Future<void> stop() async {
    _dismissed = _shown;
    _end();
  }

  @override
  Future<void> onNotificationDeleted() => stop();
}
