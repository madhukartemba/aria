import 'package:material_ui/material_ui.dart';

import '../speaker.dart';
import '../speakers.dart';
import 'eq_page.dart';
import 'group_page.dart';
import 'play_on_page.dart';
import 'settings_page.dart';
import 'theme.dart';
import 'widgets.dart';

/// One speaker: what plays, and its controls.
class SpeakerPage extends StatefulWidget {
  const SpeakerPage(this.speakers, this.speaker, {super.key});

  final Speakers speakers;
  final Speaker speaker;

  @override
  State<SpeakerPage> createState() => _SpeakerPageState();
}

class _SpeakerPageState extends State<SpeakerPage> {
  Speaker get _s => widget.speaker;

  @override
  void initState() {
    super.initState();
    widget.speakers.focus = _s;
  }

  @override
  void dispose() {
    if (widget.speakers.focus == _s) widget.speakers.focus = null;
    super.dispose();
  }

  void _open(Widget page) => Navigator.push(context, MaterialPageRoute<void>(builder: (_) => page));

  /// Of a group there is one more slider, for all of its speakers.
  Widget _volume() {
    final leader = widget.speakers.leaderOf(_s) ?? _s;
    final all = [
      for (final s in [leader, ...widget.speakers.followersOf(leader)])
        if (s.reachable) s,
    ];
    final group = all.length > 1;
    Widget name(String text) => Padding(
      padding: const EdgeInsets.fromLTRB(18, 8, 18, 0),
      child: Text(text, maxLines: 1, overflow: TextOverflow.ellipsis, style: context.dim),
    );
    return Card(
      child: Padding(
        padding: const EdgeInsets.fromLTRB(6, 8, 6, 8),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            if (group) name(_s.name),
            VolumeRow(_s),
            Room(
              child: !group
                  ? const SizedBox(width: double.infinity)
                  : Column(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [name('All ${all.length} speakers'), GroupVolume(all)],
                    ),
            ),
          ],
        ),
      ),
    );
  }

  Widget _together() {
    final leader = widget.speakers.leaderOf(_s), others = widget.speakers.companionsOf(_s);
    final count = _s.status!.group!;
    final with_ = leader != null
        ? 'With ${leader.name}'
        : count == 0
        ? 'Off'
        : others.length == count
        ? 'With ${inWords(others)}'
        : count == 1
        ? 'With 1 speaker'
        : 'With $count speakers';
    return Card(
      child: MergeSemantics(
        child: ListTile(
          enabled: _s.reachable,
          leading: const Icon(Icons.speaker_group_rounded),
          title: NameAndBadge('Play together', leads: widget.speakers.leads(_s)),
          subtitle: Text(with_, maxLines: 2, overflow: TextOverflow.ellipsis, style: context.dim),
          trailing: const Icon(Icons.chevron_right_rounded),
          onTap: () => _open(GroupPage(widget.speakers, leader ?? _s)),
        ),
      ),
    );
  }

  /// A speaker that plays along stops with its leader, so the timer is the leader's.
  List<Widget> _sleep() {
    final leader = widget.speakers.leaderOf(_s);
    final by = _s.status?.source == 'sync' && leader != null ? leader : _s;
    final left = by.status?.sleep;
    if (left == null) return const [];
    final on = left > Duration.zero;
    return [
      const SizedBox(height: 12),
      Card(
        child: ListTile(
          enabled: by.reachable,
          leading: const Icon(Icons.bedtime_outlined),
          title: const Text('Sleep timer'),
          trailing: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Text(on ? clock(left) : 'Off', style: context.dim),
              const SizedBox(width: 6),
              const Icon(Icons.chevron_right_rounded),
            ],
          ),
          onTap: () => choose(
            context,
            title: 'Sleep timer',
            text: 'The music fades out and pauses after this time.',
            choices: [
              if (on) Choice('Turn off', () => by.setSleep(0), icon: Icons.close_rounded),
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
          ),
        ),
      ),
    ];
  }

  /// Of a group the leader gets it, and passes it on.
  List<Widget> _phoneSound() {
    final sound = widget.speakers.phoneSound;
    if (!sound.supported) return const [];
    final leader = widget.speakers.leaderOf(_s);
    final by = _s.status?.source == 'sync' && leader != null ? leader : _s;
    final on = sound.playsOn(by);
    return [
      Card(
        child: Column(
          children: [
            SwitchListTile(
              secondary: const Icon(Icons.smartphone_rounded),
              title: const Text("Play this phone's sound"),
              subtitle: Text(on ? 'The phone itself is turned down' : 'Music from your other apps', style: context.dim),
              value: on,
              onChanged: sound.asking || !(by.reachable || on) ? null : (v) => v ? _startSound(by) : sound.stop(),
            ),
            if (by.status?.liveDelay case final delay?)
              SwitchListTile(
                secondary: const Icon(Icons.bolt_rounded),
                title: const Text('Low delay'),
                subtitle: Text(switch (by.status?.group) {
                  final n? when n > 0 => 'Not while speakers play together',
                  _ when on && sound.low && delay > 0 => 'About $delay ms behind',
                  _ => 'For videos. Needs good Wi-Fi',
                }, style: context.dim),
                value: sound.low,
                onChanged: sound.asking || (by.status?.group ?? 0) > 0 ? null : sound.setLow,
              ),
          ],
        ),
      ),
      const SizedBox(height: 12),
    ];
  }

  Future<void> _startSound(Speaker by) async {
    final sound = widget.speakers.phoneSound;
    if (!sound.explained) {
      final go = await showDialog<bool>(
        context: context,
        builder: (context) => AlertDialog(
          title: const Text("Play this phone's sound"),
          content: Text(
            'What other apps play is heard on ${by.name}, ${sound.low && by.status?.liveDelay != null ? 'a moment' : 'about half a second'} later, and the phone itself is '
            'turned down.\n\nAndroid now asks whether Aria may record audio and share the screen. Aria takes only '
            'the sound, and sends it only to your speaker.\n\nSome apps do not allow this and stay silent.',
          ),
          actions: [
            TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
            FilledButton(onPressed: () => Navigator.pop(context, true), child: const Text('Continue')),
          ],
        ),
      );
      if (go != true) return;
    }
    await sound.start(by);
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: widget.speakers, // the leader's song is shown here too
    builder: (context, _) => Scaffold(
      appBar: AppBar(
        titleSpacing: 0,
        title: Semantics(
          button: true,
          hint: 'Rename',
          child: InkWell(
            borderRadius: BorderRadius.circular(10),
            onTap: _s.reachable ? () => rename(context, _s) : null,
            child: Padding(
              padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 6),
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  Flexible(child: Text(_s.name, overflow: TextOverflow.ellipsis)),
                  if (_s.reachable) ...[
                    const SizedBox(width: 8),
                    Icon(Icons.edit_outlined, size: 18, color: context.colours.onSurfaceVariant),
                  ],
                ],
              ),
            ),
          ),
        ),
        actions: [
          IconButton(
            tooltip: 'Settings',
            onPressed: _s.reachable ? () => _open(SettingsPage(widget.speakers, _s)) : null,
            icon: const Icon(Icons.settings_outlined),
          ),
          const SizedBox(width: 4),
        ],
      ),
      body: Problems(
        speakers: [_s, ?widget.speakers.leaderOf(_s)],
        child: ListView(
          padding: const EdgeInsets.fromLTRB(16, 8, 16, 32),
          children: [
            if (_s.online == false)
              Padding(
                padding: const EdgeInsets.only(bottom: 12),
                child: Text(
                  'Not reachable. Is it switched on, and your phone on the same Wi-Fi?',
                  textAlign: TextAlign.center,
                  style: TextStyle(color: context.colours.error),
                ),
              ),
            _NowPlaying(_s, widget.speakers.leaderOf(_s)),
            const SizedBox(height: 12),
            _volume(),
            const SizedBox(height: 12),
            ..._phoneSound(),
            if (_s.status?.bluetooth != null) ...[
              Card(
                child: MergeSemantics(
                  child: ListTile(
                    enabled: _s.reachable,
                    leading: const Icon(Icons.headphones_rounded),
                    title: const Text('Play on'),
                    subtitle: Text(
                      PlayOnPage.where(_s),
                      maxLines: 1,
                      overflow: TextOverflow.ellipsis,
                      style: context.dim,
                    ),
                    trailing: const Icon(Icons.chevron_right_rounded),
                    onTap: () => _open(PlayOnPage(_s)),
                  ),
                ),
              ),
              const SizedBox(height: 12),
            ],
            if (_s.status?.group != null) ...[_together(), const SizedBox(height: 12)],
            Card(
              child: ListTile(
                enabled: _s.reachable,
                leading: const Icon(Icons.tune_rounded),
                title: const Text('Equalizer'),
                trailing: Row(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    Text(_s.status?.eqOn ?? false ? 'On' : 'Off', style: context.dim),
                    const SizedBox(width: 6),
                    const Icon(Icons.chevron_right_rounded),
                  ],
                ),
                onTap: () => _open(EqPage(_s)),
              ),
            ),
            ..._sleep(),
          ],
        ),
      ),
    ),
  );
}

