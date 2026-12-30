/// New firmware of a speaker, which it finds and installs by itself (firmware/main/update.c).
class Firmware {
  Firmware.fromJson(Map<String, dynamic> j)
    : version = j['version'] as String? ?? '',
      newest = j['newest'] as String? ?? '',
      newer = j['newer'] == true,
      auto = j['auto'] == true,
      state = j['state'] as String? ?? '',
      progress = j['progress'] as int? ?? 0,
      error = j['error'] as String? ?? '',
      failed = j['failed'] as String? ?? '',
      quietHour = j['quiet_hour_utc'] as int? ?? -1,
      checked = (j['checked_s'] as int? ?? -1) >= 0,
      changes = [for (final c in j['changes'] as List? ?? const []) '$c'];

  final String version, newest;

  /// [newest] is not installed yet.
  final bool newer;

  /// It may install it by itself.
  final bool auto;

  /// `idle`, `checking`, `loading` or `restarting`, and how far the download is in percent.
  final String state;
  final int progress;

  /// Why the last attempt did not work, for people.
  final String error;

  /// The version that did not work, after which the speaker went back to the one before.
  final String failed;

  /// The next hour of the day (UTC) at which it is usually quiet; -1 when the speaker does not know yet.
  final int quietHour;

  /// It has asked since it started.
  final bool checked;
  final List<String> changes;

  /// The next [quietHour] on this phone's clock; null when it is not known.
  DateTime? get quietAt {
    if (quietHour < 0) return null;
    final now = DateTime.now().toUtc();
    return DateTime.utc(now.year, now.month, now.day, quietHour).toLocal();
  }

  bool get quietNow => quietHour == DateTime.now().toUtc().hour;
}

/// An update as the user follows it: the speaker is away for some seconds in the middle.
class Updating {
  Updating(this.from, this.to);

  final String from, to;

  /// When the speaker was last at it.
  DateTime seen = DateTime.now();
  int progress = 0;
  bool restarting = false;

  /// How it ended; empty while it goes on.
  String result = '';
  bool worked = false;
}
