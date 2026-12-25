import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:material_ui/material_ui.dart';

/// Aria's sign: ARIA in thin lines, the A without its bar, as on the speaker's display (draw_boot()
/// in screen.c) and its board. The icons have it too: make_icons.py in firmware/main/web.
///
/// In units of the letters' height, around the middle of each; the last two numbers are the part of
/// its letter's time in which a stroke is drawn.
final _strokes = [
  (0, -1.72, _path(const [(-.46, .5), (0, -.5), (.46, .5)]), 0.0, 1.0),
  (1, -.64, _r(), 0.0, .8),
  (1, -.64, _path(const [(.36, .08), (.68, .5)]), .8, 1.0),
  (2, .64, _path(const [(0, .5), (0, -.5)]), 0.0, 1.0),
  (3, 1.72, _path(const [(-.46, .5), (0, -.5), (.46, .5)]), 0.0, 1.0),
];
const _width = 4.36, _pen = .14;

Path _path(List<(double, double)> points) {
  final path = Path()..moveTo(points.first.$1, points.first.$2);
  for (final (x, y) in points.skip(1)) {
    path.lineTo(x, y);
  }
  return path;
}

/// Stem, top, bowl and back to the stem.
Path _r() => _path(const [(0, .5), (0, -.5), (.37, -.5)])
  ..arcTo(Rect.fromCircle(center: const Offset(.37, -.21), radius: .29), -math.pi / 2, math.pi, false)
  ..lineTo(0, .08);

/// A band of [colours] over the letters, from their left at 0 to their right at 1.
Shader gleam(double at, List<Color> colours) {
  final x = -3.2 + 6.4 * at; // it leans like the first stroke of the A
  return ui.Gradient.linear(Offset(x - .5, -.25), Offset(x + .5, .25), colours, [
    for (var i = 0; i < colours.length; i++) i / (colours.length - 1),
  ]);
}

/// As wide as [size]. [written]: how much of a letter is there, 0 to 1.
void paintAria(Canvas canvas, Size size, Color colour, {double Function(int letter)? written, Shader? gleam}) {
  final pen = Paint()
    ..style = PaintingStyle.stroke
    ..strokeWidth = _pen
    ..strokeCap = StrokeCap.round
    ..strokeJoin = StrokeJoin.round
    ..color = colour
    ..shader = gleam;
  canvas
    ..save()
    ..translate(size.width / 2, size.height / 2)
    ..scale(size.width / (_width + _pen));
  for (final (letter, x, path, from, to) in _strokes) {
    final part = (((written?.call(letter) ?? 1) - from) / (to - from)).clamp(0.0, 1.0);
    if (part == 0) continue;
    final metric = path.computeMetrics().single;
    canvas.drawPath((part == 1 ? path : metric.extractPath(0, metric.length * part)).shift(Offset(x, 0)), pen);
  }
  canvas.restore();
}
