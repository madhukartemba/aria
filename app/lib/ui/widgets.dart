import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:material_ui/material_ui.dart';

import '../speaker.dart';
import 'theme.dart';

/// Level bars on black, as on the speaker's display. They rest low and move while music plays.
class AriaBadge extends StatefulWidget {
  const AriaBadge({this.size = 48, this.playing = false, this.faded = false, super.key});

  final double size;
  final bool playing, faded;

  @override
  State<AriaBadge> createState() => _AriaBadgeState();
}

class _AriaBadgeState extends State<AriaBadge> with TickerProviderStateMixin {
  late final _c = AnimationController(vsync: this, duration: const Duration(milliseconds: 5200));

  /// How much they move, so that they start and stop softly.
  late final _energy = AnimationController(vsync: this, duration: const Duration(milliseconds: 450))
    ..addStatusListener((s) {
      if (s.isDismissed) _c.stop();
    });
  bool _first = true;

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    _run();
  }

  @override
  void didUpdateWidget(AriaBadge old) {
    super.didUpdateWidget(old);
    _run();
  }

  void _run() {
    final move = widget.playing && !MediaQuery.disableAnimationsOf(context);
    if (move && !_c.isAnimating) _c.repeat();
    if (_first) {
      _energy.value = move ? 1 : 0;
    } else {
      move ? _energy.forward() : _energy.reverse();
    }
    _first = false;
  }

  @override
  void dispose() {
    _c.dispose();
    _energy.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => AnimatedOpacity(
    opacity: widget.faded ? .45 : 1,
    duration: const Duration(milliseconds: 300),
    child: Container(
      width: widget.size,
      height: widget.size,
      foregroundDecoration: BoxDecoration(
        border: Border.all(color: const Color(0xff333333)),
        borderRadius: BorderRadius.circular(widget.size * .27),
      ),
      decoration: BoxDecoration(color: Colors.black, borderRadius: BorderRadius.circular(widget.size * .27)),
      child: CustomPaint(painter: _Bars(_c, _energy)),
    ),
  );
}

class _Bars extends CustomPainter {
  _Bars(this.t, this.energy) : super(repaint: Listenable.merge([t, energy]));

  final Animation<double> t, energy;

  /// How high each may get, and how often it goes up and down in one round of [t]: whole numbers,
  /// so that it has no seam.
  static const _bars = [(.20, 5), (.36, 7), (.50, 6), (.60, 8), (.46, 5), (.32, 7), (.18, 6)];

  @override
  void paint(Canvas canvas, Size size) {
    final u = size.width, wide = u * .046, paint = Paint()..color = Colors.white;
    for (final (i, (top, times)) in _bars.indexed) {
      final a = 2 * math.pi * (t.value * times + i * .37), b = 2 * math.pi * (t.value * (times + 6) + i * .61);
      final moving = .62 + .27 * math.sin(a) + .11 * math.sin(b);
      final height = math.max(wide, u * top * (.42 + (moving - .42) * energy.value));
      final bar = Rect.fromCenter(center: Offset(u * (.5 + (i - 3) * .088), u / 2), width: wide, height: height);
      canvas.drawRRect(RRect.fromRectAndRadius(bar, Radius.circular(wide / 2)), paint);
    }
  }

  @override
  bool shouldRepaint(_Bars old) => true;
}

/// The sign of a speaker, which moves from the list to its page.
class SpeakerBadge extends StatelessWidget {
  const SpeakerBadge(this.speaker, {this.size = 48, this.faded = false, super.key});

  final Speaker speaker;
  final double size;
  final bool faded;

  @override
  Widget build(BuildContext context) {
    final playing = speaker.reachable && speaker.playing;
    final badge = AriaBadge(size: size, playing: playing, faded: faded);
    return Hero(
      tag: ObjectKey(speaker),
      flightShuttleBuilder: (_, _, _, _, _) => FittedBox(
        child: AriaBadge(size: 132, playing: playing, faded: faded),
      ),
      child: badge,
    );
  }
}

