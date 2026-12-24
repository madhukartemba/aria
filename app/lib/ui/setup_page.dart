import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:material_ui/material_ui.dart';

import '../api/client.dart';
import '../api/status.dart';
import '../setup_wifi.dart';
import '../speaker.dart';
import '../speakers.dart';
import 'theme.dart';
import 'widgets.dart';

enum _Step { find, name, network, joining, failed, waiting, lost }

/// Sets up a speaker that has no Wi-Fi yet, over the open network it makes itself
/// (net.c): connect to it, name it, give it the home network, and find it there again. With
/// [change], a speaker that has one gets another: only the network is asked for.
class SetupPage extends StatefulWidget {
  const SetupPage(this.speakers, {this.wifi = const SetupWifi(), this.connect, this.change, super.key});

  final Speakers speakers;
  final SetupWifi wifi;
  final AriaClient Function()? connect;
  final Speaker? change;

  @override
  State<SetupPage> createState() => _SetupPageState();
}

class _SetupPageState extends State<SetupPage> {
  /// For trying it with tool/fake_speaker.py: --dart-define=ARIA_SETUP=10.0.2.2:8084 (debug builds)
  static const _fake = kDebugMode ? String.fromEnvironment('ARIA_SETUP') : '';

  _Step _step = _Step.find;
  AriaClient? _client;
  bool _busy = false;
  String? _error;
  final _name = TextEditingController();
  List<WifiNetwork>? _networks;
  String _target = '', _address = '';

  Speaker? get _change => widget.change;

  @override
  void initState() {
    super.initState();
    if (_change case final s?) {
      _client = AriaClient(s.host, port: s.port);
      _name.text = s.name;
      _step = _Step.network;
      unawaited(_scan());
    }
  }

  @override
  void dispose() {
    _client?.close();
    _name.dispose();
    if (_fake.isEmpty && _change == null) unawaited(widget.wifi.leave());
    super.dispose();
  }

  void _go(_Step s) => setState(() {
    _step = s;
    _error = null;
    _busy = false;
  });

  AriaClient _open() {
    if (widget.connect != null) return widget.connect!();
    final fake = Uri.parse('http://$_fake');
    return _fake.isEmpty ? AriaClient('192.168.4.1') : AriaClient(fake.host, port: fake.port);
  }

  Future<void> _find(Future<bool> Function() connect) async {
    setState(() {
      _busy = true;
      _error = null;
    });
    final connected = _fake.isNotEmpty || await connect();
    if (!mounted) return;
    if (!connected) {
      setState(() {
        _busy = false;
        _error = 'Not connected to a new speaker.';
      });
      return;
    }
    _client?.close();
    final client = _client = _open();
    for (var i = 0; mounted; i++) {
      try {
        final s = await client.status();
        if (!mounted) return;
        if (s.setupAp.isEmpty) throw const AriaException('This speaker is not in setup mode.');
        _name.text = s.name;
        return _go(_Step.name);
      } on AriaException catch (e) {
        if (!mounted) return;
        if (e.unreachable && i < 3) {
          await Future<void>.delayed(const Duration(seconds: 1));
          continue;
        }
        setState(() {
          _busy = false;
          _error = e.unreachable ? 'The speaker did not answer. Try again.' : e.message;
        });
        return;
      }
    }
  }

  Future<void> _saveName() async {
    setState(() {
      _busy = true;
      _error = null;
    });
    try {
      await _client!.rename(_name.text);
      if (!mounted) return;
      _go(_Step.network);
      unawaited(_scan());
    } on AriaException catch (e) {
      if (mounted) {
        setState(() {
          _busy = false;
          _error = e.message;
        });
      }
    }
  }

  Future<void> _scan() async {
    setState(() {
      _networks = null;
      _error = null;
    });
    try {
      final n = await _client!.scanWifi();
      if (mounted) setState(() => _networks = n);
    } on AriaException catch (e) {
      if (mounted) {
        setState(() {
          _networks = const [];
          _error = e.message;
        });
      }
    }
  }

  Future<void> _pick(WifiNetwork n) async {
    if (!n.secure) return _join(n.ssid, '');
    final password = await askText<String>(
      context,
      title: n.ssid,
      action: 'Join',
      hint: 'Password',
      secret: true,
      submit: (text) async {
        final problem = passwordProblem(text);
        if (problem != null) throw AriaException(problem);
        return text;
      },
    );
    if (password != null && mounted) await _join(n.ssid, password);
  }