class _NowPlaying extends StatelessWidget {
  const _NowPlaying(this.speaker, this.leader);

  final Speaker speaker;
  final Speaker? leader;

  @override
  Widget build(BuildContext context) {
    final s = speaker, status = s.status, d = describe(s, leader);
    // The buttons of a speaker that plays along are its leader's.
    final by = status?.source == 'sync' && leader != null ? leader! : s;
    final c = by.status?.controls;
    final rate = (status?.sampleRate ?? 0) / 1000;
    final details = [
      if (status?.source == 'dlna' && status!.format.isNotEmpty) status.format.toUpperCase(),
      if (status?.source == 'airplay') 'ALAC',
      if (rate > 0) '${rate.toStringAsFixed(rate == rate.roundToDouble() ? 0 : 1)} kHz',
      if ((status?.bits ?? 0) > 0) '${status!.bits}-bit',
    ];
    return Card(
      child: Padding(
        padding: const EdgeInsets.fromLTRB(20, 32, 20, 24),
        child: Column(
          children: [
            AnimatedScale(
              scale: s.reachable && s.playing ? 1 : .9,
              duration: const Duration(milliseconds: 450),
              curve: Curves.easeOutBack,
              child: SpeakerBadge(s, size: 132, faded: !(status?.active ?? false)),
            ),
            const SizedBox(height: 28),
            Text(
              d.source,
              style: TextStyle(color: context.colours.primary, fontWeight: FontWeight.w600),
            ),
            const SizedBox(height: 4),
            Room(
              child: Swap(
                child: Column(
                  key: ValueKey((d.title, d.subtitle)),
                  children: [
                    Text(
                      d.title,
                      textAlign: TextAlign.center,
                      maxLines: 2,
                      overflow: TextOverflow.ellipsis,
                      style: context.texts.headlineSmall?.copyWith(fontWeight: FontWeight.w700),
                    ),
                    if (d.subtitle.isNotEmpty) ...[
                      const SizedBox(height: 4),
                      Text(
                        d.subtitle,
                        textAlign: TextAlign.center,
                        maxLines: 2,
                        overflow: TextOverflow.ellipsis,
                        style: context.dim,
                      ),
                    ],
                  ],
                ),
              ),
            ),
            Room(
              child: c == null || !c.available
                  ? const SizedBox(width: double.infinity)
                  : Column(
                      children: [
                        const SizedBox(height: 16),
                        if (c.duration > Duration.zero) _SeekBar(by),
                        Row(
                          mainAxisAlignment: MainAxisAlignment.center,
                          children: [
                            _SkipButton('Previous', Icons.skip_previous_rounded, c.prev ? by.previous : null),
                            const SizedBox(width: 20),
                            PlayButton(by, size: 72),
                            const SizedBox(width: 20),
                            _SkipButton('Next', Icons.skip_next_rounded, c.next ? by.next : null),
                          ],
                        ),
                      ],
                    ),
            ),
            if ((status?.source ?? '').isNotEmpty && details.isNotEmpty) ...[
              const SizedBox(height: 20),
              Text(details.join('  ·  '), style: context.texts.bodySmall?.merge(context.dim)),
            ],
          ],
        ),
      ),
    );
  }
}