/// Marks the speaker of a group whose music the others play.
class LeaderBadge extends StatelessWidget {
  const LeaderBadge({super.key});

  @override
  Widget build(BuildContext context) => DecoratedBox(
    decoration: BoxDecoration(color: context.colours.primary, borderRadius: BorderRadius.circular(8)),
    child: Padding(
      padding: const EdgeInsets.symmetric(horizontal: 7, vertical: 2),
      child: Text(
        'Leader',
        style: context.texts.labelSmall?.copyWith(color: context.colours.onPrimary, fontWeight: FontWeight.w700),
      ),
    ),
  );
}

/// A name, with the badge behind it if [leads].
class NameAndBadge extends StatelessWidget {
  const NameAndBadge(this.name, {required this.leads, this.style, super.key});

  final String name;
  final bool leads;
  final TextStyle? style;

  @override
  Widget build(BuildContext context) => Row(
    children: [
      Flexible(
        child: Text(name, maxLines: 1, overflow: TextOverflow.ellipsis, style: style),
      ),
      if (leads) ...[const SizedBox(width: 8), const LeaderBadge()],
    ],
  );
}

/// Fades from one child to the next when its key changes.
class Swap extends StatelessWidget {
  const Swap({required this.child, this.alignment = Alignment.center, super.key});

  final Widget child;
  final Alignment alignment;

  @override
  Widget build(BuildContext context) => AnimatedSwitcher(
    duration: const Duration(milliseconds: 320),
    switchInCurve: Curves.easeOutCubic,
    switchOutCurve: Curves.easeInCubic,
    layoutBuilder: (now, before) => Stack(alignment: alignment, children: [...before, ?now]),
    transitionBuilder: (child, a) => FadeTransition(
      opacity: a,
      child: SlideTransition(
        position: Tween(begin: const Offset(0, .25), end: Offset.zero).animate(a),
        child: child,
      ),
    ),
    child: child,
  );
}

/// Makes room when something appears or goes.
class Room extends StatelessWidget {
  const Room({required this.child, super.key});

  final Widget child;

  @override
  Widget build(BuildContext context) => AnimatedSize(
    duration: const Duration(milliseconds: 280),
    curve: Curves.easeInOutCubic,
    alignment: Alignment.topCenter,
    child: child,
  );
}

/// Rises into its place when it is first shown.
class Appear extends StatelessWidget {
  const Appear({required this.child, super.key});

  final Widget child;

  @override
  Widget build(BuildContext context) => TweenAnimationBuilder(
    tween: Tween(begin: MediaQuery.disableAnimationsOf(context) ? 1.0 : 0.0, end: 1.0),
    duration: const Duration(milliseconds: 450),
    curve: Curves.easeOutCubic,
    builder: (context, t, child) => Opacity(
      opacity: t,
      child: Transform.translate(offset: Offset(0, 24 * (1 - t)), child: child),
    ),
    child: child,
  );
}

/// A sign that something is happening. Not for what is quick: it comes after a moment.
class Turning extends StatelessWidget {
  const Turning({this.size = 20, this.colour, super.key});

  final double? size;
  final Color? colour;

  @override
  Widget build(BuildContext context) => SizedBox.square(
    dimension: size,
    child: TweenAnimationBuilder(
      tween: Tween(begin: 0.0, end: 1.0),
      duration: const Duration(milliseconds: 350),
      curve: const Interval(.6, 1),
      builder: (_, v, child) => Opacity(opacity: v, child: child),
      child: CircularProgressIndicator(strokeWidth: 2.5, color: colour, semanticsLabel: 'Please wait'),
    ),
  );
}

/// The same around a round button.
class Waiting extends StatelessWidget {
  const Waiting(this.on, {required this.child, super.key});

  final bool on;
  final Widget child;

