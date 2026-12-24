import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../speaker.dart';
import 'theme.dart';

/// Aria's sign: four bars on the gradient. They move while music plays.
class AriaBadge extends StatefulWidget {
  const AriaBadge({this.size = 48, this.playing = false, this.faded = false, super.key});

  final double size;
  final bool playing, faded;

  @override
  State<AriaBadge> createState() => _AriaBadgeState();
}

class _AriaBadgeState extends State<AriaBadge> with SingleTickerProviderStateMixin {
  late final _c = AnimationController(vsync: this, duration: const Duration(milliseconds: 1600));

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
    if (!move) _c.stop();
  }

  @override
  void dispose() {
    _c.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => Opacity(
    opacity: widget.faded ? .35 : 1,
    child: Container(
      width: widget.size,
      height: widget.size,
      decoration: BoxDecoration(gradient: ariaGradient, borderRadius: BorderRadius.circular(widget.size * .27)),
      child: CustomPaint(painter: _Bars(_c)),
    ),
  );
}

class _Bars extends CustomPainter {
  _Bars(this.t) : super(repaint: t);

  final Animation<double> t;
  static const _heights = [.19, .44, .28, .56];

  @override
  void paint(Canvas canvas, Size size) {
    final u = size.width, paint = Paint()..color = Colors.white;
    for (final (i, h) in _heights.indexed) {
      // Whole cycles, so that the loop has no seam.
      final phase = (t.value * (i.isEven ? 2 : 3) + i * .3) % 1;
      final wave = t.isAnimating ? .55 + .45 * (2 * phase - 1).abs() * 1.4 : 1.0;
      final bar = Rect.fromCenter(center: Offset(u * (.277 + i * .1445), u / 2), width: u * .086, height: u * h * wave);
      canvas.drawRRect(RRect.fromRectAndRadius(bar, Radius.circular(u * .043)), paint);
    }
  }

  @override
  bool shouldRepaint(_Bars old) => true;
}

class PlayButton extends StatelessWidget {
  const PlayButton(this.speaker, {this.size = 64, super.key});

  final Speaker speaker;
  final double size;

  @override
  Widget build(BuildContext context) => Semantics(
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
        decoration: const BoxDecoration(gradient: ariaGradient, shape: BoxShape.circle),
        child: InkWell(
          customBorder: const CircleBorder(),
          onTap: speaker.playPause,
          child: Icon(
            speaker.playing ? Icons.pause_rounded : Icons.play_arrow_rounded,
            color: Colors.white,
            size: size * .55,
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