/// Previous and next: as black as the play button, and faint only when there is nothing to skip to.
class _SkipButton extends StatelessWidget {
  const _SkipButton(this.name, this.icon, this.onPressed);

  final String name;
  final IconData icon;
  final VoidCallback? onPressed;

  @override
  Widget build(BuildContext context) {
    final colour = context.colours.onSurface;
    return IconButton(
      tooltip: name,
      onPressed: onPressed,
      iconSize: 32,
      style: IconButton.styleFrom(
        fixedSize: const Size.square(56),
        foregroundColor: colour,
        backgroundColor: colour.withValues(alpha: .07),
        disabledForegroundColor: colour.withValues(alpha: .28),
        disabledBackgroundColor: colour.withValues(alpha: .03),
      ),
      icon: Icon(icon),
    );
  }
}

class _SeekBar extends StatefulWidget {
  const _SeekBar(this.speaker);

  final Speaker speaker;

  @override
  State<_SeekBar> createState() => _SeekBarState();
}

class _SeekBarState extends State<_SeekBar> {
  double? _dragged;

  Future<void> _seek(double ms) async {
    await widget.speaker.seek(Duration(milliseconds: ms.round()));
    if (mounted) setState(() => _dragged = null);
  }

  @override
  Widget build(BuildContext context) {
    final c = widget.speaker.status!.controls;
    final end = c.duration.inMilliseconds.toDouble();
    final at = (_dragged ?? c.position.inMilliseconds.toDouble()).clamp(0.0, end);
    final style = context.texts.bodySmall
        ?.merge(context.dim)
        .copyWith(fontFeatures: const [FontFeature.tabularFigures()]);
    return Row(
      children: [
        Text(clock(Duration(milliseconds: at.round())), style: style),
        Expanded(
          child: Slider(
            value: at,
            max: end,
            semanticFormatterCallback: (v) => clock(Duration(milliseconds: v.round())),
            onChanged: c.seek ? (v) => setState(() => _dragged = v) : null,
            onChangeEnd: c.seek ? _seek : null,
          ),
        ),
        Text(clock(c.duration), style: style),
      ],
    );
  }
}
