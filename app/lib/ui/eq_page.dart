import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/gestures.dart';
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import '../api/client.dart';
import '../api/eq.dart';
import '../speaker.dart';
import 'theme.dart';
import 'widgets.dart';

class EqPage extends StatefulWidget {
  const EqPage(this.speaker, {super.key});

  final Speaker speaker;

  @override
  State<EqPage> createState() => _EqPageState();
}

class _EqPageState extends State<EqPage> {
  Eq? _eq;
  String? _error;
  int _band = 0;
  final _undo = <Eq>[];

  /// The slider or dot being dragged: one step of undo for the whole drag.
  Object? _dragging;

  /// The speaker reports back its automatic level and clipping.
  late final _send = Dragged<Eq>((eq) async {
    final now = await widget.speaker.setEq(eq);
    if (mounted) {
      setState(() => _eq = _eq?.copyWith(activePreamp: now.activePreamp, clipped: now.clipped));
    }
  }, (e) => e == null || !mounted ? null : say(context, e.message));

  @override
  void initState() {
    super.initState();
    unawaited(_load());
  }

  Future<void> _load() async {
    setState(() => _error = null);
    try {
      final eq = await widget.speaker.eq();
      if (mounted) setState(() => _eq = eq);
    } on AriaException catch (e) {
      if (mounted) setState(() => _error = e.message);
    }
  }

  void _change(Eq eq, {Object? drag}) {
    if (drag == null || drag != _dragging) {
      _undo.add(_eq!);
      if (_undo.length > 50) _undo.removeAt(0);
    }
    _dragging = drag;
    _put(eq);
  }

  void _put(Eq eq) {
    setState(() {
      _eq = eq;
      _band = _band.clamp(0, math.max(0, eq.bands.length - 1));
    });
    unawaited(_send.set(eq));
  }

  void _endDrag([Object? _]) => _dragging = null;

