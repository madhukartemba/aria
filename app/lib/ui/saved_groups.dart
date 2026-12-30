import 'dart:async';
import 'dart:convert';

import 'package:material_ui/material_ui.dart';

import '../api/client.dart';
import '../saved_group.dart';
import '../speakers.dart';
import 'theme.dart';
import 'widgets.dart';

/// The saved groups in a row: a tap starts one or ends it, holding it offers more.
class SavedGroups extends StatefulWidget {
  const SavedGroups(this.speakers, {super.key});

  final Speakers speakers;

  @override
  State<SavedGroups> createState() => _SavedGroupsState();
}

class _SavedGroupsState extends State<SavedGroups> {
  /// The one that is being started or ended.
  String? _busy;

  Speakers get _speakers => widget.speakers;

  Future<void> _tap(SavedGroup g) async {
    if (_busy != null) return;
    setState(() => _busy = g.name);
    try {
      final leader = _speakers.leaderIn(g);
      if (leader != null) {
        await _speakers.regroup(leader, {if (_speakers.phoneSpeaker.playsWith(leader)) _speakers.phoneSpeaker.address});
      } else {
        final missing = await _speakers.startGroup(g);
        if (missing.isNotEmpty && mounted) say(context, 'Without ${inWords(missing)}: not reachable');
      }
    } on AriaException catch (e) {
      if (mounted) say(context, e.message);
    }
    if (mounted) setState(() => _busy = null);
  }

  void _edit([SavedGroup? g]) =>
      unawaited(Navigator.push(context, MaterialPageRoute<void>(builder: (_) => SavedGroupPage(_speakers, g))));

  Future<void> _more(SavedGroup g) => choose(
    context,
    title: g.name,
    text: inWords([for (final s in _speakers.speakersOf(g)) s.name]),
    choices: [
      Choice('Change', () => _edit(g), icon: Icons.edit_outlined),
      Choice('Delete', () => _speakers.deleteGroup(g), icon: Icons.delete_outline_rounded),
    ],
  );

  @override
  Widget build(BuildContext context) => SingleChildScrollView(
    scrollDirection: Axis.horizontal,
    clipBehavior: Clip.none,
    child: Row(
      spacing: 8,
      children: [
        for (final (g, on) in [for (final g in _speakers.groups) (g, _speakers.leaderIn(g) != null)])
          GestureDetector(
            onLongPress: g.isEverywhere ? null : () => unawaited(_more(g)),
            child: FilterChip(
              avatar: _busy == g.name
                  ? CircularProgressIndicator(strokeWidth: 2, color: on ? context.colours.onPrimary : null)
                  : Icon(
                      g.isEverywhere ? Icons.home_outlined : Icons.speaker_group_outlined,
                      size: 18,
                      color: on ? context.colours.onPrimary : context.colours.onSurface,
                    ),
              label: Text(g.name),
              selected: on,
              onSelected: (_) => unawaited(_tap(g)),
            ),
          ),
        if (_speakers.savedGroups.length < SavedGroup.mostGroups)
          ActionChip(avatar: const Icon(Icons.add_rounded, size: 18), label: const Text('New group'), onPressed: _edit),
      ],
    ),
  );
}

/// The name of a saved group, and who is in it.
class SavedGroupPage extends StatefulWidget {
  const SavedGroupPage(this.speakers, this.group, {super.key});

  final Speakers speakers;

  /// Null for a new one.
  final SavedGroup? group;

  @override
  State<SavedGroupPage> createState() => _SavedGroupPageState();
}

class _SavedGroupPageState extends State<SavedGroupPage> {
  late final _name = TextEditingController(text: widget.group?.name)..addListener(() => setState(() {}));
  late final _chosen = {...?widget.group?.speakers};

  @override
  void dispose() {
    _name.dispose();
    super.dispose();
  }

  String get _cleanName => _name.text.replaceAll(RegExp(r'[\x00-\x1f\x7f]'), ' ').trim();

  bool _taken(String name) => widget.speakers.groups.any(
    (g) => g != widget.group && g.name != widget.group?.name && g.name.toLowerCase() == name.toLowerCase(),
  );

  void _save() {
    widget.speakers.saveGroup(SavedGroup(_cleanName, [..._chosen]), widget.group);
    Navigator.pop(context);
  }

  @override
  Widget build(BuildContext context) {
    final name = _cleanName,
        long = utf8.encode(name).length > SavedGroup.longest,
        full = _chosen.length >= SavedGroup.most;
    final known = [
      for (final s in widget.speakers.all)
        if (s.id.isNotEmpty) s,
    ];
    return Scaffold(
      appBar: AppBar(title: Text(widget.group == null ? 'New group' : 'Change group')),
      body: ListView(
        padding: const EdgeInsets.fromLTRB(16, 8, 16, 32),
        children: [
          TextField(
            controller: _name,
            maxLength: 30,
            textCapitalization: TextCapitalization.sentences,
            decoration: InputDecoration(
              labelText: 'Name',
              counterText: '',
              errorText: _taken(name)
                  ? 'There is a group with this name'
                  : long
                  ? 'This name is too long'
                  : null,
            ),
          ),
          const SizedBox(height: 12),
          Wrap(
            spacing: 8,
            children: [
              for (final text in SavedGroup.suggestions)
                if (text != name && !_taken(text)) ActionChip(label: Text(text), onPressed: () => _name.text = text),
            ],
          ),
          const Heading('Speakers'),
          Card(
            child: Column(
              children: [
                for (final s in known)
                  CheckboxListTile(
                    controlAffinity: ListTileControlAffinity.leading,
                    title: Text(s.name),
                    value: _chosen.contains(s.id),
                    onChanged: _chosen.contains(s.id) || !full
                        ? (on) => setState(() => on! ? _chosen.add(s.id) : _chosen.remove(s.id))
                        : null,
                  ),
              ],
            ),
          ),
          Padding(
            padding: const EdgeInsets.fromLTRB(6, 12, 6, 20),
            child: Text(
              full
                  ? 'That is as many as can play together.'
                  : 'At least two. If one of them plays something when you start the group, all go on with that.',
              style: context.dim,
            ),
          ),
          FilledButton(
            onPressed: name.isNotEmpty && !long && !_taken(name) && _chosen.length >= 2 ? _save : null,
            child: const Text('Save'),
          ),
        ],
      ),
    );
  }
}
