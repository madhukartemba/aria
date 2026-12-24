import 'dart:convert';
import 'dart:io';

import 'package:aria/api/client.dart';

/// Runs tool/fake_speaker.py on free ports.
class FakeSpeakers {
  FakeSpeakers._(this._process, this.ports);

  final Process _process;
  final List<int> ports;

  static Future<FakeSpeakers> start(List<String> speakers) async {
    final p = await Process.start('python3', [
      'tool/fake_speaker.py',
      '--local',
      '--port',
      '0',
      '--join-seconds',
      '0.4',
      ...speakers,
    ]);
    p.stderr.transform(utf8.decoder).listen(stderr.write);
    final lines = p.stdout.transform(utf8.decoder).transform(const LineSplitter()).asBroadcastStream();
    final ports = await lines.take(speakers.length).map((l) => int.parse(l.split(' ').last)).toList();
    lines.drain<void>();
    return FakeSpeakers._(p, ports);
  }

  AriaClient client(int i) => AriaClient('127.0.0.1', port: ports[i]);

  void stop() => _process.kill();
}
