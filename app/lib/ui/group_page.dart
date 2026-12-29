import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../api/client.dart';
import '../api/status.dart';
import '../phone_speaker.dart';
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

  /// The one of them that comes or goes.
  String? _changing;

  Speakers get _speakers => widget.speakers;
  Speaker get _leader => widget.leader;
  PhoneSpeaker get _phone => _speakers.phoneSpeaker;

  /// What this phone is being told: to play along or to stop.
  bool? _phoneTo;

  /// The low delay asked for, while the speaker is being told.
  bool? _lowTo;
  bool get _busy => _phoneTo != null || _wanted != null;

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
    if (_wanted != null || _lowTo != null) return;
    try {
      final g = await _leader.client.group();
      if (mounted && _wanted == null && _lowTo == null) {
        setState(() {
          _group = g;
          _error = null;
        });
      }
    } on AriaException catch (e) {
      if (mounted) setState(() => _error = e.message);
    }
  }

  String _address(GroupMember m) => _phone.isMember(m) ? _phone.address : _speakers.member(m)?.address ?? m.address;

  /// Without this phone once it has stopped, although the leader does not know yet.
  Set<String> get _addresses =>
      _wanted ??
      ({
        for (final m in _group?.members ?? const <GroupMember>[])
          if (!_phone.isMember(m) || _phone.playsWith(_leader)) _address(m),
      }..remove(''));

  /// Whether it went well.
  Future<bool> _set(String address, bool on) async {
    if (_wanted != null) return false;
    var well = false;
    final wanted = {..._addresses};
    on ? wanted.add(address) : wanted.remove(address);
    setState(() {
      _wanted = wanted;
      _changing = address;
    });
    try {
      _group = await _speakers.regroup(_leader, wanted);
      well = true;
    } on AriaException catch (e) {
      if (mounted) say(context, e.message);
    }
    if (mounted) setState(() => _wanted = _changing = null);
    return well;
  }

  Future<void> _setPhone(bool on) async {
    if (_busy) return;
    setState(() => _phoneTo = on);
    try {
      if (on) {
        final address = await _phone.start(_leader);
        if (!await _set(address, true)) await _phone.stop();
      } else {
        await _phone.stop(); // which takes it out of the group
        await _speakers.phoneLeaves();
      }
    } on AriaException catch (e) {
      if (mounted) say(context, e.message);
    }
    await _load();
    if (mounted) setState(() => _phoneTo = null);
  }

  Future<void> _setLow(bool on) async {
    if (_busy || _lowTo != null) return;
    setState(() => _lowTo = on);
    try {
      _group = await _leader.client.setLowDelay(on);
    } on AriaException catch (e) {
      if (mounted) say(context, e.message);
    }
    if (mounted) setState(() => _lowTo = null);
  }

  String _lowNote(bool phone) => switch (_group) {
    Group(low: true) when phone => 'Not while this phone plays along',
    Group(low: true, direct: true) => 'Line-in is about 60 ms behind, USB 85',
    Group(low: true) => 'Not all speakers reach each other directly yet',
    _ => 'For films, games and instruments: less than 0.1 s behind instead of 0.3',
  };

  String _phoneNote(GroupMember? m) => switch (m?.state) {
    null when _phoneTo ?? false => 'Connecting…',
    null when _phone.running && _phone.leader.isNotEmpty && !_phone.playsWith(_leader) =>
      'Plays along with another speaker',
    null => "At the phone's own volume",
    'playing' => "Plays along, at the phone's own volume",
    'ready' => 'Ready to play along',
    _ => 'Connecting…',
  };

  static String _side(Speaker s) => switch (s.channel) {
    'left' => ', left side',
    'right' => ', right side',
    _ => '',
  };

  /// What the user should know before or after ticking it.
  String _note(Speaker s, GroupMember? m) {
    if (s.online == false) return 'Not reachable';
    if (m != null) {
      return switch (m.state) {
        'playing' => 'Plays along${_side(s)}',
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
      final phone = _phone.running && _phone.address.isNotEmpty && chosen.contains(_phone.address);
      final along = [
        for (final s in others)
          if (chosen.contains(s.address) && s.reachable) s,
      ];
      final strangers = chosen.where((a) => !others.any((s) => s.address == a) && !(phone && a == _phone.address));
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
                  '${_leader.status?.activeSource == 'usb' && !(_group?.low == true && _group!.direct) ? ' Sound from USB is then a quarter of a second late, too much for films.' : ''}',
                  style: context.dim,
                ),
              ),
              Card(
                child: Column(
                  children: [
                    ListTile(
                      horizontalTitleGap: 31, // the text starts where the volume's line does
                      leading: Icon(Icons.speaker_rounded, color: context.colours.primary),
                      title: NameAndBadge(_leader.name, leads: chosen.isNotEmpty),
                      subtitle: Text(describe(_leader).title, style: context.dim),
                    ),
                    Padding(padding: const EdgeInsets.fromLTRB(6, 0, 6, 8), child: VolumeRow(_leader)),
                  ],
                ),
              ),
              Room(
                child: along.isEmpty
                    ? const SizedBox(width: double.infinity)
                    : Column(
                        crossAxisAlignment: CrossAxisAlignment.stretch,
                        children: [
                          const Heading('Volume of all'),
                          Card(
                            child: Padding(
                              padding: const EdgeInsets.fromLTRB(6, 8, 6, 8),
                              child: GroupVolume([_leader, ...along]),
                            ),
                          ),
                        ],
                      ),
              ),
              Room(
                child: group?.low == null || chosen.isEmpty
                    ? const SizedBox(width: double.infinity)
                    : Column(
                        crossAxisAlignment: CrossAxisAlignment.stretch,
                        children: [
                          const Heading('Line-in and USB'),
                          Card(
                            child: SwitchListTile(
                              secondary: _lowTo != null ? const Turning(size: 24) : const Icon(Icons.bolt_rounded),
                              title: const Text('Low delay'),
                              subtitle: Text(_lowNote(phone), style: context.dim),
                              value: _lowTo ?? group!.low!,
                              onChanged: _busy || _lowTo != null ? null : _setLow,
                            ),
                          ),
                        ],
                      ),
              ),
              if (_phone.supported && group != null) ...[
                const Heading('This phone'),
                _Choice(
                  name: 'This phone',
                  note: _phoneNote(phone && _phoneTo != false ? members[_phone.address] ?? const GroupMember() : null),
                  chosen: _phoneTo ?? phone,
                  waiting: _phoneTo != null,
                  onChanged: !_busy && (phone || !full) ? _setPhone : null,
                ),
              ],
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
                      waiting: _changing == s.address,
                      onChanged: !_busy && (chosen.contains(s.address) || (s.reachable && !full))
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
                      waiting: _changing == a,
                      onChanged: _busy ? null : (on) => _set(a, on),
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
  const _Choice({
    required this.name,
    required this.note,
    required this.chosen,
    required this.waiting,
    this.onChanged,
    this.volume,
  });

  final String name, note;
  final bool chosen, waiting;
  final ValueChanged<bool>? onChanged;
  final Widget? volume;

  @override
  Widget build(BuildContext context) => Card(
    child: Column(
      children: [
        CheckboxListTile(
          controlAffinity: ListTileControlAffinity.leading,
          contentPadding: const EdgeInsets.only(left: 10, right: 18), // the box is above the volume's sign
          horizontalTitleGap: 24,
          title: Text(name, maxLines: 1, overflow: TextOverflow.ellipsis),
          subtitle: note.isEmpty ? null : Text(note, style: context.dim),
          secondary: waiting ? const Turning() : null,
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
