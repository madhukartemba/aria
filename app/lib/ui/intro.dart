import 'dart:async';

import 'package:material_ui/material_ui.dart';

import 'lettering.dart';
import 'theme.dart';

/// The name when the app starts, written as on the speaker's display (draw_boot() in screen.c),
/// then it opens onto the app. Touches go to the app already, and with animations turned off in the phone's settings there is none of it.
class Intro extends StatefulWidget {
  const Intro({required this.child, super.key});

  final Widget child;

  @override
  State<Intro> createState() => _IntroState();
}

class _IntroState extends State<Intro> with SingleTickerProviderStateMixin {
  late final _c = AnimationController(vsync: this, duration: const Duration(milliseconds: 2050));
  late final _written = CurvedAnimation(parent: _c, curve: const Interval(0, .82));
  late final _out = CurvedAnimation(
    parent: _c,
    curve: const Interval(.8, 1, curve: Curves.easeInOutCubic),
  );

  bool _started = false;

  @override
  void initState() {
    super.initState();
    _c.addStatusListener((s) {
      if (s.isCompleted) setState(() {});
    });
  }

  /// Not before it can be seen: the first picture takes the longest.
  Future<void> _start() async {
    await WidgetsBinding.instance.waitUntilFirstFrameRasterized;
    if (mounted && _c.isDismissed) unawaited(_c.forward());
  }

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    if (MediaQuery.disableAnimationsOf(context)) {
      _c.value = 1;
    } else if (!_started) {
      _started = true;
      unawaited(_start());
    }
  }

  @override
  void dispose() {
    for (final a in [_written, _out]) {
      a.dispose();
    }
    _c.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => Stack(
    children: [
      widget.child,
      if (!_c.isCompleted)
        Positioned.fill(
          child: IgnorePointer(
            child: ExcludeSemantics(
              child: FadeTransition(
                opacity: ReverseAnimation(_out),
                child: ColoredBox(
                  color: context.colours.surface,
                  child: Center(
                    child: ScaleTransition(
                      scale: Tween(begin: 1.0, end: 1.25).animate(_out),
                      child: CustomPaint(
                        size: const Size(264, 72),
                        painter: _Opening(_written, context.colours.onSurface),
                      ),
                    ),
                  ),
                ),
              ),
            ),
          ),
        ),
    ],
  );
}

class _Opening extends CustomPainter {
  _Opening(this.written, this.colour) : super(repaint: written);

  final Animation<double> written;
  final Color colour;

  /// The display's times, in ms: the letters start one after the other, then a gleam runs over them.
  static const _first = 100.0, _next = 170.0, _letter = 620.0, _gleam = 1250.0, _end = 1850.0;

  @override
  void paint(Canvas canvas, Size size) {
    final t = written.value * _end, shine = (t - _gleam) / (_end - _gleam);
    paintAria(
      canvas,
      size,
      colour,
      written: (letter) => Curves.easeInOut.transform(((t - _first - _next * letter) / _letter).clamp(0, 1)),
      gleam: shine > 0 && shine < 1 ? gleam(shine, [colour, colour.withValues(alpha: .15), colour]) : null,
    );
  }

  @override
  bool shouldRepaint(_Opening old) => old.colour != colour || old.written != written;
}
