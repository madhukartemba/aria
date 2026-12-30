import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../api/client.dart';
import '../api/status.dart';
import '../phone_speaker.dart';
import '../saved_group.dart';
import '../speaker.dart';
import '../speakers.dart';
import 'eq_page.dart';
import 'pick_up.dart';
import 'settings_page.dart';
import 'theme.dart';
import 'widgets.dart';

// What a card shows and does for the speakers that play together, as the website does (all.html). Nothing here says which of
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
      speaker: s,
      start: !s.reachable || !along
          ? null
          : IconButton(
              tooltip: '${s.muted ? 'Unmute' : 'Mute'} ${s.name}',
              onPressed: () => s.setMuted(!s.muted),
              icon: Icon(s.muted ? Icons.volume_off_rounded : Icons.volume_up_rounded, size: 20),
            ),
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
  const _Line({required this.name, required this.child, this.speaker, this.start, this.end});

  final String name;

  /// Can be picked up by its name.
  final Speaker? speaker;
  final Widget child;
  final Widget? start, end;

  Widget _name() => Container(
    width: 86,
    height: 48,
    alignment: Alignment.centerLeft,
    child: Text(name, maxLines: 1, overflow: TextOverflow.ellipsis),
  );

  @override
  Widget build(BuildContext context) => Row(
    children: [
      SizedBox(width: 48, height: 48, child: start),
      if (speaker case final s?) Grab(s, child: _name()) else _name(),
      Expanded(child: child),
      SizedBox(width: 44, height: 48, child: end),
    ],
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

  static const _phonesKey = 'phone';
  bool get _busy => _changing != null;

  Speakers get _speakers => widget.speakers;
  PhoneSpeaker get _phone => _speakers.phoneSpeaker;
  Speaker get _leader => _speakers.leaderOf(widget.speaker) ?? widget.speaker;

  Future<void> _do(Future<void> Function() change) async {
    try {
      await change();
    } on AriaException catch (e) {
      if (mounted) say(context, e.message);
    }
    if (mounted) setState(() => _changing = null);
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

/// Turns [by] and all that play along off after a time.
Future<void> chooseSleep(BuildContext context, Speaker by) => choose(
  context,
  title: 'Sleep timer',
  text: 'The music fades out and pauses after this time.',
  choices: [
    if ((by.status?.sleep ?? Duration.zero) > Duration.zero)
      Choice('Turn off', () => by.setSleep(0), icon: Icons.close_rounded),
    for (final (minutes, text) in const [
      (15, '15 minutes'),
      (30, '30 minutes'),
      (45, '45 minutes'),
      (60, '1 hour'),
      (90, '1½ hours'),
      (120, '2 hours'),
    ])
      Choice(text, () => by.setSleep(minutes)),
  ],
);

/// What is for the whole group of [speaker]. Nothing if it plays alone.
class GroupControls extends StatefulWidget {
  const GroupControls(this.speakers, this.speaker, {super.key});

  final Speakers speakers;
  final Speaker speaker;

  @override
  State<GroupControls> createState() => _GroupControlsState();
}

class _GroupControlsState extends State<GroupControls> {
  /// The one that has been pressed, while the speakers are being told.
  String? _busy;

  Speakers get _speakers => widget.speakers;
  Speaker get _leader => _speakers.leaderOf(widget.speaker) ?? widget.speaker;

  Future<void> _do(String what, Future<void> Function() change) async {
    if (_busy != null) return;
    setState(() => _busy = what);
    try {
      await change();
    } on AriaException catch (e) {
      if (mounted) say(context, e.message);
    }
    if (mounted) setState(() => _busy = null);
  }

  /// Solid only while it does something, so that one sees whether it works.
  Widget _chip(
    String name,
    IconData icon, {
    required VoidCallback onTap,
    bool on = false,
    bool now = false,
    String? note,
  }) {
    final colour = now ? context.colours.onPrimary : context.colours.onSurface;
    return Semantics(
      toggled: on,
      child: FilterChip(
        avatar: _busy == name ? Turning(size: null, colour: colour) : Icon(icon, size: 18, color: colour),
        label: Text(note == null ? name : '$name · $note'),
        selected: now,
        side: on ? BorderSide(color: context.colours.primary, width: 1.5) : null,
        onSelected: (_) => onTap(),
      ),
    );
  }

  Widget _low(Speaker leader, Group group) {
    final on = group.low!;
    final now = on && group.direct && const ['linein', 'usb'].contains(leader.status?.activeSource);
    return _chip(
      'Low delay',
      Icons.bolt_rounded,
      on: on,
      now: now,
      note: !on || now
          ? null
          : group.direct
          ? 'ready'
          : 'waiting',
      onTap: () => _do('Low delay', () async {
        await leader.client.setLowDelay(!on);
        await leader.refreshAfterChange();
        if (!mounted || on) return;
        say(
          context,
          _speakers.phoneSpeaker.playsWith(leader)
              ? 'Low delay waits until this phone does not play along any more'
              : 'Line-in and USB are less than 0.1 s behind now instead of 0.3. Other music stays as it is',
        );
      }),
    );
  }

  Widget _stereo(Speaker a, Speaker b) {
    final on = {a.channel, b.channel}.containsAll(const ['left', 'right']);
    void pair(String one, String two) {
      a.setChannel(one);
      b.setChannel(two);
    }

    return _chip(
      'Stereo pair',
      Icons.compare_arrows_rounded,
      on: on,
      now: on,
      onTap: () => choose(
        context,
        title: 'Stereo pair',
        text: 'One speaker plays the left side of the music, the other the right.',
        choices: [
          for (final (l, r, one, two) in [(a, b, 'left', 'right'), (b, a, 'right', 'left')])
            Choice(
              '${l.name} left, ${r.name} right',
              () => pair(one, two),
              icon: Icons.speaker_group_rounded,
              chosen: on && l.channel == 'left',
            ),
          Choice(
            'Off: both play both sides',
            () => pair('stereo', 'stereo'),
            icon: Icons.close_rounded,
            chosen: a.channel == 'stereo' && b.channel == 'stereo',
          ),
        ],
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final leader = _leader, count = leader.status?.group ?? 0, all = _speakers.together(leader), group = leader.group;
    if (count == 0 || !leader.reachable) return const SizedBox(width: double.infinity);
    final sleep = leader.status?.sleep;
    return Padding(
      padding: const EdgeInsets.fromLTRB(12, 6, 12, 2),
      child: Align(
        alignment: Alignment.centerLeft,
        child: Wrap(
          spacing: 8,
          children: [
            if (group?.low != null) _low(leader, group!),
            if (sleep != null)
              _chip(
                'Sleep timer',
                Icons.bedtime_outlined,
                on: sleep > Duration.zero,
                now: sleep > Duration.zero,
                note: sleep > Duration.zero ? clock(sleep) : null,
                onTap: () => unawaited(chooseSleep(context, leader)),
              ),
            if (all case [final a, final b] when count == 1 && a.channel != null && b.channel != null) _stereo(a, b),
            _chip(
              'Separate',
              Icons.call_split_rounded,
              onTap: () => unawaited(_do('Separate', () => _speakers.separate(leader))),
            ),
          ],
        ),
      ),
    );
  }
}