  @override
  Widget build(BuildContext context) => Stack(
    clipBehavior: Clip.none,
    children: [
      child,
      if (on)
        const Positioned(left: -5, top: -5, right: -5, bottom: -5, child: IgnorePointer(child: Turning(size: null))),
    ],
  );
}

class PlayButton extends StatelessWidget {
  const PlayButton(this.speaker, {this.size = 64, super.key});

  final Speaker speaker;
  final double size;

  @override
  Widget build(BuildContext context) => Waiting(speaker.doing == Doing.playPause, child: _button(context));

  Widget _button(BuildContext context) => Semantics(
    container: true,
    button: true,
    label: speaker.playing ? 'Pause' : 'Play',
    excludeSemantics: true,
    onTap: speaker.playPause,
    child: Material(
      type: MaterialType.transparency,
      child: Ink(
        width: size,
        height: size,
        decoration: BoxDecoration(color: context.colours.primary, shape: BoxShape.circle),
        child: InkWell(
          customBorder: const CircleBorder(),
          onTap: speaker.playPause,
          child: AnimatedSwitcher(
            duration: const Duration(milliseconds: 220),
            transitionBuilder: (child, a) => FadeTransition(
              opacity: a,
              child: ScaleTransition(scale: Tween(begin: .5, end: 1.0).animate(a), child: child),
            ),
            child: Icon(
              speaker.playing ? Icons.pause_rounded : Icons.play_arrow_rounded,
              key: ValueKey(speaker.playing),
              color: context.colours.onPrimary,
              size: size * .55,
            ),
          ),
        ),
      ),
    ),
  );
}

class VolumeRow extends StatelessWidget {
  const VolumeRow(this.speaker, {super.key});

  final Speaker speaker;

  @override
  Widget build(BuildContext context) {
    final s = speaker, on = s.reachable;
    return Row(
      children: [
        IconButton(
          tooltip: s.muted ? 'Unmute' : 'Mute',
          onPressed: on ? () => s.setMuted(!s.muted) : null,
          icon: Icon(s.muted ? Icons.volume_off_rounded : Icons.volume_up_rounded),
        ),
        Expanded(
          child: Opacity(
            opacity: s.muted ? .4 : 1,
            child: Slider(
              value: s.volume.toDouble(),
              max: 100,
              label: 'Volume',
              semanticFormatterCallback: (v) => 'Volume ${v.round()}',
              onChanged: on ? (v) => s.setVolume(v.round()) : null,
            ),
          ),
        ),
        SizedBox(
          width: 36,
          child: Text(
            '${s.volume}',
            textAlign: TextAlign.end,
            style: context.dim.copyWith(fontFeatures: const [FontFeature.tabularFigures()]),
          ),
        ),
        const SizedBox(width: 8),
      ],
    );
  }
}

/// Shows what went wrong with these speakers as a message at the bottom.
class Problems extends StatefulWidget {
  const Problems({required this.speakers, required this.child, super.key});

  final List<Speaker> speakers;
  final Widget child;

  @override
  State<Problems> createState() => _ProblemsState();
}

class _ProblemsState extends State<Problems> {
  final _listening = <Speaker, VoidCallback>{};

  @override
  void initState() {
    super.initState();
    _listen();
  }

  @override
  void didUpdateWidget(Problems old) {
    super.didUpdateWidget(old);
    _listen();
  }

  void _listen() {
    _listening.removeWhere((s, _) => !widget.speakers.contains(s)); // forgotten, so disposed
    for (final s in widget.speakers) {
      _listening.putIfAbsent(s, () {
        void show() {
          final text = s.problem.value;
          if (text == null || ModalRoute.of(context)?.isCurrent == false) return;
          s.problem.value = null;
          say(context, text);
        }

        s.problem.addListener(show);
        return show;
      });
    }
  }

