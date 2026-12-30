import 'package:material_ui/material_ui.dart';

import '../speaker.dart';
import '../speakers.dart';
import 'eq_page.dart';
import 'play_on_page.dart';
import 'settings_page.dart';
import 'theme.dart';
import 'together.dart';
import 'widgets.dart';

/// A speaker, or all that play together with it: what plays, and its controls.
class SpeakerPage extends StatefulWidget {
  const SpeakerPage(this.speakers, this.speaker, {super.key});

  final Speakers speakers;
  final Speaker speaker;

  @override
  State<SpeakerPage> createState() => _SpeakerPageState();
}

class _SpeakerPageState extends State<SpeakerPage> {
  /// The one the page was opened for, or another of its group once that has left.
  late Speaker _speaker = widget.speaker;

  /// The one that has the music. Another one may have it a moment later.
  Speaker get _s => widget.speakers.leaderOf(_speaker) ?? _speaker;
  List<Speaker> get _all => widget.speakers.together(_speaker);

  @override
  void initState() {
    super.initState();
    widget.speakers.focus = _s;
  }

  @override
  void dispose() {
    if (_all.contains(widget.speakers.focus)) widget.speakers.focus = null;
    super.dispose();
  }

  void _open(Widget page) => Navigator.push(context, MaterialPageRoute<void>(builder: (_) => page));

  /// Opens a page about one speaker; of several, the user says which.
  void _openFor(String title, Widget Function(Speaker) page, {List<Speaker>? among}) {
    final all = [
      for (final s in among ?? _all)
        if (s.reachable) s,
    ];
    if (all.length < 2) {
      _open(page(all.firstOrNull ?? _s));
      return;
    }
    choose(
      context,
      title: title,
      choices: [for (final s in all) Choice(s.name, () => _open(page(s)), icon: Icons.speaker_rounded)],
    );
  }

  Widget _volume() => Card(
    child: Padding(
      padding: const EdgeInsets.fromLTRB(6, 8, 6, 4),
      child: Column(
        children: [
          Volumes(widget.speakers, _s),
          GroupControls(widget.speakers, _s),
          Together(widget.speakers, _speaker, onLeft: (stays) => setState(() => _speaker = stays)),
        ],
      ),
    ),
  );

  /// Of a group it is in GroupControls.
  List<Widget> _sleep() {
    final by = _s;
    final left = by.status?.sleep;
    if (left == null || (by.status?.group ?? 0) > 0) return const [];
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
              if (by.doing == Doing.sleep) const Turning() else Text(on ? clock(left) : 'Off', style: context.dim),
              const SizedBox(width: 6),
              const Icon(Icons.chevron_right_rounded),
            ],
          ),
          onTap: () => chooseSleep(context, by),
        ),
      ),
    ];
  }

  /// Headphones and Bluetooth speakers; of a group only some can have them.
  List<Widget> _playOn() {
    final able = [
      for (final s in _all)
        if (s.status?.bluetooth != null) s,
    ];
    if (able.isEmpty) return const [];
    return [
      Card(
        child: MergeSemantics(
          child: ListTile(
            enabled: able.any((s) => s.reachable),
            leading: const Icon(Icons.headphones_rounded),
            title: const Text('Play on'),
            subtitle: Text(
              _all.length < 2 ? PlayOnPage.where(_s) : 'Headphones and Bluetooth speakers',
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
              style: context.dim,
            ),
            trailing: const Icon(Icons.chevron_right_rounded),
            onTap: () => _openFor('Play on', PlayOnPage.new, among: able),
          ),
        ),
      ),
      const SizedBox(height: 12),
    ];
  }

  /// Of a group one speaker gets it, and passes it on.
  List<Widget> _phoneSound() {
    final sound = widget.speakers.phoneSound;
    if (!sound.supported) return const [];
    final by = _all.where(sound.playsOn).firstOrNull ?? _s;
    final on = sound.playsOn(by);
    return [
      Card(
        child: Column(
          children: [
            SwitchListTile(
              secondary: sound.asking ? const Turning(size: 24) : const Icon(Icons.smartphone_rounded),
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
            'What other apps play is heard on ${inWords([for (final s in _all) s.name])}, ${sound.low && by.status?.liveDelay != null ? 'a moment' : 'about half a second'} later, and the phone itself is '
            'turned down.\n\nAndroid now asks whether Aria may record audio and share the screen. Aria takes only '
            'the sound, and sends it only to your speakers.\n\nSome apps do not allow this and stay silent.',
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
    listenable: widget.speakers,
    builder: (context, _) {
      final one = _all.length < 2;
      widget.speakers.focus = _s;
      return Scaffold(
        appBar: AppBar(
          titleSpacing: 0,
          title: Semantics(
            button: one,
            hint: one ? 'Rename' : null,
            child: InkWell(
              borderRadius: BorderRadius.circular(10),
              onTap: one && _s.reachable ? () => rename(context, _s) : null,
              child: Padding(
                padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 6),
                child: Row(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    Flexible(child: Text(nameOf(_all), overflow: TextOverflow.ellipsis)),
                    if (one && _s.reachable) ...[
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
              onPressed: _s.reachable ? () => _openFor('Settings', (s) => SettingsPage(widget.speakers, s)) : null,
              icon: const Icon(Icons.settings_outlined),
            ),
            const SizedBox(width: 4),
          ],
        ),
        body: Problems(
          speakers: _all,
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
              _NowPlaying(_s, widget.speakers.weak(_s)),
              const SizedBox(height: 12),
              _volume(),
              const SizedBox(height: 12),
              ..._phoneSound(),
              ..._playOn(),
              Card(
                child: ListTile(
                  enabled: _s.reachable,
                  leading: const Icon(Icons.tune_rounded),
                  title: const Text('Equalizer'),
                  trailing: Row(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      if (one) Text(_s.status?.eqOn ?? false ? 'On' : 'Off', style: context.dim),
                      const SizedBox(width: 6),
                      const Icon(Icons.chevron_right_rounded),
                    ],
                  ),
                  onTap: () => _openFor('Equalizer', EqPage.new),
                ),
              ),
              ..._sleep(),
            ],
          ),
        ),
      );
    },
  );
}

class _NowPlaying extends StatelessWidget {
  const _NowPlaying(this.speaker, this.weak);

  final Speaker speaker;
  final List<String> weak;

  @override
  Widget build(BuildContext context) {
    final s = speaker, status = s.status, d = describe(s), c = status?.controls;
    final sound = soundOf(status, weak);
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
                        if (c.duration > Duration.zero) _SeekBar(s),
                        Row(
                          mainAxisAlignment: MainAxisAlignment.center,
                          children: [
                            Waiting(
                              s.doing == Doing.previous,
                              child: _SkipButton('Previous', Icons.skip_previous_rounded, c.prev ? s.previous : null),
                            ),
                            const SizedBox(width: 20),
                            PlayButton(s, size: 72),
                            const SizedBox(width: 20),
                            Waiting(
                              s.doing == Doing.next,
                              child: _SkipButton('Next', Icons.skip_next_rounded, c.next ? s.next : null),
                            ),
                          ],
                        ),
                      ],
                    ),
            ),
            if (sound.isNotEmpty) ...[
              const SizedBox(height: 20),
              Text(sound, textAlign: TextAlign.center, style: context.texts.bodySmall?.merge(context.dim)),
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
