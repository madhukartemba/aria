import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../api/client.dart';
import '../api/status.dart';
import '../speaker.dart';
import 'theme.dart';
import 'widgets.dart';

/// Where the sound comes out: the speaker itself, or headphones and other speakers over Bluetooth.
class PlayOnPage extends StatefulWidget {
  const PlayOnPage(this.speaker, {super.key});

  final Speaker speaker;

  /// The place it plays on now, in a few words.
  static String where(Speaker s) {
    final status = s.status!;
    if (status.headphones.isNotEmpty) return s.playsHere ? '${status.headphones} and here' : status.headphones;
    return status.bluetoothSends && status.bluetoothState == 'connecting' ? 'Connecting…' : 'This speaker';
  }

  @override
  State<PlayOnPage> createState() => _PlayOnPageState();
}

class _PlayOnPageState extends State<PlayOnPage> {
  static const _here = '';

  late final Timer _timer;
  late final bool _wasOn, _didSend;
  List<Sink> _sinks = const [];

  /// What was tapped last, [_here] for the speaker; its answers take a moment to show it.
  String? _picked;
  DateTime _until = DateTime(0), _searching = DateTime(0);

  Speaker get _s => widget.speaker;
  Status get _status => _s.status!;
  bool get _sending => _status.bluetooth == true && _status.bluetoothSends;
  bool get _fresh => _picked != null && DateTime.now().isBefore(_until);
  bool get _linked => const ['playing', 'connected', 'connecting'].contains(_status.bluetoothState);

  @override
  void initState() {
    super.initState();
    _wasOn = _status.bluetooth!;
    _didSend = _status.bluetoothSends;
    unawaited(_start());
    _timer = Timer.periodic(const Duration(seconds: 1), (_) => _load());
  }

  /// Looks around by itself, unless that would cut off a phone or there is something to choose from already.
  Future<void> _start() async {
    await _load();
    if (mounted && _sinks.isEmpty && !_linked && _status.pairing == Duration.zero) _search();
  }

  @override
  void dispose() {
    _timer.cancel();
    // Nothing came of it: phones can connect again, as before
    if (!_didSend && _sending && !_linked && !(_fresh && _picked != _here)) unawaited(_s.playOn(null, on: _wasOn));
    super.dispose();
  }

  Future<void> _load() async {
    if (!mounted) return;
    try {
      final sinks = await _s.client.sinks();
      if (mounted) setState(() => _sinks = sinks);
    } on AriaException {
      // the page says that the speaker is not reachable
    }
  }

  void _search() {
    setState(() => _searching = DateTime.now().add(const Duration(milliseconds: 1500)));
    unawaited(_s.searchSinks());
  }

  void _pick(String id) {
    setState(() {
      _picked = id;
      _until = DateTime.now().add(const Duration(seconds: 4));
    });
    unawaited(_s.playOn(id == _here ? null : id).then((_) => _load()));
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: _s,
    builder: (context, _) {
      final connected = _sinks.where((x) => x.connected).map((x) => x.id).firstOrNull ?? _here;
      final wanted = _fresh ? _picked! : _here;
      final busy = wanted != _here
          ? wanted != connected
          : !_fresh && _sending && _status.bluetoothState == 'connecting';
      final at = _fresh
          ? wanted
          : !_sending
          ? _here
          : busy
          ? _picked ?? _here
          : connected;
      final searching = _sending && _status.bluetoothState == 'searching' || DateTime.now().isBefore(_searching);

      Widget place(String id, String name, IconData icon, [String below = '']) => ListTile(
        enabled: _s.reachable,
        selected: id == at,
        selectedColor: context.colours.onSurface,
        leading: Icon(icon),
        title: Text(name, maxLines: 2, overflow: TextOverflow.ellipsis),
        subtitle: below.isEmpty ? null : Text(below, style: context.dim),
        trailing: id != at
            ? null
            : busy
            ? const SizedBox.square(dimension: 20, child: CircularProgressIndicator(strokeWidth: 2))
            : const Icon(Icons.check_rounded, semanticLabel: 'Chosen'),
        onTap: id != at || (id == _here && _sending) ? () => _pick(id) : null,
      );
      Widget sink(Sink x) => place(
        x.id,
        x.name.isEmpty ? 'Unnamed' : x.name,
        Icons.headphones_rounded,
        x.id == at
            ? (busy ? 'Connecting…' : 'Connected')
            : x.id == _picked && _status.bluetoothState == 'no answer'
            ? 'No answer. Is it switched on?'
            : '',
      );
      return Scaffold(
        appBar: AppBar(title: const Text('Play on')),
        body: Problems(
          speakers: [_s],
          child: ListView(
            padding: const EdgeInsets.fromLTRB(16, 8, 16, 32),
            children: [
              Card(
                child: Column(
                  children: [
                    place(_here, 'This speaker', Icons.speaker_rounded, at != _here && _s.playsHere ? 'As well' : ''),
                    for (final x in _sinks)
                      if (x.saved) sink(x),
                  ],
                ),
              ),
              const Heading('Nearby'),
              Card(
                child: Column(
                  children: [
                    for (final x in _sinks)
                      if (!x.saved) sink(x),
                    ListTile(
                      enabled: _s.reachable && !searching,
                      title: Text(searching ? 'Looking around…' : 'Look for headphones and speakers'),
                      trailing: searching
                          ? const SizedBox.square(dimension: 20, child: CircularProgressIndicator(strokeWidth: 2))
                          : null,
                      onTap: _search,
                    ),
                  ],
                ),
              ),
              if (searching || _sinks.isEmpty)
                Padding(
                  padding: const EdgeInsets.fromLTRB(6, 12, 6, 0),
                  child: Text(
                    'Switch your headphones or Bluetooth speaker to pairing: often by holding their Bluetooth button '
                    'until a light blinks.',
                    style: context.texts.bodySmall?.merge(context.dim),
                  ),
                ),
              if (at != _here) ...[
                const SizedBox(height: 16),
                Card(
                  child: SwitchListTile(
                    title: const Text('Here as well'),
                    subtitle: Text('Headphones are a moment behind this speaker', style: context.dim),
                    value: _s.playsHere,
                    onChanged: _s.setPlaysHere,
                  ),
                ),
              ],
            ],
          ),
        ),
      );
    },
  );
}