  @override
  void dispose() {
    _listening.forEach((s, f) => s.problem.removeListener(f));
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => widget.child;
}

void say(BuildContext context, String text) => ScaffoldMessenger.of(context)
  ..hideCurrentSnackBar()
  ..showSnackBar(SnackBar(content: Text(text)));

Future<void> rename(BuildContext context, Speaker speaker) => askText<void>(
  context,
  title: 'Name',
  action: 'Save',
  initial: speaker.name,
  help: 'Shown in AirPlay and DLNA apps too.',
  submit: speaker.rename,
);

/// A list of choices from the bottom of the screen.
Future<void> choose(BuildContext context, {required String title, String? text, required List<Widget> choices}) =>
    showModalBottomSheet<void>(
      context: context,
      showDragHandle: true,
      isScrollControlled: true,
      builder: (context) => SafeArea(
        child: SingleChildScrollView(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            mainAxisSize: MainAxisSize.min,
            children: [
              Padding(
                padding: const EdgeInsets.fromLTRB(18, 0, 18, 8),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(title, style: context.texts.titleLarge?.copyWith(fontWeight: FontWeight.w700)),
                    if (text != null) Text(text, style: context.dim),
                  ],
                ),
              ),
              ...choices,
              const SizedBox(height: 8),
            ],
          ),
        ),
      ),
    );

/// One of [choose]: closes the sheet, then does it.
class Choice extends StatelessWidget {
  const Choice(this.text, this.onTap, {this.icon, this.chosen = false, super.key});

  final String text;
  final IconData? icon;
  final bool chosen;
  final VoidCallback onTap;

  @override
  Widget build(BuildContext context) => ListTile(
    leading: icon == null ? null : Icon(icon),
    title: Text(text),
    trailing: chosen ? Icon(Icons.check_rounded, color: context.colours.primary) : null,
    onTap: () {
      Navigator.pop(context);
      onTap();
    },
  );
}

/// One slider for several speakers, showing the loudest. The differences between them stay, also
/// after they were all at one end.
class GroupVolume extends StatefulWidget {
  const GroupVolume(this.speakers, {super.key});

  final List<Speaker> speakers;

  @override
  State<GroupVolume> createState() => _GroupVolumeState();
}

class _GroupVolumeState extends State<GroupVolume> {
  Map<Speaker, int> _from = {}, _sent = {};

  static int _loudest(Iterable<int> all) => all.fold(0, (a, b) => a > b ? a : b);

  void _start() {
    final now = {for (final s in widget.speakers) s: s.volume};
    if (!mapEquals(now, _sent)) _from = now; // else go on from the differences there were before
  }

  void _move(int to) {
    final top = _loudest(_from.values);
    _sent = {
      for (final MapEntry(key: s, value: v) in _from.entries)
        s: to == 0
            ? 0
            : top == 0
            ? math.min(to, s.volumeLimit ?? 100)
            : v == 0
            ? 0
            : math.min((v + to - top).clamp(1, 100), s.volumeLimit ?? 100),
    };
    _sent.forEach((s, v) {
      if (s.volume != v) s.setVolume(v);
    });
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge(widget.speakers),
    builder: (context, _) {
      final volume = _loudest(widget.speakers.map((s) => s.volume));
      final muted = widget.speakers.every((s) => s.muted);
      return Row(
        children: [
          IconButton(
            tooltip: muted ? 'Unmute all' : 'Mute all',
            onPressed: () {
              for (final s in widget.speakers) {
                if (s.muted == muted) s.setMuted(!muted);
              }
            },
            icon: Icon(muted ? Icons.volume_off_rounded : Icons.speaker_group_rounded),
          ),
          Expanded(
            child: Opacity(
              opacity: muted ? .4 : 1,
              child: Slider(
                value: volume.toDouble(),
                max: 100,
                semanticFormatterCallback: (v) => 'Volume of all ${v.round()}',
                onChangeStart: (_) => _start(),
                onChanged: (v) => _move(v.round()),
              ),
            ),
          ),
          SizedBox(
            width: 36,
            child: Text(
              '$volume',
              textAlign: TextAlign.end,
              style: context.dim.copyWith(fontFeatures: const [FontFeature.tabularFigures()]),
            ),
          ),
          const SizedBox(width: 8),
        ],
      );
    },
  );
}

