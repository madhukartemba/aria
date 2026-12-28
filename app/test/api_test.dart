import 'dart:convert';
import 'dart:io';

import 'package:aria/api/client.dart';
import 'package:aria/api/eq.dart';
import 'package:aria/api/status.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:http/http.dart' as http;
import 'package:http/testing.dart';

import 'fake.dart';

AriaClient answering(int code, List<int> body, [void Function(http.Request)? check]) => AriaClient(
  '192.0.2.1',
  client: MockClient((r) async {
    check?.call(r);
    return http.Response.bytes(body, code);
  }),
);

Matcher ariaError(Object message, {bool unreachable = false}) => throwsA(
  isA<AriaException>()
      .having((e) => e.message, 'message', message)
      .having((e) => e.unreachable, 'unreachable', unreachable),
);

void main() {
  group('against the fake speaker', () {
    late FakeSpeakers fake;
    late AriaClient music, idle, airplay, fresh;

    setUpAll(() async {
      fake = await FakeSpeakers.start(['Living Room=dlna', 'Kitchen=idle', 'Bedroom=airplay', 'Aria=setup']);
      [music, idle, airplay, fresh] = [for (var i = 0; i < 4; i++) fake.client(i)];
    });
    tearDownAll(() => fake.stop());

    test('status of a speaker that plays', () async {
      final s = await music.status();
      expect(s.name, 'Living Room');
      expect(s.source, 'dlna');
      expect(s.title, 'First Light');
      expect(s.playing, isTrue);
      expect(s.controls.seek, isTrue);
      expect(s.controls.duration, const Duration(seconds: 214));
      expect(s.brightness, 90);
      expect(s.setupAp, isEmpty);
    });

    test('status of an idle speaker', () async {
      final s = await idle.status();
      expect(s.active, isFalse);
      expect(s.playing, isFalse);
    });

    test('AirPlay has controls but no position', () async {
      final s = await airplay.status();
      expect(s.controls.available, isTrue);
      expect(s.controls.seek, isFalse);
      expect(s.controls.duration, Duration.zero);
      expect(s.airplayName, 'Fake phone');
    });

    test('play, pause, skip and seek', () async {
      await music.playPause();
      var s = await music.status();
      expect(s.playing, isFalse);
      expect(s.active, isTrue);
      await music.seek(const Duration(seconds: 90));
      expect((await music.status()).controls.position, const Duration(seconds: 90));
      await music.next();
      s = await music.status();
      expect(s.title, 'Überall Regen');
      await music.previous();
      await music.playPause();
      expect((await music.status()).title, 'First Light');
    });

    test('a refused command says why', () {
      expect(idle.playPause(), ariaError('Not available for this source'));
    });

    test('volume and mute', () async {
      await idle.setVolume(17);
      await idle.setMute(true);
      final s = await idle.status();
      expect((s.volume, s.muted), (17, true));
      await idle.setVolume(250);
      await idle.setMute(false);
      expect((await idle.status()).volume, 100);
    });

    test('name, chime and display', () async {
      expect(await idle.rename('  Küche & Büro '), 'Küche & Büro');
      await idle.setChime(false);
      await idle.setBrightness(5);
      final s = await idle.status();
      expect((s.name, s.chime, s.brightness), ('Küche & Büro', false, 5));
    });

    test('line-in, mixing and optical output', () async {
      var s = await idle.status();
      expect((s.lineIn, s.mixLineIn, s.optical), (true, false, false));
      await idle.setMixLineIn(true);
      await idle.setOptical(true);
      s = await idle.status();
      expect((s.lineIn, s.mixLineIn, s.optical), (true, true, true));
      await idle.setLineIn(false);
      s = await idle.status();
      expect((s.lineIn, s.mixLineIn), (false, true));
    });

    test('a display mounted upside down', () async {
      expect((await idle.status()).displayTurned, isFalse);
      await idle.setDisplayTurned(true);
      expect((await idle.status()).displayTurned, isTrue);
      await idle.setDisplayTurned(false);
      expect((await idle.status()).displayTurned, isFalse);
    });

    test('touch pads', () async {
      var s = await idle.status();
      expect((s.touch, s.touchTurned, s.bluetoothNote), (true, false, ''));
      await idle.setTouchTurned(true);
      s = await idle.status();
      expect((s.touch, s.touchTurned), (true, true));
      await idle.setTouch(false);
      s = await idle.status();
      expect((s.touch, s.touchTurned), (false, true));
      await idle.setTouch(true);
      await idle.setTouchTurned(false);
    });

    test('Bluetooth, pairing and the light in the room', () async {
      var s = await idle.status();
      expect((s.bluetooth, s.pairing, s.autoBrightness), (false, Duration.zero, true));
      await idle.setPairing(true); // turns it on
      s = await idle.status();
      expect(s.bluetooth, isTrue);
      expect(s.pairing.inSeconds, inInclusiveRange(170, 180));
      await idle.setPairing(false);
      await idle.setAutoBrightness(false);
      s = await idle.status();
      expect((s.bluetooth, s.pairing, s.autoBrightness), (true, Duration.zero, false));
      await idle.setBluetooth(false);
      await idle.setAutoBrightness(true);
      await idle.forgetBrightness();
      expect((await idle.status()).learned, isFalse);
      await idle.setBrightness(35);
      expect((await idle.status()).learned, isTrue);
      await idle.forgetBrightness();
      expect((await idle.status()).learned, isFalse);
    });

    test('headphones', () async {
      Future<Status> when(String state) async {
        for (var i = 0; i < 60; i++) {
          final s = await idle.status();
          if (s.bluetoothState == state) return s;
          await Future<void>.delayed(const Duration(milliseconds: 25));
        }
        fail('never $state');
      }

      expect(await idle.sinks(), isEmpty);
      await idle.setVolume(70);
      await idle.searchSinks(); // from off
      expect((await when('searching')).bluetoothSends, isTrue);
      await when('waiting');
      final found = await idle.sinks();
      expect([for (final x in found) (x.name, x.saved)], contains(('Fake Buds', false)));
      await idle.playOn(found.first.id);
      final s = await when('connected');
      expect((s.headphones, s.volume, s.playsHere), ('Fake Buds', 40, false));
      expect((await idle.sinks()).first.connected, isTrue);
      await idle.setPlaysHere(true);
      expect((await idle.status()).playsHere, isTrue);
      await idle.setPlaysHere(false);
      await idle.playOn(found.last.id); // is switched off
      await when('no answer');
      await idle.playOn(null, on: false);
      final after = await idle.status();
      expect((after.bluetooth, after.bluetoothSends, after.headphones, after.volume), (false, false, '', 70));
      expect((await idle.sinks()).where((x) => x.saved), hasLength(1));
      await idle.forgetBluetooth();
      expect(await idle.sinks(), isEmpty);
      await expectLater(idle.playOn('rubbish'), throwsA(isA<AriaException>()));
    });

    test('the microphone', () async {
      expect((await idle.status()).followsNoise, isFalse);
      await idle.setFollowsNoise(true);
      expect((await idle.status()).followsNoise, isTrue);
      await idle.setFollowsNoise(false);
      await idle.checkSound();
      expect((await idle.status()).soundCheck, 'listening');
      await Future<void>.delayed(const Duration(milliseconds: 600));
      expect((await idle.status()).soundCheck, 'heard');
      await expectLater(airplay.checkSound(), throwsA(isA<AriaException>()));
    });

    test('output delay', () async {
      expect((await idle.status()).outputDelay, 0);
      await idle.setOutputDelay(235);
      expect((await idle.status()).outputDelay, 235);
      await idle.setOutputDelay(0);
      expect(Status.fromJson({}).outputDelay, isNull, reason: 'older firmware has none');
    });

    test('sleep timer, tone and restart', () async {
      expect((await airplay.status()).sleep, Duration.zero);
      await airplay.setSleep(30);
      expect((await airplay.status()).sleep!.inMinutes, inInclusiveRange(29, 30));
      await airplay.setSleep(0);
      expect((await airplay.status()).sleep, Duration.zero);
      expect(Status.fromJson({}).sleep, isNull, reason: 'older firmware has none');
      await airplay.tone(660, 250);
      expect(airplay.tone(5, 250), ariaError(startsWith('freq')));
      await airplay.restart();
      expect((await airplay.status()).playing, isFalse);
    });

    test('every equalizer preset and type survives the round trip', () async {
      final all = [
        ...Eq.presets.values,
        [for (final t in BandType.values) const Band(BandType.peak, 1234.5, -3.25, 1.5).withType(t)],
      ];
      for (final bands in all) {
        final sent = Eq(autoPreamp: false, preamp: -4.5, bands: bands);
        final got = await music.setEq(sent);
        expect(got.toText(), sent.toText());
      }
      expect((await music.eq()).bands, hasLength(BandType.values.length));
      expect((await music.status()).eqOn, isTrue);
    });

    test('a bad equalizer band is refused with the line', () {
      const eq = Eq(bands: [Band(BandType.peak, 5, 0, 1)]);
      expect(music.setEq(eq), ariaError(startsWith('line 3: out of range')));
    });

    test('Wi-Fi setup of a new speaker', () async {
      final before = await fresh.status();
      expect((before.setupAp, before.ip, before.join), ('Aria-Setup-FA4E', '', 'idle'));
      final networks = await fresh.scanWifi();
      expect(networks.map((n) => n.ssid), contains('Café Guest'));
      expect(networks.last.secure, isFalse);

      Future<Status> outcome() async {
        for (;;) {
          final s = await fresh.status();
          if (s.join != 'trying') return s;
          await Future<void>.delayed(const Duration(milliseconds: 50));
        }
      }

      await fresh.joinWifi('Fake Wi-Fi', 'wrong password');
      expect((await fresh.status()).join, 'trying');
      final failed = await outcome();
      expect((failed.join, failed.joinReason, failed.ip), ('failed', 15, ''));

      await fresh.joinWifi('Fake Wi-Fi', 'a+b & c=d%20é');
      final ok = await outcome();
      expect((ok.join, ok.ssid), ('ok', 'Fake Wi-Fi'));
      expect(ok.ip, isNotEmpty);
    });
  });

  group('requests', () {
    test('Wi-Fi details are form-encoded', () async {
      await answering(200, utf8.encode('{"ok":true}'), (r) {
        expect(r.url.path, '/api/wifi');
        expect(r.body, 'ssid=My+Net%26Co&password=a%2Bb+%25%C3%A9');
      }).joinWifi('My Net&Co', 'a+b %é');
    });

    test('bad names are not even sent', () {
      final c = answering(200, [], (_) => fail('sent'));
      expect(c.rename('  '), ariaError('Enter a name'));
      expect(c.rename('ü' * 25), ariaError('This name is too long'));
      expect(c.rename('a\nb'), ariaError(contains('characters')));
    });
  });

  group('odd answers', () {
    test('an old firmware without the newer fields', () async {
      final s = await answering(
        200,
        utf8.encode('{"name":"Old","state":"playing","source":"tcp","volume":30}'),
      ).status();
      expect(s.playing, isTrue);
      expect(s.controls.available, isFalse);
      expect((s.chime, s.brightness, s.displayTurned), (null, null, null));
      expect((s.lineIn, s.mixLineIn, s.optical, s.touch), (null, null, null, null));
      expect((s.bluetooth, s.pairing, s.autoBrightness), (null, Duration.zero, null));
      expect((s.followsNoise, s.headphones, s.learned), (null, '', false));
    });

    test('a title cut inside a character', () async {
      final body = [...utf8.encode('{"name":"A","track":{"title":"caf'), 0xc3, ...utf8.encode('"}}')];
      expect((await answering(200, body).status()).title, startsWith('caf'));
    });

    test('something else than an Aria', () {
      expect(answering(200, utf8.encode('<html>router</html>')).status(), ariaError(contains('like an Aria')));
      expect(answering(200, utf8.encode('[]')).eq(), ariaError(contains('like an Aria')));
      expect(answering(500, utf8.encode('<html>')).status(), ariaError(contains('500')));
    });

    test('nobody there', () {
      final c = AriaClient('x', client: MockClient((_) => throw const SocketException('no route')));
      expect(c.status(), ariaError('Could not reach the speaker', unreachable: true));
    });

    test('a request that hangs does not block the next one', () async {
      var asked = 0;
      final server = await ServerSocket.bind('127.0.0.1', 0);
      addTearDown(server.close);
      server.listen((s) {
        if (asked++ == 0) return; // like a speaker that lost its power
        s.write('HTTP/1.1 200 OK\r\nContent-Length: 13\r\n\r\n{"name":"Up"}');
      });
      final c = AriaClient('127.0.0.1', port: server.port, patience: const Duration(milliseconds: 300));
      await expectLater(c.status(), ariaError('Could not reach the speaker', unreachable: true));
      expect((await c.status()).name, 'Up');
    });
  });

  group('equalizer', () {
    test('text format', () {
      const eq = Eq(bands: [Band(BandType.peak, 105, -3.5, 1.41), Band(BandType.highPass, 30, 0, .71, on: false)]);
      expect(
        eq.toText(),
        'EQ: ON\nPreamp: auto\n'
        'Filter 1: ON PK Fc 105.00 Hz Gain -3.50 dB Q 1.410\n'
        'Filter 2: OFF HP Fc 30.00 Hz Q 0.710\n',
      );
    });

    test('curves have the right gain where it is known', () {
      expect(const Band(BandType.peak, 1000, 6, 2).db(1000), closeTo(6, 1e-9));
      expect(const Band(BandType.lowShelf, 100, 5, .71).db(1), closeTo(5, .01));
      expect(const Band(BandType.lowShelf, 100, 5, .71).db(20000), closeTo(0, .01));
      expect(const Band(BandType.highShelf, 1000, -4, .71).db(20000), closeTo(-4, .05));
      expect(const Band(BandType.lowPass, 1000, 0, .7071).db(1000), closeTo(-3.01, .01));
      expect(const Band(BandType.highPass, 1000, 0, .7071).db(100), closeTo(-40, .1));
      expect(const Band(BandType.notch, 50, 0, 8).db(50), lessThan(-60));
      const both = Eq(bands: [Band(BandType.peak, 1000, 6, 1), Band(BandType.peak, 1000, 3, 1, on: false)]);
      expect(both.db(1000), closeTo(6, 1e-9));
    });

    test('bands stay within what the firmware takes', () {
      final b = const Band(BandType.peak, 1000, 0, 20).copyWith(freq: 5, gain: 40).withType(BandType.lowShelf);
      expect((b.freq, b.gain, b.q), (20, 15, .71));
      var eq = const Eq();
      for (var i = 0; i < 12; i++) {
        eq = eq.addBand();
      }
      expect(eq.bands, hasLength(10));
      expect(eq.bands.first.freq, closeTo(693, 1));
    });
  });
}
