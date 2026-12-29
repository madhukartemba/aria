import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../api/client.dart';
import '../api/status.dart';
import '../phone_speaker.dart';
import '../saved_group.dart';
import '../speaker.dart';
import '../speakers.dart';
import 'eq_page.dart';
import 'settings_page.dart';
import 'theme.dart';
import 'widgets.dart';

// What a card shows of the speakers that play together, as the website does (all.html). Nothing here says which of
// them leads: that changes by itself, and nobody has to know.

/// "Kitchen + Living Room", or "Bath + 3"
String nameOf(List<Speaker> all) =>
    all.length > 2 ? '${all.first.name} + ${all.length - 1}' : [for (final s in all) s.name].join(' + ');

void _push(BuildContext context, Widget page) =>
    unawaited(Navigator.push(context, MaterialPageRoute<void>(builder: (_) => page)));

/// What there is for one speaker, whether it plays with others or not.
Future<void> speakerMenu(BuildContext context, Speakers speakers, Speaker s) => choose(
  context,
  title: s.name,
  choices: [
    Choice('Equalizer', () => _push(context, EqPage(s)), icon: Icons.tune_rounded),
    Choice('Settings', () => _push(context, SettingsPage(speakers, s)), icon: Icons.settings_outlined),
    Choice(
      s.muted ? 'Unmute' : 'Mute',
      () => s.setMuted(!s.muted),
      icon: s.muted ? Icons.volume_up_rounded : Icons.volume_off_rounded,
    ),
    Choice('Rename', () => unawaited(rename(context, s)), icon: Icons.edit_outlined),
    Choice('Play a sound', () => unawaited(s.playSound()), icon: Icons.notifications_active_outlined),
  ],
);

/// The volume of [speaker], or of all that play together with it and then of each.
class Volumes extends StatelessWidget {
  const Volumes(this.speakers, this.speaker, {super.key});

  final Speakers speakers;
  final Speaker speaker;

  @override
  Widget build(BuildContext context) {
    final all = speakers.together(speaker), leader = speakers.leaderOf(speaker) ?? speaker;
    final along = [
      for (final s in all)
        if (s == leader || (s.reachable && !s.hasSource)) s,
    ];
    final phone = speakers.phoneSpeaker.playsWith(leader);
    return Room(
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          if (all.length > 1) GroupVolume(along) else VolumeRow(speaker),
          if (all.length > 1 || phone) const Divider(height: 17, indent: 12, endIndent: 12),
          if (all.length > 1)
            for (final s in all) _Member(speakers, s, key: ObjectKey(s), along: along.contains(s)),
          if (phone) const _Line(name: 'This phone', child: _Note("At the phone's own volume")),
        ],
      ),
    );
  }
}

class _Member extends StatelessWidget {
  const _Member(this.speakers, this.speaker, {required this.along, super.key});

  final Speakers speakers;
  final Speaker speaker;
  final bool along;

  @override
  Widget build(BuildContext context) {
    final s = speaker;
    return _Line(
      name: s.name,
      end: IconButton(
        tooltip: 'More for ${s.name}',
        onPressed: s.reachable ? () => unawaited(speakerMenu(context, speakers, s)) : null,
        icon: const Icon(Icons.tune_rounded, size: 20),
      ),
      child: !s.reachable
          ? const _Note('Not reachable')
          : !along
          ? const _Note('Plays something else')
          : Row(
              children: [
                Expanded(
                  child: Opacity(
                    opacity: s.muted ? .4 : 1,
                    child: Slider(
                      value: s.volume.toDouble(),
                      max: 100,
                      padding: const EdgeInsets.symmetric(horizontal: 12),
                      semanticFormatterCallback: (v) => '${s.name}: volume ${v.round()}',
                      onChanged: (v) => s.setVolume(v.round()),
                    ),
                  ),
                ),
                SizedBox(
                  width: 28,
                  child: Text(
                    '${s.volume}',
                    textAlign: TextAlign.end,
                    style: context.dim.copyWith(fontFeatures: const [FontFeature.tabularFigures()]),
                  ),
                ),
              ],
            ),
    );
  }
}

class _Line extends StatelessWidget {
  const _Line({required this.name, required this.child, this.end});