  @override
  Widget build(BuildContext context) {
    final eq = _eq;
    return Scaffold(
      appBar: AppBar(
        title: const Text('Equalizer'),
        actions: [
          IconButton(
            tooltip: 'Undo',
            onPressed: _undo.isEmpty ? null : () => _put(_undo.removeLast()),
            icon: const Icon(Icons.undo_rounded),
          ),
          if (eq != null)
            Semantics(
              label: 'Equalizer on',
              child: Switch(
                value: eq.on,
                onChanged: (v) => _change(eq.copyWith(on: v)),
              ),
            ),
          const SizedBox(width: 12),
        ],
      ),
      body: eq == null
          ? Center(
              child: _error == null
                  ? const CircularProgressIndicator()
                  : Column(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        Text(_error!),
                        const SizedBox(height: 12),
                        FilledButton(onPressed: _load, child: const Text('Try again')),
                      ],
                    ),
            )
          : _content(context, eq),
    );
  }

  Widget _content(BuildContext context, Eq eq) {
    final small = context.texts.bodySmall?.merge(context.dim);
    return ListView(
      padding: const EdgeInsets.fromLTRB(16, 8, 16, 32),
      children: [
        Card(
          child: Padding(
            padding: const EdgeInsets.fromLTRB(8, 12, 12, 8),
            child: EqGraph(
              eq: eq,
              selected: _band,
              onSelect: (i) => setState(() => _band = i),
              onDrag: (i, b) => _change(eq.withBand(i, b), drag: 'dot $i'),
              onDragEnd: _endDrag,
            ),
          ),
        ),
        if (eq.on && eq.clipped > 0)
          Padding(
            padding: const EdgeInsets.fromLTRB(6, 10, 6, 0),
            child: Text(
              eq.autoPreamp
                  ? 'The loudest peaks were cut off at this volume. Turn the volume down slightly.'
                  : 'The sound is distorting. Lower the level or turn on automatic level.',
              style: TextStyle(color: context.colours.error),
            ),
          ),
        const Heading('Presets'),
        Wrap(
          spacing: 8,
          runSpacing: 4,
          children: [
            for (final p in Eq.presets.entries)
              ActionChip(
                label: Text(p.key),
                onPressed: () => _change(eq.copyWith(on: true, autoPreamp: true, bands: p.value)),
              ),
          ],
        ),
        const Heading('Bands'),
        Wrap(
          spacing: 8,
          runSpacing: 4,
          children: [
            for (final (i, b) in eq.bands.indexed)
              ChoiceChip(
                label: Text('${i + 1}', style: TextStyle(color: b.on ? null : context.colours.onSurfaceVariant)),
                tooltip: 'Band ${i + 1}: ${b.type.label}',
                showCheckmark: false,
                selected: i == _band,
                onSelected: (_) => setState(() => _band = i),
              ),
            if (eq.bands.length < Eq.maxBands)
              ActionChip(
                avatar: const Icon(Icons.add_rounded),
                label: const Text('Add band'),
                onPressed: () {
                  _change(eq.addBand());
                  setState(() => _band = eq.bands.length);
                },
              ),
          ],
        ),
        if (eq.bands.isNotEmpty) ...[const SizedBox(height: 12), _bandCard(context, eq, eq.bands[_band])],
        const Heading('Level'),
        Card(
          child: Column(
            children: [
              SwitchListTile(
                title: const Text('Automatic level'),
                subtitle: Text(
                  eq.autoPreamp && eq.on && eq.activePreamp < 0
                      ? "Lowered by ${(-eq.activePreamp).toStringAsFixed(1)} dB so boosts don't distort"
                      : eq.autoPreamp
                      ? "Makes room for boosts so they don't distort"
                      : 'Off: boosts can distort at high volume',
                  style: small,
                ),
                value: eq.autoPreamp,
                onChanged: (v) => _change(eq.copyWith(autoPreamp: v, preamp: v ? null : eq.activePreamp)),
              ),
              if (!eq.autoPreamp)
                Padding(
                  padding: const EdgeInsets.only(left: 18, right: 8, bottom: 8),
                  child: _Param(
                    label: 'Level',
                    value: eq.preamp,
                    text: '${eq.preamp.toStringAsFixed(1)} dB',
                    min: -24,
                    max: 0,
                    onChanged: (v) => _change(eq.copyWith(preamp: _round(v, 1)), drag: 'preamp'),
                    onEnd: _endDrag,
                  ),
                ),
            ],
          ),
        ),
      ],
    );
  }

  Widget _bandCard(BuildContext context, Eq eq, Band b) {
    void put(Band b, [Object? drag]) => _change(eq.withBand(_band, b), drag: drag);
    final q = math.log(b.type.maxQ / Band.minQ), f = math.log(Band.maxFreq / Band.minFreq);
    return Card(
      child: Padding(
        padding: const EdgeInsets.fromLTRB(18, 8, 8, 12),
        child: Column(
          children: [
            Row(
              children: [
                Expanded(
                  child: DropdownButton<BandType>(
                    value: b.type,
                    underline: const SizedBox(),
                    borderRadius: BorderRadius.circular(16),
                    items: [for (final t in BandType.values) DropdownMenuItem(value: t, child: Text(t.label))],
                    onChanged: (t) => t == null || t == b.type ? null : put(b.withType(t)),
                  ),
                ),
                IconButton(
                  tooltip: 'Remove band',
                  onPressed: () => _change(eq.copyWith(bands: [...eq.bands]..removeAt(_band))),
                  icon: const Icon(Icons.delete_outline_rounded),
                ),
                Semantics(
                  label: 'Band on',
                  child: Switch(
                    value: b.on,
                    onChanged: (v) => put(b.copyWith(on: v)),
                  ),
                ),
                const SizedBox(width: 8),
              ],
            ),
            _Param(
              label: 'Freq',
              value: math.log(b.freq / Band.minFreq) / f,
              text: _hertz(b.freq),
              onChanged: (v) => put(b.copyWith(freq: niceFreq(Band.minFreq * math.exp(v * f))), 'freq'),
              onEnd: _endDrag,
            ),
            if (b.type.hasGain)
              _Param(
                label: 'Gain',
                value: b.gain,
                min: -Band.maxGain,
                max: Band.maxGain,
                text: '${b.gain > 0 ? '+' : ''}${b.gain.toStringAsFixed(1)} dB',
                onChanged: (v) => put(b.copyWith(gain: _round(v, 1)), 'gain'),
                onEnd: _endDrag,
              ),
            _Param(
              label: 'Q',
              value: math.log(b.q / Band.minQ) / q,
              text: b.q.toStringAsFixed(2),
              onChanged: (v) => put(b.copyWith(q: _round(Band.minQ * math.exp(v * q), 2)), 'q'),
              onEnd: _endDrag,
            ),
          ],
        ),
      ),
    );
  }
}

