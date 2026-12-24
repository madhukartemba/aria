import 'package:material_ui/material_ui.dart';

import '../speaker.dart';
import '../speakers.dart';
import 'eq_page.dart';
import 'group_page.dart';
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

  Widget _together() {
    final leader = widget.speakers.leaderOf(_s), followers = widget.speakers.followersOf(_s);
    final count = _s.status!.group!;
    final with_ = leader != null
        ? 'With ${leader.name}'
        : count == 0
        ? 'Off'
        : followers.length == count
        ? 'With ${followers.map((s) => s.name).join(', ')}'
        : count == 1
        ? 'With 1 speaker'
        : 'With $count speakers';
    return Card(
      child: MergeSemantics(
        child: ListTile(
          enabled: _s.reachable,
          leading: const Icon(Icons.speaker_group_rounded),
          title: const Text('Play together'),
          subtitle: Text(with_, maxLines: 2, overflow: TextOverflow.ellipsis, style: context.dim),
          trailing: const Icon(Icons.chevron_right_rounded),
          onTap: () => _open(GroupPage(widget.speakers, leader ?? _s)),
        ),
      ),
    );
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: widget.speakers, // the leader's song is shown here too
    builder: (context, _) => Scaffold(
      appBar: AppBar(
        title: Text(_s.name),
        actions: [
          IconButton(
            tooltip: 'Settings',
            onPressed: _s.reachable ? () => _open(SettingsPage(_s)) : null,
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
            Card(
              child: Padding(padding: const EdgeInsets.fromLTRB(6, 8, 6, 8), child: VolumeRow(_s)),
            ),
            const SizedBox(height: 12),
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
                    const Icon(Icons.chevron_right_rounded),
                  ],
                ),
                onTap: () => _open(EqPage(_s)),
              ),
            ),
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
            AriaBadge(size: 132, playing: s.reachable && s.playing, faded: !(status?.active ?? false)),
            const SizedBox(height: 28),
            Text(
              d.source,
              style: TextStyle(color: context.colours.primary, fontWeight: FontWeight.w600),
            ),
            const SizedBox(height: 4),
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
            if (c != null && c.available) ...[
              const SizedBox(height: 16),
              if (c.duration > Duration.zero) _SeekBar(by),
              Row(
                mainAxisAlignment: MainAxisAlignment.center,
                children: [
                  IconButton(
                    tooltip: 'Previous',
                    iconSize: 38,
                    onPressed: c.prev ? by.previous : null,
                    icon: const Icon(Icons.skip_previous_rounded),
                  ),
                  const SizedBox(width: 20),
                  PlayButton(by, size: 72),
                  const SizedBox(width: 20),
                  IconButton(
                    tooltip: 'Next',
                    iconSize: 38,
                    onPressed: c.next ? by.next : null,
                    icon: const Icon(Icons.skip_next_rounded),
                  ),
                ],
              ),
            ],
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
