import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../api/client.dart';
import '../api/status.dart';
import '../speaker.dart';
import '../speakers.dart';
import 'theme.dart';
import 'widgets.dart';

/// Which speakers play along with this one, and how loud each is.
class GroupPage extends StatefulWidget {
  const GroupPage(this.speakers, this.leader, {super.key});

  final Speakers speakers;
  final Speaker leader;

  @override
  State<GroupPage> createState() => _GroupPageState();
}

class _GroupPageState extends State<GroupPage> {
  late final Timer _timer;
  Group? _group;
  String? _error;

  /// The addresses asked for, while the speakers are being told.
  Set<String>? _wanted;

  Speakers get _speakers => widget.speakers;
  Speaker get _leader => widget.leader;

  @override
  void initState() {
    super.initState();
    unawaited(_load());
    _timer = Timer.periodic(const Duration(seconds: 3), (_) => _load());
  }

  @override
  void dispose() {
    _timer.cancel();
    super.dispose();
  }

  Future<void> _load() async {
    if (_wanted != null) return;
    try {
      final g = await _leader.client.group();
      if (mounted && _wanted == null) {
        setState(() {
          _group = g;
          _error = null;
        });
      }
    } on AriaException catch (e) {
      if (mounted) setState(() => _error = e.message);
    }
  }

  String _address(GroupMember m) => _speakers.member(m)?.address ?? m.address;

  Set<String> get _addresses => _wanted ?? {for (final m in _group?.members ?? const <GroupMember>[]) _address(m)}
    ..remove('');

  Future<void> _set(String address, bool on) async {
    if (_wanted != null) return;
    final wanted = {..._addresses};
    on ? wanted.add(address) : wanted.remove(address);
    setState(() => _wanted = wanted);
    try {
      _group = await _speakers.regroup(_leader, wanted);
    } on AriaException catch (e) {
      if (mounted) say(context, e.message);
    }
    if (mounted) setState(() => _wanted = null);
  }

  /// What the user should know before or after ticking it.
  String _note(Speaker s, GroupMember? m) {
    if (s.online == false) return 'Not reachable';
    if (m != null) {
      return switch (m.state) {
        'playing' => 'Plays along',
        'ready' when s.status?.source.isNotEmpty == true && s.status!.source != 'sync' => 'Plays something of its own',
        'ready' => 'Ready to play along',
        _ => 'Connecting…',
      };
    }
    final leader = _speakers.leaderOf(s);
    if (leader != null && leader != _leader) return 'Now with ${leader.name}';
    if ((s.status?.group ?? 0) > 0) return 'Has a group of its own, which would end';
    return '';
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: _speakers,
    builder: (context, _) {
      final others = [
        for (final s in _speakers.all)
          if (s != _leader) s,
      ];
      final chosen = _addresses, group = _group;
      final members = {for (final m in group?.members ?? const <GroupMember>[]) _address(m): m};
      final strangers = chosen.where((a) => !others.any((s) => s.address == a));
      final full = group != null && chosen.length >= group.max;
      return Scaffold(
        appBar: AppBar(title: const Text('Play together')),
        body: Problems(
          speakers: _speakers.all,
          child: ListView(
            padding: const EdgeInsets.fromLTRB(16, 8, 16, 32),
            children: [
              Padding(
                padding: const EdgeInsets.fromLTRB(6, 0, 6, 16),
                child: Text(
                  'What ${_leader.name} plays is heard on every speaker you tick.'
                  '${_leader.status?.activeSource == 'usb' ? ' Sound from USB is then a quarter of a second late, too much for films.' : ''}',
                  style: context.dim,
                ),
              ),
              Card(
                child: Column(
                  children: [
                    ListTile(
                      leading: Icon(Icons.speaker_rounded, color: context.colours.primary),
                      title: Text(_leader.name),
                      subtitle: Text(describe(_leader).title, style: context.dim),
                    ),
                    Padding(padding: const EdgeInsets.fromLTRB(6, 0, 6, 8), child: VolumeRow(_leader)),
                  ],
                ),
              ),
              Room(
                child: chosen.isEmpty
                    ? const SizedBox(width: double.infinity)
                    : Column(
                        crossAxisAlignment: CrossAxisAlignment.stretch,
                        children: [
                          const Heading('Volume of all'),
                          Card(
                            child: Padding(
                              padding: const EdgeInsets.fromLTRB(6, 8, 6, 8),
                              child: GroupVolume([
                                _leader,
                                for (final s in others)
                                  if (chosen.contains(s.address) && s.reachable) s,
                              ]),
                            ),
                          ),
                        ],
                      ),
              ),
              const Heading('Other speakers'),
              if (group == null)
                Padding(
                  padding: const EdgeInsets.all(24),
                  child: _error == null
                      ? const Center(child: CircularProgressIndicator())
                      : Text(_error!, textAlign: TextAlign.center, style: context.dim),
                )
              else if (others.isEmpty && strangers.isEmpty)
                Padding(
                  padding: const EdgeInsets.all(24),
                  child: Text(
                    'There is no other Aria on this Wi-Fi yet.',
                    textAlign: TextAlign.center,
                    style: context.dim,
                  ),
                )
              else ...[
                for (final s in others)
                  Padding(
                    padding: const EdgeInsets.only(bottom: 12),
                    child: _Choice(
                      name: s.name,
                      note: _note(s, chosen.contains(s.address) ? members[s.address] ?? const GroupMember() : null),
                      chosen: chosen.contains(s.address),
                      onChanged: _wanted == null && (chosen.contains(s.address) || (s.reachable && !full))
                          ? (on) => _set(s.address, on)
                          : null,
                      volume: chosen.contains(s.address) && s.reachable ? VolumeRow(s) : null,
                    ),
                  ),
                for (final a in strangers)
                  Padding(
                    padding: const EdgeInsets.only(bottom: 12),
                    child: _Choice(
                      name: 'Speaker at $a',
                      note: 'Not in your list',
                      chosen: true,
                      onChanged: _wanted == null ? (on) => _set(a, on) : null,
                    ),
                  ),
                if (full)
                  Padding(
                    padding: const EdgeInsets.fromLTRB(6, 0, 6, 12),
                    child: Text('That is as many as one speaker can lead.', style: context.dim),
                  ),
              ],
            ],
          ),
        ),
      );
    },
  );
}

class _Choice extends StatelessWidget {
  const _Choice({required this.name, required this.note, required this.chosen, this.onChanged, this.volume});

  final String name, note;
  final bool chosen;
  final ValueChanged<bool>? onChanged;
  final Widget? volume;

  @override
  Widget build(BuildContext context) => Card(
    child: Column(
      children: [
        CheckboxListTile(
          controlAffinity: ListTileControlAffinity.leading,
          title: Text(name, maxLines: 1, overflow: TextOverflow.ellipsis),
          subtitle: note.isEmpty ? null : Text(note, style: context.dim),
          value: chosen,
          onChanged: onChanged == null ? null : (v) => onChanged!(v ?? false),
        ),
        Room(
          child: volume == null
              ? const SizedBox(width: double.infinity)
              : Padding(padding: const EdgeInsets.fromLTRB(6, 0, 6, 8), child: volume),
        ),
      ],
    ),
  );
}