  Future<void> _other() async {
    final ssid = await askText<String>(
      context,
      title: 'Other network',
      action: 'Next',
      hint: 'Network name',
      submit: (text) async => text.trim().isEmpty ? throw const AriaException('Enter the name') : text.trim(),
    );
    if (ssid != null && mounted) await _pick(WifiNetwork(ssid, 0, true));
  }

  Future<void> _join(String ssid, String password) async {
    _target = ssid;
    _go(_Step.joining);
    final client = _client!;
    try {
      await client.joinWifi(ssid, password);
    } on AriaException catch (e) {
      if (mounted) {
        setState(() {
          _step = _Step.failed;
          _error = e.message;
        });
      }
      return;
    }
    // The speaker leaves its setup network's channel to join, so answers may be missing for
    // a while, or for good once it has moved on.
    final start = DateTime.now();
    var heard = start;
    while (mounted) {
      await Future<void>.delayed(const Duration(seconds: 1));
      final now = DateTime.now();
      try {
        final s = await client.status();
        if (!mounted) return;
        heard = DateTime.now();
        if (s.join == 'failed') {
          setState(() {
            _step = _Step.failed;
            _error = '${_reason(s.joinReason)}$_kept';
          });
          return;
        }
        if (s.join == 'ok' && s.ip.isNotEmpty) {
          _address = _change != null
              ? _change!.address
              : _fake.isEmpty
              ? s.ip
              : _fake;
          return await _wait();
        }
      } on AriaException {
        if (now.difference(heard) > Duration(seconds: _change == null ? 20 : 45)) return await _wait();
      }
      if (now.difference(start) > const Duration(seconds: 75)) return await _wait();
    }
  }

  /// A speaker that had a network goes back to it.
  String get _kept =>
      _change == null ? '' : ' ${_change!.name} stays on ${_change!.status?.ssid ?? 'its old network'}.';

  static String _reason(int code) => switch (code) {
    201 => 'The speaker does not find this network. It uses 2.4 GHz Wi-Fi only.',
    2 || 15 || 202 || 204 => 'Is the password right?',
    _ => 'It did not work (error $code).',
  };

  /// Back on the phone's own Wi-Fi: wait until the speaker shows up there.
  Future<void> _wait() async {
    if (!mounted) return;
    _go(_Step.waiting);
    if (_change != null) return _waitForChange(_change!);
    if (_fake.isEmpty) await widget.wifi.leave();
    final wanted = _name.text.trim(), before = {...widget.speakers.all.where((s) => s.reachable)};
    final end = DateTime.now().add(const Duration(seconds: 45));
    while (mounted && DateTime.now().isBefore(end)) {
      if (_address.isNotEmpty) {
        try {
          final s = await widget.speakers.add(_address);
          if (mounted) Navigator.pop(context, s);
          return;
        } on AriaException {
          // The phone may still be changing networks.
        }
      }
      final found = widget.speakers.all
          .where((s) => s.reachable && s.name == wanted && !before.contains(s))
          .firstOrNull;
      if (found != null) {
        if (mounted) Navigator.pop(context, found);
        return;
      }
      await Future<void>.delayed(const Duration(seconds: 2));
    }
    if (mounted) _go(_Step.lost);
  }

  /// It has another address now, at which it is found by its announcement.
  Future<void> _waitForChange(Speaker speaker) async {
    final end = DateTime.now().add(const Duration(seconds: 45));
    while (mounted && DateTime.now().isBefore(end)) {
      try {
        final s = await speaker.client.status();
        if (!mounted) return;
        if (s.ssid == _target) {
          await speaker.refreshAfterChange();
          if (mounted) Navigator.pop(context, speaker);
          return;
        }
        if (s.join == 'failed') {
          setState(() {
            _step = _Step.failed;
            _error = '${_reason(s.joinReason)}$_kept';
          });
          return;
        }
      } on AriaException {
        // Not there yet.
      }
      await Future<void>.delayed(const Duration(seconds: 1));
    }
    if (mounted) _go(_Step.lost);
  }

  @override
  Widget build(BuildContext context) => Scaffold(
    appBar: AppBar(title: Text(_change == null ? 'New speaker' : 'Change Wi-Fi')),
    body: ListView(
      padding: const EdgeInsets.fromLTRB(24, 16, 24, 32),
      children: [
        Center(child: AriaBadge(size: 72, playing: _step == _Step.joining || _step == _Step.waiting)),
        const SizedBox(height: 24),
        ..._body(context),
      ],
    ),
  );