  final String name;
  final Widget child;
  final Widget? end;

  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.only(left: 12),
    child: Row(
      children: [
        SizedBox(width: 92, child: Text(name, maxLines: 1, overflow: TextOverflow.ellipsis)),
        Expanded(child: child),
        SizedBox(width: 48, height: 48, child: end),
      ],
    ),
  );
}

class _Note extends StatelessWidget {
  const _Note(this.text);

  final String text;

  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.only(left: 12),
    child: Text(text, maxLines: 1, overflow: TextOverflow.ellipsis, style: context.dim),
  );
}

/// Unfolds to choose who plays together with [speaker].
class Together extends StatefulWidget {
  const Together(this.speakers, this.speaker, {this.unfolded, this.onLeft, super.key});

  final Speakers speakers;
  final Speaker speaker;

  final ValueNotifier<bool>? unfolded;

  /// Told when somebody has left the group, with one that is still in it.
  final ValueChanged<Speaker>? onLeft;

  @override
  State<Together> createState() => _TogetherState();
}

class _TogetherState extends State<Together> {
  late final _unfolded = widget.unfolded ?? ValueNotifier(false);
  bool get _open => _unfolded.value;

  /// The address that comes or goes, and which of the two, while the speakers are being told.
  String? _changing;
  bool _to = false;

  /// The low delay asked for, while the speaker is being told.
  bool? _lowTo;

  static const _phonesKey = 'phone';
  bool get _busy => _changing != null || _lowTo != null;

  Speakers get _speakers => widget.speakers;
  PhoneSpeaker get _phone => _speakers.phoneSpeaker;
  Speaker get _leader => _speakers.leaderOf(widget.speaker) ?? widget.speaker;

  Future<void> _do(Future<void> Function() change) async {
    try {
      await change();
    } on AriaException catch (e) {
      if (mounted) say(context, e.message);
    }
    if (mounted) {
      setState(() {
        _changing = null;
        _lowTo = null;
      });
    }
  }

  void _set(String address, bool on) {
    if (_busy) return;
    final stays = _speakers.together(widget.speaker).where((s) => s.address != address).firstOrNull;
    setState(() {
      _changing = address;
      _to = on;
    });
    unawaited(
      _do(() async {
        if (on) return _speakers.join(widget.speaker, address);
        await _speakers.leave(widget.speaker, address);
        if (mounted && stays != null) widget.onLeft?.call(stays);
      }),
    );
  }

  void _setPhone(bool on) {
    if (_busy) return;
    setState(() {
      _changing = _phonesKey;
      _to = on;
    });
    unawaited(
      _do(() async {
        if (on) {
          final address = await _phone.start(_leader);
          try {
            await _speakers.join(_leader, address);
          } on AriaException {
            await _phone.stop();
            rethrow;
          }
        } else {
          await _phone.stop(); // which takes it out of the group
          await _speakers.phoneLeaves();
        }
      }),
    );
  }

  void _setLow(bool on) {
    if (_busy) return;
    setState(() => _lowTo = on);
    unawaited(
      _do(() async {
        final leader = _leader;
        await leader.client.setLowDelay(on);
        await leader.refreshAfterChange();
      }),
    );
  }

  String _lowNote(Group group, bool phone) => switch (group) {
    Group(low: true) when phone => 'Not while this phone plays along',
    Group(low: true, direct: true) => 'Line-in is about 60 ms behind, USB 85',
    Group(low: true) => 'Not all speakers reach each other directly yet',
    _ => 'For films, games and instruments: less than 0.1 s behind instead of 0.3',
  };

  String _phoneNote(Speaker leader) {
    if (_changing == _phonesKey && _to) return 'Connecting…';
    if (_phone.playsWith(leader)) {
      return leader.group?.members.where(_phone.isMember).firstOrNull?.state == 'away' ? 'Connecting…' : '';
    }
    return _phone.running && _phone.leader.isNotEmpty ? 'Plays along with others' : "At the phone's own volume";
  }

  /// What the user should know before or after ticking it.
  String _note(Speaker s, {required bool along, required bool source}) {
    if (s.online == false) return 'Not reachable';
    if (source) return 'The music comes in here, so it stays';
    if (along) {
      return s.hasSource && s != _leader
          ? 'Plays something of its own'
          : switch (s.channel) {
              'left' => 'Left side',
              'right' => 'Right side',
              _ => '',
            };
    }
    final others = _speakers.together(s).where((x) => x != s);
    if (others.isNotEmpty) return 'Now with ${inWords([for (final x in others) x.name])}';
    return s.hasSource && s.playing ? 'Plays something of its own' : '';
  }