/// A heading above a card.
class Heading extends StatelessWidget {
  const Heading(this.text, {super.key});

  final String text;

  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.fromLTRB(6, 24, 6, 10),
    child: Text(text, style: context.texts.titleSmall?.merge(context.dim)),
  );
}

/// "Kitchen, Bedroom and this phone"
String inWords(List<String> names) =>
    names.length < 2 ? names.join() : '${names.sublist(0, names.length - 1).join(', ')} and ${names.last}';

String clock(Duration d) {
  final s = d.inSeconds, two = (s % 60).toString().padLeft(2, '0');
  return s >= 3600 ? '${s ~/ 3600}:${(s ~/ 60 % 60).toString().padLeft(2, '0')}:$two' : '${s ~/ 60}:$two';
}

/// Asks for one line of text; [submit] may refuse by throwing, which shows why.
Future<T?> askText<T>(
  BuildContext context, {
  required String title,
  required String action,
  required Future<T> Function(String) submit,
  String initial = '',
  String? hint,
  String? help,
  bool secret = false,
  TextInputType? keyboard,
}) => showDialog<T>(
  context: context,
  builder: (_) => _TextDialog<T>(title, action, submit, initial, hint, help, secret, keyboard),
);

class _TextDialog<T> extends StatefulWidget {
  const _TextDialog(
    this.title,
    this.action,
    this.submit,
    this.initial,
    this.hint,
    this.help,
    this.secret,
    this.keyboard,
  );

  final String title, action, initial;
  final String? hint, help;
  final bool secret;
  final TextInputType? keyboard;
  final Future<T> Function(String) submit;

  @override
  State<_TextDialog<T>> createState() => _TextDialogState<T>();
}

class _TextDialogState<T> extends State<_TextDialog<T>> {
  late final _text = TextEditingController(text: widget.initial);
  late bool _hidden = widget.secret;
  String? _error;
  bool _busy = false;

  Future<void> _submit() async {
    if (_busy) return;
    setState(() {
      _busy = true;
      _error = null;
    });
    try {
      final result = await widget.submit(_text.text);
      if (mounted) Navigator.pop(context, result);
    } on Exception catch (e) {
      if (mounted) {
        setState(() {
          _busy = false;
          _error = '$e';
        });
      }
    }
  }

  @override
  void dispose() {
    _text.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => AlertDialog(
    title: Text(widget.title),
    content: TextField(
      controller: _text,
      autofocus: true,
      obscureText: _hidden,
      autocorrect: !widget.secret && widget.keyboard == null,
      enableSuggestions: !widget.secret,
      keyboardType: widget.keyboard,
      textInputAction: TextInputAction.done,
      onSubmitted: (_) => _submit(),
      decoration: InputDecoration(
        hintText: widget.hint,
        helperText: widget.help,
        helperMaxLines: 3,
        errorText: _error,
        errorMaxLines: 3,
        suffixIcon: widget.secret
            ? IconButton(
                tooltip: _hidden ? 'Show' : 'Hide',
                onPressed: () => setState(() => _hidden = !_hidden),
                icon: Icon(_hidden ? Icons.visibility_rounded : Icons.visibility_off_rounded),
              )
            : null,
      ),
    ),
    actions: [
      TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
      FilledButton(
        onPressed: _busy ? null : () => unawaited(_submit()),
        child: _busy
            ? const SizedBox.square(dimension: 18, child: CircularProgressIndicator(strokeWidth: 2))
            : Text(widget.action),
      ),
    ],
  );
}