  Widget _title(String text) => Text(
    text,
    textAlign: TextAlign.center,
    style: context.texts.headlineSmall?.copyWith(fontWeight: FontWeight.w700),
  );

  Widget _text(String text) => Padding(
    padding: const EdgeInsets.only(top: 8, bottom: 24),
    child: Text(text, textAlign: TextAlign.center, style: context.dim),
  );

  Widget _problem() => _error == null
      ? const SizedBox()
      : Padding(
          padding: const EdgeInsets.only(bottom: 16),
          child: Text(
            _error!,
            textAlign: TextAlign.center,
            style: TextStyle(color: context.colours.error),
          ),
        );

  Widget _button(String text, VoidCallback onPressed) => FilledButton(
    style: FilledButton.styleFrom(minimumSize: const Size.fromHeight(52)),
    onPressed: _busy ? null : onPressed,
    child: _busy
        ? const SizedBox.square(dimension: 22, child: CircularProgressIndicator(strokeWidth: 2.5))
        : Text(text),
  );

  List<Widget> _body(BuildContext context) => switch (_step) {
    _Step.find => [
      _title('Switch your Aria on'),
      _text(
        'A new Aria opens its own Wi-Fi network, Aria-Setup, for this. Your phone will show it: '
        'choose it and tap Connect.\n\nIf it had a Wi-Fi network before, this takes about a minute.',
      ),
      _problem(),
      _button('Find my Aria', () => unawaited(_find(widget.wifi.pick))),
      const SizedBox(height: 8),
      TextButton(
        onPressed: _busy ? null : () => unawaited(_find(widget.wifi.useCurrent)),
        child: const Text("I've joined Aria-Setup in the Wi-Fi settings"),
      ),
    ],
    _Step.name => [
      _title('Name your speaker'),
      _text('The room is a good name if you have more than one.'),
      TextField(
        controller: _name,
        textCapitalization: TextCapitalization.words,
        decoration: InputDecoration(border: const OutlineInputBorder(), labelText: 'Name', errorText: _error),
        onSubmitted: (_) => unawaited(_saveName()),
      ),
      const SizedBox(height: 16),
      _button('Continue', () => unawaited(_saveName())),
    ],
    _Step.network => [
      _title('Choose your Wi-Fi'),
      _text(
        '${_name.text.trim()} will join this network.'
        '${_change == null ? '' : ' Music stops for a moment. If it does not work, it goes back to the old one.'}',
      ),
      _problem(),
      if (_networks == null)
        const Padding(
          padding: EdgeInsets.all(24),
          child: Center(child: CircularProgressIndicator()),
        )
      else ...[
        Card(
          child: Column(
            children: [
              for (final n in _networks!)
                ListTile(
                  leading: Icon(
                    n.rssi >= -60
                        ? Icons.wifi_rounded
                        : n.rssi >= -72
                        ? Icons.wifi_2_bar_rounded
                        : Icons.wifi_1_bar_rounded,
                  ),
                  title: Text(n.ssid),
                  trailing: n.secure ? const Icon(Icons.lock_outline_rounded, size: 20) : null,
                  onTap: () => unawaited(_pick(n)),
                ),
              ListTile(
                leading: const Icon(Icons.more_horiz_rounded),
                title: const Text('Other network'),
                onTap: () => unawaited(_other()),
              ),
            ],
          ),
        ),
        const SizedBox(height: 12),
        TextButton(onPressed: () => unawaited(_scan()), child: const Text('Look again')),
      ],
    ],
    _Step.joining => [_title('Joining $_target…'), _text('This takes up to 30 seconds.')],
    _Step.failed => [
      _title("Couldn't join $_target"),
      const SizedBox(height: 12),
      _problem(),
      _button('Try again', () => _go(_Step.network)),
    ],
    _Step.waiting => [
      _title('Almost done'),
      _text('Waiting for ${_name.text.trim()} on $_target. Your phone must be on this network too.'),
    ],
    _Step.lost => [
      _title('Not found yet'),
      _text(
        'Connect your phone to $_target. ${_name.text.trim()} then appears in the list by itself. '
        '${_change == null ? 'If its Aria-Setup network is still there, the password was probably wrong: start again.' : 'If it does not, it is still on the old network.'}',
      ),
      _button('Back to the list', () => Navigator.pop(context)),
    ],
  };
}