double _round(double v, int digits) => double.parse(v.toStringAsFixed(digits));
String _hertz(double f) => f >= 1000 ? '${_plain(f / 1000)} kHz' : '${_plain(f)} Hz';
String _plain(double v) => v.toStringAsFixed(2).replaceFirst(RegExp(r'\.?0+$'), '');

class _Param extends StatelessWidget {
  const _Param({
    required this.label,
    required this.value,
    required this.text,
    required this.onChanged,
    required this.onEnd,
    this.min = 0,
    this.max = 1,
  });

  final String label, text;
  final double value, min, max;
  final ValueChanged<double> onChanged, onEnd;

  @override
  Widget build(BuildContext context) => Row(
    children: [
      SizedBox(width: 42, child: Text(label, style: context.dim)),
      Expanded(
        child: Slider(
          value: value.clamp(min, max),
          min: min,
          max: max,
          semanticFormatterCallback: (_) => '$label $text',
          onChanged: onChanged,
          onChangeEnd: onEnd,
        ),
      ),
      SizedBox(
        width: 72,
        child: Text(
          text,
          textAlign: TextAlign.end,
          style: const TextStyle(fontFeatures: [FontFeature.tabularFigures()]),
        ),
      ),
      const SizedBox(width: 10),
    ],
  );
}

/// The response curve, with a dot per band to drag.
class EqGraph extends StatefulWidget {
  const EqGraph({
    required this.eq,
    required this.selected,
    required this.onSelect,
    required this.onDrag,
    required this.onDragEnd,
    super.key,
  });

  final Eq eq;
  final int selected;
  final ValueChanged<int> onSelect;
  final void Function(int, Band) onDrag;
  final VoidCallback onDragEnd;

  @override
  State<EqGraph> createState() => _EqGraphState();
}

class _EqGraphState extends State<EqGraph> {
  int? _held;
  Offset _grip = Offset.zero;

  int? _dotAt(Offset p, _Scale scale) {
    int? best;
    var distance = 32.0;
    for (final (i, b) in widget.eq.bands.indexed) {
      final d = (scale.dot(b) - p).distance - (i == widget.selected ? 4 : 0);
      if (d < distance) (best, distance) = (i, d);
    }
    return best;
  }

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      final scale = _Scale(Size(box.maxWidth, 220));
      return RawGestureDetector(
        gestures: {
          // Only a touch on a dot; elsewhere the page scrolls.
          _DotDrag: GestureRecognizerFactoryWithHandlers<_DotDrag>(_DotDrag.new, (g) {
            g
              ..hits = ((p) => _dotAt(p, scale) != null)
              ..onDown = (d) {
                final i = _dotAt(d.localPosition, scale)!;
                _held = i;
                _grip = scale.dot(widget.eq.bands[i]) - d.localPosition;
                HapticFeedback.selectionClick();
                widget.onSelect(i);
              }
              ..onUpdate = (d) {
                final i = _held;
                if (i == null || i >= widget.eq.bands.length) return;
                final p = d.localPosition + _grip;
                widget.onDrag(
                  i,
                  widget.eq.bands[i].copyWith(freq: niceFreq(scale.freq(p.dx)), gain: _round(scale.gain(p.dy), 1)),
                );
              }
              ..onEnd = ((_) => widget.onDragEnd())
              ..onCancel = widget.onDragEnd;
          }),
        },
        child: CustomPaint(
          size: scale.size,
          painter: _GraphPainter(widget.eq, widget.selected, scale, context.colours),
        ),
      );
    },
  );
}

/// Takes the touch at once when it lands on a dot, so that the list does not scroll.
class _DotDrag extends PanGestureRecognizer {
  bool Function(Offset)? hits;

  @override
  bool isPointerAllowed(PointerEvent event) =>
      (hits?.call(event.localPosition) ?? false) && super.isPointerAllowed(event);

  @override
  void addAllowedPointer(PointerDownEvent event) {
    super.addAllowedPointer(event);
    resolve(GestureDisposition.accepted);
  }
}

class _Scale {
  _Scale(this.size) : area = Rect.fromLTRB(28, 6, size.width - 4, size.height - 20);

  static const range = 16.0;
  static final _octaves = math.log(Band.maxFreq / Band.minFreq);
  final Size size;
  final Rect area;

  double x(double f) => area.left + area.width * math.log(f / Band.minFreq) / _octaves;
  double y(double g) => area.top + area.height * (range - g) / (2 * range);
  double freq(double x) => Band.minFreq * math.exp((x - area.left) / area.width * _octaves);
  double gain(double y) => range - (y - area.top) / area.height * 2 * range;
  Offset dot(Band b) => Offset(x(b.freq), y(b.type.hasGain ? b.gain : 0));
}

