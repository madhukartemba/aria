import 'dart:math' as math;

/// Filter types, named as in the firmware's text format (firmware/main/eq.h).
enum BandType {
  peak('PK', 'Peak'),
  lowShelf('LS', 'Low shelf'),
  highShelf('HS', 'High shelf'),
  highPass('HP', 'High-pass'),
  lowPass('LP', 'Low-pass'),
  notch('NO', 'Notch');

  const BandType(this.code, this.label);

  final String code, label;

  bool get hasGain => this == peak || isShelf;
  bool get isShelf => this == lowShelf || this == highShelf;
  double get maxQ => isShelf ? 2 : 20;
}

class Band {
  const Band(this.type, this.freq, this.gain, this.q, {this.on = true});

  factory Band.fromJson(Map<String, dynamic> j) => Band(
    BandType.values.firstWhere((t) => t.code == j['type'], orElse: () => BandType.peak),
    (j['f'] as num).toDouble(),
    (j['g'] as num).toDouble(),
    (j['q'] as num).toDouble(),
    on: j['on'] == true,
  );

  static const minFreq = 20.0, maxFreq = 20000.0, maxGain = 15.0, minQ = 0.1;

  final BandType type;
  final double freq, gain, q;
  final bool on;

  /// A changed copy, kept within what the firmware accepts.
  Band copyWith({BandType? type, double? freq, double? gain, double? q, bool? on}) {
    final t = type ?? this.type;
    return Band(
      t,
      (freq ?? this.freq).clamp(minFreq, maxFreq),
      t.hasGain ? (gain ?? this.gain).clamp(-maxGain, maxGain) : 0,
      (q ?? this.q).clamp(minQ, t.maxQ),
      on: on ?? this.on,
    );
  }

  /// The same band as another type, with a Q that suits it.
  Band withType(BandType t) => copyWith(
    type: t,
    gain: type.hasGain ? gain : 0,
    q: switch (t) {
      BandType.notch => 8,
      BandType.peak => q.clamp(minQ, 4),
      _ => 0.71,
    },
  );

  /// Gain in dB at a frequency: the analog curve that the speaker's filters are fitted to.
  /// Keep it in step with prototype() in eq_dsp.c and bandDb() in the web app.
  double db(double f) {
    final x2 = (f / freq) * (f / freq);
    final a = math.pow(10, gain / 40).toDouble(), r = math.sqrt(a) / q;
    final (n, d) = switch (type) {
      BandType.lowShelf => ((a * a, a * r, a), (1.0, r, a)),
      BandType.highShelf => ((a, a * r, a * a), (a, r, 1.0)),
      BandType.lowPass => ((1.0, 0.0, 0.0), (1.0, 1 / q, 1.0)),
      BandType.highPass => ((0.0, 0.0, 1.0), (1.0, 1 / q, 1.0)),
      BandType.notch => ((1.0, 0.0, 1.0), (1.0, 1 / q, 1.0)),
      BandType.peak => ((1.0, a / q, 1.0), (1.0, 1 / (a * q), 1.0)),
    };
    double power((double, double, double) c) {
      final re = c.$1 - c.$3 * x2;
      return re * re + c.$2 * c.$2 * x2;
    }

    return 10 * math.log(math.max(power(n), 1e-12) / power(d)) / math.ln10;
  }
}

/// The equalizer settings of a speaker.
class Eq {
  const Eq({
    this.on = true,
    this.autoPreamp = true,
    this.preamp = 0,
    this.activePreamp = 0,
    this.clipped = 0,
    this.bands = const [],
  });

  factory Eq.fromJson(Map<String, dynamic> j) => Eq(
    on: j['on'] == true,
    autoPreamp: j['auto'] != false,
    preamp: (j['preamp'] as num? ?? 0).toDouble(),
    activePreamp: (j['active_preamp'] as num? ?? 0).toDouble(),
    clipped: (j['clipped'] as num? ?? 0).toInt(),
    bands: [for (final b in j['bands'] as List? ?? const []) Band.fromJson(b as Map<String, dynamic>)],
  );

  static const maxBands = 10;

  final bool on, autoPreamp;

  /// Set by hand; used while [autoPreamp] is off.
  final double preamp;

  /// What the speaker lowers the level by now, and samples that were still too loud.
  final double activePreamp;
  final int clipped;
  final List<Band> bands;

  Eq copyWith({bool? on, bool? autoPreamp, double? preamp, double? activePreamp, int? clipped, List<Band>? bands}) =>
      Eq(
        on: on ?? this.on,
        autoPreamp: autoPreamp ?? this.autoPreamp,
        preamp: (preamp ?? this.preamp).clamp(-40, 0),
        activePreamp: activePreamp ?? this.activePreamp,
        clipped: clipped ?? this.clipped,
        bands: bands ?? this.bands,
      );

  Eq withBand(int i, Band b) => copyWith(bands: [...bands]..[i] = b);

  /// A new flat band in the widest gap between the others.
  Eq addBand() {
    if (bands.length >= maxBands) return this;
    final at = [math.log(30), for (final b in bands) math.log(b.freq), math.log(16000)]..sort();
    var centre = 0.0, widest = -1.0;
    for (var i = 1; i < at.length; i++) {
      if (at[i] - at[i - 1] > widest) {
        widest = at[i] - at[i - 1];
        centre = (at[i] + at[i - 1]) / 2;
      }
    }
    return copyWith(on: true, bands: [...bands, Band(BandType.peak, niceFreq(math.exp(centre)), 0, 1)]);
  }

  double db(double f) => bands.fold(0, (sum, b) => b.on ? sum + b.db(f) : sum);

  /// The text that `POST /api/eq` takes.
  String toText() {
    final out = StringBuffer('EQ: ${on ? 'ON' : 'OFF'}\nPreamp: ${autoPreamp ? 'auto' : '${_num(preamp, 2)} dB'}\n');
    for (final (i, b) in bands.indexed) {
      out.write('Filter ${i + 1}: ${b.on ? 'ON' : 'OFF'} ${b.type.code} Fc ${_num(b.freq, 2)} Hz');
      if (b.type.hasGain) out.write(' Gain ${_num(b.gain, 2)} dB');
      out.write(' Q ${_num(b.q, 3)}\n');
    }
    return out.toString();
  }

  /// The web app's presets.
  static const presets = <String, List<Band>>{
    'Flat': [],
    'Bass': [Band(BandType.lowShelf, 90, 5, .71)],
    'Warm': [Band(BandType.lowShelf, 160, 2.5, .71), Band(BandType.highShelf, 6000, -2, .71)],
    'Bright': [Band(BandType.highShelf, 5000, 3, .71)],
    'Voice': [Band(BandType.peak, 200, -2.5, .9), Band(BandType.peak, 2500, 3, .8)],
    'Quiet listening': [Band(BandType.lowShelf, 110, 6, .71), Band(BandType.highShelf, 8000, 3.5, .71)],
  };
}

/// Three significant digits, as people would type it.
double niceFreq(double f) => double.parse(f.toStringAsPrecision(3));

String _num(double v, int digits) => v.toStringAsFixed(digits);
