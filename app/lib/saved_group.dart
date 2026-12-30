import 'dart:convert';

/// Speakers that are often used together, under a name ("Upstairs"). A speaker can be in several.
class SavedGroup {
  const SavedGroup(this.name, this.speakers);

  factory SavedGroup.fromJson(String text) {
    final j = jsonDecode(text) as Map<String, dynamic>;
    return SavedGroup(j['name'] as String, [for (final id in j['speakers'] as List<dynamic>) id as String]);
  }

  /// The name of the one that is there by itself.
  static const everywhere = 'Everywhere';

  /// How many of them the speakers can keep.
  static const mostGroups = 16;

  /// Bytes in a name.
  static const longest = 48;

  /// One leader and as many as it can lead (ARIA_GROUP_MAX in the firmware).
  static const most = 5;

  static const suggestions = [
    'Bedroom',
    'Living room',
    'Kitchen',
    'Dining room',
    'Office',
    'Upstairs',
    'Downstairs',
    'Outside',
    'Home theatre',
    'Party',
  ];

  final String name;

  /// Their IDs.
  final List<String> speakers;

  bool get isEverywhere => name == everywhere;

  String toJson() => jsonEncode({'name': name, 'speakers': speakers});
}

/// The list of saved groups as the speakers keep it, the same on each of them (firmware/main/saved_groups.h).
class SavedList {
  const SavedList(this.rev, this.groups);

  /// Throws a [FormatException] if [text] is no such list.
  factory SavedList.parse(String text) {
    final lines = text.split('\n'), rev = RegExp(r'^rev (\d{1,10})$').firstMatch(lines.first)?[1];
    if (rev == null) throw const FormatException('not a list of groups');
    return SavedList(int.parse(rev), [
      for (final line in lines.skip(1))
        if (line.split('\t') case [final name, final ids]) SavedGroup(name, ids.split(' ')),
    ]);
  }

  static const empty = SavedList(0, []);

  /// Counts up with every change.
  final int rev;
  final List<SavedGroup> groups;

  String get text => 'rev $rev\n${[for (final g in groups) '${g.name}\t${g.speakers.join(' ')}\n'].join()}';

  /// Of two lists the one with the higher number counts, with the same number the greater text, byte by byte.
  bool counts(SavedList other) {
    if (rev != other.rev) return rev > other.rev;
    final a = utf8.encode(text), b = utf8.encode(other.text);
    for (var i = 0; i < a.length && i < b.length; i++) {
      if (a[i] != b[i]) return a[i] > b[i];
    }
    return a.length > b.length;
  }
}