class _GraphPainter extends CustomPainter {
  _GraphPainter(this.eq, this.selected, this.scale, this.colours);

  final Eq eq;
  final int selected;
  final _Scale scale;
  final ColorScheme colours;

  void _label(
    Canvas canvas,
    String text,
    Offset at, {
    Color? color,
    double size = 10,
    bool centre = true,
    bool bold = false,
  }) {
    final p = TextPainter(
      text: TextSpan(
        text: text,
        style: TextStyle(
          color: color ?? colours.onSurfaceVariant,
          fontSize: size,
          fontWeight: bold ? FontWeight.w700 : FontWeight.w400,
        ),
      ),
      textDirection: TextDirection.ltr,
    )..layout();
    p.paint(canvas, at - Offset(centre ? p.width / 2 : p.width, p.height / 2));
    p.dispose();
  }

  Path _curve(double Function(double) db) {
    final path = Path(), area = scale.area;
    for (var x = area.left; x <= area.right; x += 1.5) {
      final y = scale.y(db(scale.freq(x)).clamp(-_Scale.range - 2, _Scale.range + 2));
      x == area.left ? path.moveTo(x, y) : path.lineTo(x, y);
    }
    return path;
  }

  @override
  void paint(Canvas canvas, Size size) {
    final area = scale.area;
    final grid = Paint()..color = colours.outlineVariant;
    for (final g in [-12.0, -6.0, 0.0, 6.0, 12.0]) {
      final y = scale.y(g);
      canvas.drawLine(
        Offset(area.left, y),
        Offset(area.right, y),
        g == 0 ? (Paint()..color = colours.onSurfaceVariant.withValues(alpha: .6)) : grid,
      );
      _label(canvas, '${g > 0 ? '+' : ''}${g.round()}', Offset(area.left - 5, y), centre: false);
    }
    for (final f in [50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0]) {
      final x = scale.x(f);
      canvas.drawLine(Offset(x, area.top), Offset(x, area.bottom), grid);
      _label(canvas, f >= 1000 ? '${(f / 1000).round()}k' : '${f.round()}', Offset(x, area.bottom + 11));
    }

    canvas
      ..save()
      ..clipRect(area);
    final sum = _curve(eq.db), alpha = eq.on ? 1.0 : .35;
    final shader = LinearGradient(
      colors: [
        violet.withValues(alpha: alpha),
        pink.withValues(alpha: alpha),
      ],
    ).createShader(area);
    final fill = LinearGradient(
      colors: [
        violet.withValues(alpha: .18 * alpha),
        pink.withValues(alpha: .18 * alpha),
      ],
    ).createShader(area);
    final zero = scale.y(0);
    canvas.drawPath(
      Path.from(sum)
        ..lineTo(area.right, zero)
        ..lineTo(area.left, zero)
        ..close(),
      Paint()..shader = fill,
    );
    if (selected < eq.bands.length && eq.bands.length > 1) {
      canvas.drawPath(
        _curve(eq.bands[selected].db),
        Paint()
          ..style = PaintingStyle.stroke
          ..strokeWidth = 1.2
          ..color = colours.onSurfaceVariant.withValues(alpha: .7),
      );
    }
    canvas
      ..drawPath(
        sum,
        Paint()
          ..style = PaintingStyle.stroke
          ..strokeWidth = 2.6
          ..strokeJoin = StrokeJoin.round
          ..shader = shader,
      )
      ..restore();

    for (final (i, b) in eq.bands.indexed) {
      final at = scale.dot(b), on = i == selected, a = b.on ? 1.0 : .4;
      canvas
        ..drawCircle(at, 11, Paint()..color = (on ? violet : colours.surfaceContainer).withValues(alpha: a))
        ..drawCircle(
          at,
          11,
          Paint()
            ..style = PaintingStyle.stroke
            ..strokeWidth = 2
            ..color = (on ? Colors.white : violet).withValues(alpha: a),
        );
      _label(canvas, '${i + 1}', at, size: 11, bold: true, color: on ? Colors.white : colours.onSurface);
    }
  }

  @override
  bool shouldRepaint(_GraphPainter old) =>
      old.eq != eq || old.selected != selected || old.colours != colours || old.scale.size != scale.size;
}
