/// What `GET /status` says about a speaker (status_get() in firmware/main/control.c).
///
/// Fields that an older firmware does not send get a harmless default.
class Status {
  Status({
    this.name = '',
    this.id = '',
    this.state = '',
    this.source = '',
    this.volume = 0,
    this.muted = false,
    this.paused = false,
    this.title = '',
    this.artist = '',
    this.album = '',
    this.airplayName = '',
    this.syncLeader = '',
    this.usbHost = '',
    this.group,
    this.format = '',
    this.sampleRate = 0,
    this.bits = 0,
    this.kbps = 0,
    this.heardAfter = 0,
    this.controls = const Controls(),
    this.eqOn = false,
    this.chime,
    this.lineIn,
    this.mixLineIn,
    this.optical,
    this.outputDelay,
    this.volumeLimit,
    this.channel,
    this.liveDelay,
    this.sleep,
    this.brightness,
    this.ip = '',
    this.ssid = '',
    this.setupAp = '',
    this.join = '',
    this.joinReason = 0,
    this.rssi = 0,
    this.version = '',
    this.newFirmware = '',
    this.updateState = '',
    this.updateProgress = 0,
  });

  factory Status.fromJson(Map<String, dynamic> j) {
    final track = _map(j['track']), display = _map(j['display']);
    final airplay = _text(j['airplay_name']);
    return Status(
      name: _text(j['name']),
      id: _text(j['id']),
      state: _text(j['state']),
      source: _text(j['source']),
      volume: _int(j['volume']).clamp(0, 100),
      muted: j['muted'] == true,
      paused: j['paused'] == true,
      title: _text(track['title']),
      artist: _text(track['artist']),
      album: _text(track['album']),
      airplayName: airplay.isEmpty ? _text(j['airplay_client']) : airplay,
      syncLeader: _text(_map(j['sync'])['leader']),
      usbHost: _text(_map(j['usb'])['host']),
      group: j['group'] is int ? j['group'] as int : null,
      format: _text(_map(j['dlna'])['format']),
      sampleRate: _int(j['sample_rate']),
      bits: _int(j['bits']),
      kbps: _int(j['kbps']),
      heardAfter: _int(j['heard_ms']),
      controls: Controls.fromJson(_map(j['control'])),
      eqOn: j['eq'] == true,
      chime: _flag(j['chime']),
      lineIn: _flag(_map(j['linein'])['enabled']),
      mixLineIn: _flag(_map(j['linein'])['mix']),
      optical: _flag(j['optical']),
      outputDelay: j['delay_ms'] is int ? j['delay_ms'] as int : null,
      volumeLimit: j['volume_limit'] is int ? (j['volume_limit'] as int).clamp(10, 100) : null,
      channel: j['channel'] is String ? j['channel'] as String : null,
      liveDelay: _map(j['live'])['active'] is bool ? _int(_map(j['live'])['delay_ms']) : null,
      sleep: j['sleep_s'] is int ? Duration(seconds: j['sleep_s'] as int) : null,
      brightness: display['present'] == true ? _int(display['brightness']).clamp(1, 100) : null,
      ip: _text(j['ip']),
      ssid: _text(j['ssid']),
      setupAp: _text(j['setup_ap']),
      join: _text(j['join']),
      joinReason: _int(j['join_reason']),
      rssi: _int(j['rssi']),
      version: _text(j['version']),
      newFirmware: _text(_map(j['update'])['newer']),
      updateState: _text(_map(j['update'])['state']),
      updateProgress: _int(_map(j['update'])['progress']),
    );
  }

  final String name;

  /// Never changes, unlike name and address. Empty with older firmware.
  final String id;

  /// `idle`, `buffering` or `playing`.
  final String state;

  /// `airplay`, `dlna`, `tcp`, `phone`, `usb`, `linein`, `sync`, or empty when nothing has the speaker.
  final String source;
  final int volume;
  final bool muted, paused;
  final String title, artist, album;
  final String airplayName, syncLeader, format;

  /// What is on the USB port: `macos`, or `other` for Android, Windows and Linux.
  final String usbHost;

  /// How many other speakers play along with this one; null when the firmware cannot do that.
  final int? group;
  final int sampleRate, bits;

  /// The bitrate of the music as it comes to the speaker; 0 when it is not known.
  final int kbps;

  /// How many milliseconds after it comes in line-in, USB or a phone's sound is heard, as measured; 0 for others.
  final int heardAfter;
  final Controls controls;
  final bool eqOn;