  Widget _tick(String address, String name, String note, bool on, {bool can = true, ValueChanged<bool>? change}) {
    final changing = _changing == address;
    return CheckboxListTile(
      key: ValueKey(address),
      controlAffinity: ListTileControlAffinity.leading,
      contentPadding: const EdgeInsets.symmetric(horizontal: 2),
      minVerticalPadding: 6,
      title: Text(name, maxLines: 1, overflow: TextOverflow.ellipsis),
      subtitle: note.isEmpty ? null : Text(note, style: context.dim),
      secondary: changing ? const Turning() : null,
      value: changing ? _to : on,
      onChanged: _busy || !can ? null : (v) => (change ?? (on) => _set(address, on))(v ?? false),
    );
  }

  List<Widget> _choices(Speaker leader) {
    final along = _speakers.together(leader), group = leader.group;
    final phone = _phone.playsWith(leader);
    // Speakers that are not in the list, and other phones.
    final strangers = [
      for (final m in group?.members ?? const <GroupMember>[])
        if (m.address.isNotEmpty && _speakers.member(m) == null && !_phone.isMember(m)) m,
    ];
    final count = along.length + strangers.length + (phone ? 1 : 0), full = count >= SavedGroup.most;
    return [
      for (final s in _speakers.all)
        if (along.length > 1 || s != leader)
          () {
            final on = along.contains(s), source = on && s == leader && s.hasSource;
            return _tick(
              s.address,
              s.name,
              _note(s, along: on, source: source),
              on,
              can: on ? !source : s.reachable && !full,
            );
          }(),
      for (final m in strangers)
        _tick(m.address, m.id.startsWith('02') ? 'Another phone' : 'Speaker at ${m.address}', '', true),
      if (_phone.supported)
        _tick(_phonesKey, 'This phone', _phoneNote(leader), phone, can: phone || !full, change: _setPhone),
      if (full)
        Padding(
          padding: const EdgeInsets.fromLTRB(12, 6, 12, 8),
          child: Text('That is as many as can play together.', style: context.dim),
        ),
      if (group?.low case final low? when count > 1) ...[
        const Divider(height: 17, indent: 12, endIndent: 12),
        SwitchListTile(
          contentPadding: const EdgeInsets.symmetric(horizontal: 12),
          secondary: _lowTo != null ? const Turning(size: 24) : const Icon(Icons.bolt_rounded),
          title: const Text('Low delay for line-in and USB'),
          subtitle: Text(_lowNote(group!, phone), style: context.dim),
          value: _lowTo ?? low,
          onChanged: _busy ? null : _setLow,
        ),
      ],
    ];
  }

  @override
  Widget build(BuildContext context) {
    final leader = _leader;
    final alone = _speakers.together(leader).length < 2 && (leader.status?.group ?? 0) == 0;
    if (leader.status?.group == null || !leader.reachable) return const SizedBox(width: double.infinity);
    if (alone && _speakers.all.length < 2 && !_phone.supported) return const SizedBox(width: double.infinity);
    return Room(
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Semantics(
            button: true,
            expanded: _open,
            child: InkWell(
              borderRadius: BorderRadius.circular(12),
              onTap: () => setState(() => _unfolded.value = !_open),
              child: Padding(
                padding: const EdgeInsets.all(12),
                child: Row(
                  children: [
                    Icon(Icons.speaker_group_rounded, size: 20, color: context.colours.onSurfaceVariant),
                    const SizedBox(width: 14),
                    Expanded(
                      child: Text(alone ? 'Play on other speakers too' : 'Add or remove speakers', style: context.dim),
                    ),
                    AnimatedRotation(
                      turns: _open ? .5 : 0,
                      duration: const Duration(milliseconds: 220),
                      child: Icon(Icons.expand_more_rounded, color: context.colours.onSurfaceVariant),
                    ),
                  ],
                ),
              ),
            ),
          ),
          if (_open) ..._choices(leader),
        ],
      ),
    );
  }
}
