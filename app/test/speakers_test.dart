import 'dart:async';
import 'dart:convert';

import 'package:aria/api/client.dart';
import 'package:aria/api/status.dart';
import 'package:aria/discovery.dart';
import 'package:aria/speaker.dart';
import 'package:aria/speakers.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:http/http.dart' as http;
import 'package:http/testing.dart';
import 'package:shared_preferences/shared_preferences.dart';

/// A home network: what answers at which address.
class Home {
  final names = <String, String>{}, ids = <String, String>{};
  final asked = <Uri>[];
  Completer<void>? hold;

  AriaClient connect(String host, int port) => AriaClient(
    host,
    port: port,
    client: MockClient((r) async {
      asked.add(r.url);
      await hold?.future;
      final name = names[host];
      if (name == null) throw http.ClientException('nobody');
      return http.Response.bytes(
        utf8.encode(jsonEncode({'name': name, 'id': ?ids[host], 'state': 'idle', 'source': '', 'volume': 40})),
        200,
      );
    }),
  );
}

void main() {
  late Home home;
  late SharedPreferences prefs;
  late Speakers speakers;

  Speakers open() => Speakers(prefs, connect: home.connect);
  List<String> list() => [for (final s in speakers.all) '${s.name} ${s.address}'];

  setUp(() async {
    SharedPreferences.setMockInitialValues({});
    prefs = await SharedPreferences.getInstance();
    home = Home()..names.addAll({'10.0.0.5': 'Kitchen', '10.0.0.6': 'Bath'});
    speakers = open();
  });
  tearDown(() => speakers.dispose());

  test('found speakers are listed once, by name, and remembered', () async {
    await speakers.found('Kitchen', '10.0.0.5', 80);
    await speakers.found('Bath', '10.0.0.6', 80);
    await speakers.found('Kitchen', '10.0.0.5', 80);
    expect(list(), ['Bath 10.0.0.6', 'Kitchen 10.0.0.5']);
    speakers.dispose();
    speakers = open();
    expect(list(), ['Bath 10.0.0.6', 'Kitchen 10.0.0.5']);
    expect(speakers.all.first.online, isNull);
  });

  test('a speaker with a new address stays the same one', () async {
    await speakers.found('Kitchen', '10.0.0.5', 80);
    final kitchen = speakers.all.single;
    home.names
      ..remove('10.0.0.5')
      ..['10.0.0.9'] = 'Kitchen';
    await speakers.found('Kitchen', '10.0.0.9', 80);
    expect(speakers.all.single, same(kitchen));
    expect((kitchen.address, kitchen.online), ('10.0.0.9', true));
  });

  test('the same when it announces another name than its own', () async {
    await speakers.found('Kitchen-2', '10.0.0.5', 80);
    home.names
      ..remove('10.0.0.5')
      ..['10.0.0.9'] = 'Kitchen';
    speakers.dispose();
    speakers = open();
    await speakers.found('Kitchen-2', '10.0.0.9', 80);
    expect(list(), ['Kitchen 10.0.0.9']);
  });

  test('a speaker with an ID is the same one under a new name and address', () async {
    home.ids['10.0.0.5'] = '02FA4E000005';
    await speakers.found('Kitchen', '10.0.0.5', 80);
    speakers.dispose();
    speakers = open();
    final kitchen = speakers.all.single;
    // Somebody else has its old name and address by now.
    home.names['10.0.0.9'] = 'Garden';
    home.ids
      ..['10.0.0.5'] = '02FA4E000006'
      ..['10.0.0.9'] = '02FA4E000005';
    await speakers.found('Garden', '10.0.0.9', 80);
    expect(speakers.all.single, same(kitchen));
    expect(list(), ['Garden 10.0.0.9']);
    await speakers.found('Kitchen', '10.0.0.5', 80);
    expect(list(), ['Garden 10.0.0.9', 'Kitchen 10.0.0.5']);
  });

  test('two speakers with the same name are both listed', () async {
    home.names['10.0.0.9'] = 'Kitchen';
    await speakers.found('Kitchen', '10.0.0.5', 80);
    await speakers.found('Kitchen', '10.0.0.9', 80);
    expect(speakers.all, hasLength(2));
  });

  test('adding by address', () async {
    final s = await speakers.add(' 10.0.0.5 ');
    expect((s.name, s.port, s.online), ('Kitchen', 80, true));
    expect(await speakers.add('http://10.0.0.5/'), same(s));
    expect((await speakers.add('10.0.0.6:8081')).address, '10.0.0.6:8081');
    await expectLater(speakers.add('10.0.0.99'), throwsA(isA<AriaException>()));
    await expectLater(speakers.add(''), throwsA(isA<AriaException>()));
    expect(speakers.all, hasLength(2));
  });

  test('added by host name and found by address is one speaker', () async {
    home.names['127.0.0.1'] = 'Here';
    await speakers.add('localhost');
    await speakers.found('Here', '127.0.0.1', 80);
    expect(list(), ['Here 127.0.0.1']);
  });

  test('forgotten speakers stay away', () async {
    speakers.forget(await speakers.add('10.0.0.5'));
    speakers.dispose();
    speakers = open();
    expect(speakers.all, isEmpty);
  });

  test('one lost answer does not make a speaker unreachable', () async {
    final s = await speakers.add('10.0.0.5');
    home.names.clear();
    await s.refresh();
    expect(s.online, isTrue);
    await s.refresh();
    expect(s.online, isFalse);
  });

  test('dragging the volume sends the newest value last and does not jump back', () async {
    final s = await speakers.add('10.0.0.5');
    home.asked.clear();
    final hold = home.hold = Completer();
    for (var v = 41; v <= 70; v++) {
      s.setVolume(v);
    }
    expect(s.volume, 70);
    home.hold = null;
    hold.complete();
    await pumpEventQueue();
    expect([for (final u in home.asked) u.query], ['level=41', 'level=70']);
    // The next status, asked for after the change, is the truth again (this fake says 40).
    expect(s.volume, 70);
    await s.refresh();
    expect(s.volume, 40);
  });

  test('what is shown for each source', () {
    Speaker playing(Map<String, Object?> status) {
      final s = Speaker('x', AriaClient('x'));
      addTearDown(s.dispose);
      return s..status = Status.fromJson(status.cast());
    }

    final dlna = playing({
      'state': 'playing',
      'source': 'dlna',
      'track': {'title': 'T', 'artist': 'A', 'album': 'B'},
    });
    expect(describe(dlna), (source: 'DLNA', title: 'T', subtitle: 'A — B'));
    final airplay = playing({'state': 'buffering', 'source': 'airplay', 'airplay_client': '10.0.0.2'});
    expect(describe(airplay), (source: 'AirPlay · buffering', title: 'Streaming', subtitle: 'from 10.0.0.2'));
    final usb = playing({
      'state': 'idle',
      'source': '',
      'control': {'source': 'usb', 'playing': false},
    });
    expect(describe(usb).source, 'USB · paused');
    final phone = playing({
      'source': 'usb',
      'usb': {'host': 'other'},
    });
    expect(describe(phone).title, 'Playing over USB');
    expect(describe(playing({'state': 'playing', 'source': 'linein'})), (
      source: 'Line-in',
      title: 'What is plugged in',
      subtitle: '',
    ));
    expect(describe(playing({'state': 'idle', 'source': ''})).title, 'Nothing playing');
  });

  test('escaped service names', () {
    expect(serviceName(r'Living\032Room'), 'Living Room');
    expect(serviceName(r'K\195\188che \(oben\)'), 'Küche (oben)');
    expect(serviceName('Küche'), 'Küche');
  });
}