  /// Null when the firmware does not have it.
  final bool? chime, optical;

  /// How much later its sound is heard because of what is connected to its output, in milliseconds: a
  /// group makes up for it. Null when the firmware cannot do that.
  final int? outputDelay;

  /// It never gets louder than this. Null when the firmware cannot do that.
  final int? volumeLimit;

  /// `stereo`, `left`, `right` or `mono`. Left and right only count while others play along. Null when the
  /// firmware cannot do that.
  final String? channel;

  /// Whether it listens to its line-in, and adds that to other music instead of taking turns; null
  /// without one.
  final bool? lineIn, mixLineIn;

  /// How late a phone's sound is that comes with a low delay, in milliseconds; 0 when none does, null
  /// when the firmware cannot do that.
  final int? liveDelay;

  /// Until the sleep timer pauses the music, zero when it is off; null when the firmware has none.
  final Duration? sleep;

  /// Null when the speaker has no display.
  final int? brightness;
  final String ip, ssid, setupAp, version;

  /// The version it could be updated to, or empty; the rest is in `Firmware`.
  final String newFirmware, updateState;
  final int updateProgress;

  bool get updating => updateState == 'loading' || updateState == 'restarting';

  /// `idle`, `trying`, `ok` or `failed`: the network change asked for last.
  final String join;
  final int joinReason, rssi;

  /// Sound is coming out.
  bool get playing => controls.available ? controls.playing : state == 'playing' && !paused;

  /// Something is playing or can be resumed.
  bool get active => source.isNotEmpty || controls.available;

  String get activeSource => source.isNotEmpty ? source : controls.source;
}

/// What play/pause, next, previous and seek act on.
class Controls {
  const Controls({
    this.source = '',
    this.playing = false,
    this.next = false,
    this.prev = false,
    this.seek = false,
    this.position = Duration.zero,
    this.duration = Duration.zero,
  });

  factory Controls.fromJson(Map<String, dynamic> j) => Controls(
    source: _text(j['source']),
    playing: j['playing'] == true,
    next: j['next'] == true,
    prev: j['prev'] == true,
    seek: j['seek'] == true,
    position: Duration(milliseconds: _int(j['pos_ms'])),
    duration: Duration(milliseconds: _int(j['dur_ms'])),
  );

  final String source;
  final bool playing, next, prev, seek;
  final Duration position;

  /// Zero when unknown.
  final Duration duration;

  bool get available => source.isNotEmpty;
}

/// The speakers that play along with one, its leader (group_json() in firmware/main/group.c).
class Group {
  const Group({this.max = 0, this.members = const [], this.low, this.direct = false});

  factory Group.fromJson(Map<String, dynamic> j) => Group(
    max: _int(j['max']),
    members: [
      if (j['members'] case final List<dynamic> list)
        for (final m in list) GroupMember.fromJson(_map(m)),
    ],
    low: _flag(j['low']),
    direct: j['direct'] == true,
  );

  /// How many there can be.
  final int max;
  final List<GroupMember> members;

  /// Whether line-in may go straight to the members, with a low delay. Null when the firmware cannot do that.
  final bool? low;

  /// Whether it does, or would if something played: all members are in reach.
  final bool direct;
}

class GroupMember {
  const GroupMember({this.address = '', this.id = '', this.state = '', this.coded = false});

  factory GroupMember.fromJson(Map<String, dynamic> j) => GroupMember(
    address: _text(j['address']),
    id: _text(j['id']),
    state: _text(j['state']),
    coded: j['coded'] == true,
  );

  /// Empty while the leader is looking for its new one.
  final String address;
  final String id;

  /// `playing`, `ready` (nothing plays, or it plays something of its own) or `away`.
  final String state;

  /// It gets the sound compressed, since the Wi-Fi to it is weak.
  final bool coded;
}

/// A network the speaker can see.
class WifiNetwork {
  WifiNetwork(this.ssid, this.rssi, this.secure);

  factory WifiNetwork.fromJson(Map<String, dynamic> j) =>
      WifiNetwork(_text(j['ssid']), _int(j['rssi']), j['secure'] != false);

  final String ssid;
  final int rssi;
  final bool secure;
}

bool? _flag(Object? v) => v is bool ? v : null;
String _text(Object? v) => v is String ? v : '';
int _int(Object? v) => v is num && v.isFinite ? v.toInt() : 0;
Map<String, dynamic> _map(Object? v) => v is Map<String, dynamic> ? v : const {};
