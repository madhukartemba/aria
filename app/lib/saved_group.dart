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
