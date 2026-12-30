import 'dart:io';

import 'package:aria/api/eq.dart';
import 'package:aria/setup_wifi.dart';
import 'package:aria/speaker.dart';
import 'package:aria/speakers.dart';
import 'package:aria/ui/eq_page.dart';
import 'package:aria/ui/setup_page.dart';
import 'package:aria/ui/theme.dart';
import 'package:aria/ui/widgets.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'fake.dart';

/// The screens against the fake speaker: real requests, so real time (runAsync).
void main() {
  late FakeSpeakers fake;
  late Speakers speakers;

  setUp(() async {
    HttpOverrides.global = null; // flutter_test answers every request with an error otherwise
    SharedPreferences.setMockInitialValues({});
    speakers = Speakers(await SharedPreferences.getInstance());
  });

  Future<void> start(WidgetTester t, List<String> which, [List<String> options = const []]) => t.runAsync(() async {
    fake = await FakeSpeakers.start(which, options);
    addTearDown(fake.stop);
  });

  /// Runs the app until something is true.
  Future<void> until(WidgetTester t, bool Function() ok) async {
    for (var i = 0; i < 100 && !ok(); i++) {
      await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 30)));
      await t.pump(const Duration(milliseconds: 100));
    }
    expect(ok(), isTrue);
  }

  bool shown(Finder f) => f.evaluate().isNotEmpty;

  testWidgets('play on headphones and back', (t) async {
    await start(t, ['Garden=dlna']);
    await t.runAsync(() => speakers.add('127.0.0.1:${fake.ports[0]}'));
    await t.pumpWidget(await ariaApp(speakers));
    final s = speakers.all.first;
    await until(t, () => shown(find.text('Garden')));
    await t.tap(find.text('Garden'));
    await until(t, () => shown(find.byTooltip('Settings')));
    await t.scrollUntilVisible(find.text('Play on'), 100, scrollable: find.byType(Scrollable).last);
    await t.tap(find.text('Play on'));
    // Searches without being asked, and goes back to how it was when nothing is chosen
    await until(t, () => shown(find.text('Looking around…')) && shown(find.text('Fake Buds')));
    await until(t, () => s.status!.bluetoothSends && s.status!.bluetoothState == 'waiting');
    await t.pageBack();
    await until(t, () => !s.status!.bluetooth! && !s.status!.bluetoothSends);

    await until(t, () => shown(find.text('Play on')) && !shown(find.text('Nearby')));
    await t.tap(find.text('Play on'));
    await until(t, () => shown(find.text('Fake Buds')));
    await t.tap(find.text('Fake Buds'));
    await until(t, () => shown(find.text('Connected')) && s.status!.headphones == 'Fake Buds');
    await t.pageBack();
    await until(t, () => shown(find.text('Fake Buds')) && !shown(find.text('Nearby')));
    expect(s.status!.headphones, 'Fake Buds', reason: 'leaving the page keeps what was chosen');
    await t.tap(find.text('Play on'));
    await until(t, () => shown(find.text('Here as well')));
    await t.tap(find.text('This speaker'));
    await until(t, () => !s.status!.bluetoothSends && !shown(find.text('Here as well')));
    await t.pageBack();
    await until(t, () => !shown(find.text('Nearby')));
    await t.pumpWidget(const SizedBox());
    speakers.hide();
    for (var i = 0; i < 5; i++) {
      await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 50)));
      await t.pump(); // the last answers
    }
    await t.pump(const Duration(seconds: 12)); // until the unused connection is closed
  });

  testWidgets('list, player and equalizer', (t) async {
    t.view
      ..physicalSize = const Size(1080, 2400)
      ..devicePixelRatio = 2.625;
    addTearDown(t.view.reset);
    await start(t, ['Living Room=dlna', 'Kitchen=idle']);
    await t.runAsync(() async {
      for (final p in fake.ports) {
        await speakers.add('127.0.0.1:$p');
      }
    });
    await t.pumpWidget(await ariaApp(speakers));
    expect(find.text('Living Room'), findsOneWidget);
    expect(find.text('First Light'), findsOneWidget);
    expect(find.text('Ready'), findsOneWidget);

    await t.tap(find.text('Living Room'));
    await until(t, () => shown(find.text('The Paper Boats — Harbour Songs')));
    await t.tap(find.byTooltip('Next'));
    await until(t, () => shown(find.text('Überall Regen')));

    await t.tap(find.text('Equalizer'));
    await until(t, () => shown(find.text('Bass')));
    await t.tap(find.text('Bass'));
    await until(t, () => shown(find.text('+5.0 dB')));
    // With a connection of its own: the app's may be busy while the test's clock stands still.
    final other = fake.client(0);
    addTearDown(other.close);
    Future<Eq> sent(bool Function(Eq) ok) async {
      late Eq eq;
      for (var i = 0; i < 50; i++) {
        await t.pump(const Duration(milliseconds: 100));
        eq = (await t.runAsync(other.eq))!;
        if (ok(eq)) break;
      }
      return eq;
    }

    final eq = await sent((e) => e.bands.isNotEmpty);
    expect((eq.on, eq.bands.single.gain), (true, 5));

    // Drag the band's dot (90 Hz, +5 dB) down and to the right.
    final graph = t.getTopLeft(find.byType(EqGraph)), width = t.getSize(find.byType(EqGraph)).width;
    final dot = graph + Offset(28 + (width - 32) * .2177, 6 + 194 * 11 / 32);
    await t.dragFrom(dot, const Offset(60, 40));
    await until(t, () => !shown(find.text('+5.0 dB')));
    final dragged = (await sent((e) => e.bands.single.gain < 0)).bands.single;
    expect(dragged.gain, lessThan(0));
    expect(dragged.freq, greaterThan(150));

    await t.tap(find.byTooltip('Undo'));
    await until(t, () => shown(find.text('+5.0 dB')));
    await t.pumpWidget(const SizedBox());
    speakers.hide();
    // Requests still under way finish, then the unused connections close.
    for (var i = 0; i < 10; i++) {
      await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 30)));
      await t.pump(const Duration(milliseconds: 100));
    }
    await t.pump(const Duration(seconds: 12));
  });

  for (final fails in [false, true]) {
    testWidgets(fails ? 'new firmware that does not work' : 'new firmware for all speakers', (t) async {
      t.view
        ..physicalSize = const Size(1080, 2400)
        ..devicePixelRatio = 2.625;
      addTearDown(t.view.reset);
      await start(t, ['Kitchen=idle', 'Bath=idle'], ['--update', '1.0.1', if (fails) '--update-fails']);
      await t.runAsync(() async {
        for (final p in fake.ports) {
          await speakers.add('127.0.0.1:$p');
        }
      });
      await t.pumpWidget(await ariaApp(speakers));
      await until(t, () => shown(find.text('New firmware 1.0.1')) && shown(find.textContaining('Speakers update')));
      expect(find.textContaining('Installs by itself'), findsOneWidget);
      final s = speakers.all.first..setAutoUpdate(false);
      await until(t, () => s.firmware!.auto == false);

      await t.tap(find.text('Update now'));
      await until(t, () => find.textContaining('Loading, ').evaluate().length == 2);
      Future<void> later(bool Function() ok) async {
        for (var i = 0; i < 6 && !ok(); i++) {
          await t.runAsync(() => Future<void>.delayed(const Duration(seconds: 3)));
          await t.pump(const Duration(seconds: 3));
        }
        await until(t, ok);
      }

      await later(() => find.text(fails ? 'Did not work, the old version is back' : 'Updated').evaluate().length == 2);
      expect(s.status!.version, fails ? '1.0.0' : '1.0.1');
      expect(find.text('Everything is up to date'), fails ? findsNothing : findsOneWidget);
      await t.pump(const Duration(seconds: 40)); // the card goes, or offers it again
      await until(t, () => shown(find.text('Update now')) == fails && !shown(find.text('Updated')));
      await t.pumpWidget(const SizedBox());
      speakers.hide();
      await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 300)));
      await t.pump(const Duration(seconds: 12));
    });
  }

  testWidgets('light, dark or as the phone, and remembered', (t) async {
    addTearDown(t.platformDispatcher.clearPlatformBrightnessTestValue);
    final prefs = await SharedPreferences.getInstance();
    await t.pumpWidget(await ariaApp(speakers));
    Brightness now() => Theme.of(t.element(find.text('Speakers'))).brightness;
    Future<void> phone(Brightness b) async {
      t.platformDispatcher.platformBrightnessTestValue = b;
      await t.pump();
      await t.pump(const Duration(seconds: 1));
    }

    Future<void> choose(String what) async {
      await t.tap(find.byTooltip('Light or dark'));
      await t.pump();
      await t.pump(const Duration(seconds: 1));
      await t.tap(find.widgetWithText(CheckedPopupMenuItem<ThemeMode>, what));
      await t.pump();
      await t.pump(const Duration(seconds: 1));
    }

    await phone(Brightness.dark);
    expect(now(), Brightness.dark);
    await phone(Brightness.light);
    expect(now(), Brightness.light);
    await choose('Dark');
    expect((now(), Look(prefs).value), (Brightness.dark, ThemeMode.dark));
    await choose('Light');
    await phone(Brightness.dark);
    expect((now(), Look(prefs).value), (Brightness.light, ThemeMode.light));
    await choose('Same as phone');
    expect((now(), Look(prefs).value), (Brightness.dark, ThemeMode.system));
    await t.pumpWidget(const SizedBox());
    speakers.hide();
    await t.pump(const Duration(seconds: 2));
  });

  testWidgets('rename, sleep timer, sound, another Wi-Fi and restart', (t) async {
    t.view
      ..physicalSize = const Size(1080, 2400)
      ..devicePixelRatio = 2.625;
    addTearDown(t.view.reset);
    await start(t, ['Living Room=dlna']);
    final s = (await t.runAsync(() => speakers.add('127.0.0.1:${fake.ports[0]}')))!;
    await t.pumpWidget(await ariaApp(speakers));

    /// A sheet slides in: its buttons are not where they will be.
    Future<void> sheet(String text) async {
      await until(t, () => shown(find.text(text)));
      await t.pump(const Duration(seconds: 1));
    }

    // Holding a speaker in the list.
    await t.longPress(find.text('Living Room'));
    await sheet('Play a sound');
    await t.tap(find.text('Rename'));
    await until(t, () => shown(find.text('Save')));
    await t.enterText(find.byType(TextField), 'Balcony');
    await t.tap(find.text('Save'));
    await until(t, () => shown(find.text('Balcony')) && !shown(find.byType(AlertDialog)));

    // The name at the top of its page.
    await t.tap(find.text('Balcony'));
    await until(t, () => shown(find.text('Sleep timer')) && !shown(find.text('Speakers')));
    await t.tap(find.descendant(of: find.byType(AppBar), matching: find.text('Balcony')));
    await until(t, () => shown(find.text('Save')));
    await t.enterText(find.byType(TextField), 'Garden');
    await t.tap(find.text('Save'));
    await until(t, () => s.name == 'Garden' && !shown(find.byType(AlertDialog)));

    await t.tap(find.text('Sleep timer'));
    await sheet('30 minutes');
    await t.tap(find.text('30 minutes'));
    await until(t, () => shown(find.textContaining('29:')) || shown(find.text('30:00')));
    await until(t, () => !shown(find.text('45 minutes')));
    await t.tap(find.text('Sleep timer'));
    await sheet('Turn off');
    await t.tap(find.text('Turn off'));
    await until(t, () => s.status!.sleep == Duration.zero && !shown(find.text('Turn off')));

    await t.tap(find.byTooltip('Settings'));
    await until(t, () => shown(find.text('Name')) && !shown(find.byTooltip('Settings')));
    final delay = find.byWidgetPredicate((w) => w is Slider && w.max == 500);
    await t.scrollUntilVisible(delay, 100, scrollable: find.byType(Scrollable).last);
    await t.ensureVisible(delay);
    await t.pump();
    await t.tap(delay); // in the middle
    await until(t, () => s.status!.outputDelay == 250);
    expect(find.text('250 ms'), findsOneWidget);
    await t.scrollUntilVisible(find.text('Connect a phone'), 100, scrollable: find.byType(Scrollable).last);
    await t.pump();
    expect(find.text('Bluetooth'), findsWidgets); // the heading and the switch
    await t.tap(find.text('Connect a phone'));
    await until(t, () => shown(find.text('Choose “Garden” in its Bluetooth settings')));
    await t.scrollUntilVisible(find.text('Signal'), 200, scrollable: find.byType(Scrollable).last);
    expect(find.text('Strong (-52 dBm)'), findsOneWidget);
    s.setMuted(true);
    await until(t, () => s.status!.muted);
    await t.scrollUntilVisible(find.text('Play a sound'), 200, scrollable: find.byType(Scrollable).last);
    await t.tap(find.text('Play a sound'));
    await until(t, () => shown(find.text('Garden is muted')));

    await t.ensureVisible(find.text('Network'));
    await t.pump();
    await t.tap(find.text('Network'));
    await until(t, () => shown(find.text('Café Guest')) && !shown(find.text('Signal')));
    await t.tap(find.text('Fake Wi-Fi'));
    await until(t, () => shown(find.text('Join')));
    await t.enterText(find.byType(TextField), 'wrong password');
    await t.tap(find.text('Join'));
    await until(t, () => shown(find.text('Is the password right? Garden stays on Fake Wi-Fi.')));
    await t.tap(find.text('Try again'));
    await until(t, () => shown(find.text('Café Guest')));
    await t.tap(find.text('Café Guest')); // an open one
    await until(t, () => s.status!.ssid == 'Café Guest' && !shown(find.text('Change Wi-Fi')));
    expect(find.text('Café Guest'), findsOneWidget);

    await t.tap(find.text('Restart'));
    await until(t, () => shown(find.text('Restart Garden?')));
    await t.tap(find.widgetWithText(FilledButton, 'Restart'));
    await until(t, () => !s.status!.playing && !shown(find.text('Restart Garden?')));
    await t.pumpWidget(const SizedBox());
    speakers.hide();
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 300))); // the last requests
    await t.pump(const Duration(seconds: 12));
  });

  testWidgets("this phone's sound on a speaker", (t) async {
    const channel = MethodChannel('aria/phone_sound');
    final calls = <MethodCall>[];
    var answer = false;
    final messenger = t.binding.defaultBinaryMessenger;
    messenger.setMockMethodCallHandler(channel, (call) async {
      calls.add(call);
      return switch (call.method) {
        'supported' => true,
        'start' => answer,
        _ => null,
      };
    });
    addTearDown(() => messenger.setMockMethodCallHandler(channel, null));
    Future<void> android(String? to, String? problem) => messenger.handlePlatformMessage(
      channel.name,
      channel.codec.encodeMethodCall(MethodCall('changed', {'to': to, 'problem': problem})),
      null,
    );
    Finder tile(String text) => find.widgetWithText(SwitchListTile, text);
    bool on() => t.widget<SwitchListTile>(tile("Play this phone's sound")).value;

    await start(t, ['Living Room=idle']);
    final s = (await t.runAsync(() => speakers.add('127.0.0.1:${fake.ports[0]}')))!;
    await t.pumpWidget(await ariaApp(speakers));
    await t.tap(find.text('Living Room'));
    await until(t, () => shown(find.text("Play this phone's sound")) && !shown(find.text('Speakers')));
    await t.tap(find.text("Play this phone's sound"));
    await until(t, () => shown(find.text('Continue')));
    await t.pump(const Duration(seconds: 1));
    await t.tap(find.text('Continue')); // and "Cancel" in Android's own question
    await until(t, () => calls.last.method == 'start' && !shown(find.byType(AlertDialog)));
    expect(calls.last.arguments, {'address': s.address, 'host': '127.0.0.1', 'name': 'Living Room', 'low': false});
    expect(on(), isFalse);

    answer = true;
    await t.tap(find.text("Play this phone's sound"));
    await until(t, () => shown(find.text('Continue')));
    await t.pump(const Duration(seconds: 1));
    await t.tap(find.text('Continue'));
    await until(t, () => calls.where((c) => c.method == 'start').length == 2 && !shown(find.byType(AlertDialog)));
    await android(s.address, null);
    await until(t, on);
    expect(s.playsPhone, isTrue);
    await t.tap(find.text('Low delay')); // while it plays, without asking again
    await until(t, () => calls.last.method == 'low' && t.widget<SwitchListTile>(tile('Low delay')).value);
    expect(calls.last.arguments, isTrue);
    await t.tap(find.text("Play this phone's sound"));
    await until(t, () => calls.last.method == 'stop');

    await android(null, 'Living Room plays something else or is gone');
    await until(t, () => shown(find.text('Living Room plays something else or is gone')) && !on());
    // Explained once is enough.
    await t.tap(find.text("Play this phone's sound"));
    await until(t, () => calls.last.method == 'start');
    expect(find.byType(AlertDialog), findsNothing);
    await t.pumpWidget(const SizedBox());
    speakers.hide();
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 300)));
    await t.pump(const Duration(seconds: 12));
  });

  testWidgets('one slider for a group keeps the differences', (t) async {
    await start(t, ['A=dlna', 'B=idle', 'C=idle']);
    final all = (await t.runAsync(() => Future.wait([for (final p in fake.ports) speakers.add('127.0.0.1:$p')])))!;
    for (final (i, v) in const [50, 30, 0].indexed) {
      all[i].setVolume(v);
    }
    await until(t, () => all[0].status!.volume == 50 || all[0].volume == 50);
    await t.pumpWidget(MaterialApp(home: Material(child: GroupVolume(all))));
    Future<List<int>> drag(double to) async {
      final slider = t.widget<Slider>(find.byType(Slider));
      slider.onChangeStart!(slider.value);
      slider.onChanged!(to);
      await t.pump(const Duration(milliseconds: 100));
      return [for (final s in all) s.volume];
    }

    expect(await drag(60), [60, 40, 0]);
    expect(await drag(15), [15, 1, 0]);
    expect(await drag(0), [0, 0, 0]);
    expect(await drag(50), [50, 30, 0], reason: 'the differences come back');
    expect(await drag(100), [100, 80, 0]);
    for (final (i, v) in const [100, 80, 0].indexed) {
      final other = fake.client(i);
      addTearDown(other.close);
      var got = -1;
      for (var n = 0; n < 50 && got != v; n++) {
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 30)));
        await t.pump(const Duration(milliseconds: 50));
        got = (await t.runAsync(other.status))!.volume;
      }
      expect(got, v);
    }
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 12));
  });

  testWidgets('a new speaker: wrong password, then the right one', (t) async {
    await start(t, ['Aria=setup']);
    Speaker? done;
    await t.pumpWidget(
      MaterialApp(
        theme: ariaTheme(Brightness.dark),
        home: Builder(
          builder: (context) => TextButton(
            onPressed: () async => done = await Navigator.push(
              context,
              MaterialPageRoute<Speaker>(
                builder: (_) => SetupPage(speakers, wifi: const _Connected(), connect: () => fake.client(0)),
              ),
            ),
            child: const Text('go'),
          ),
        ),
      ),
    );
    await t.tap(find.text('go'));
    await until(t, () => shown(find.text('Find my Aria')));
    await t.tap(find.text('Find my Aria'));
    await until(t, () => shown(find.text('Name your speaker')));
    await t.enterText(find.byType(TextField), 'Balcony');
    await t.tap(find.text('Continue'));
    await until(t, () => shown(find.text('Fake Wi-Fi')));

    Future<void> join(String password) async {
      await t.tap(find.text('Fake Wi-Fi'));
      await until(t, () => shown(find.text('Join')));
      await t.enterText(find.byType(TextField), password);
      await t.tap(find.text('Join'));
    }

    await join('short');
    await until(t, () => shown(find.textContaining('8 to 63')));
    await t.tap(find.text('Cancel'));
    await until(t, () => !shown(find.text('Join')));
    await join('wrong password');
    await until(t, () => shown(find.text('Is the password right?')));
    await t.tap(find.text('Try again'));
    await until(t, () => shown(find.text('Choose your Wi-Fi')));
    await join('right password');
    await until(t, () => shown(find.text('Almost done')));

    // On the home network it is found by its announcement.
    await t.runAsync(() => speakers.found('Balcony', '127.0.0.1', fake.ports[0]));
    await until(t, () => done != null);
    expect(done!.name, 'Balcony');
  });
}

class _Connected extends SetupWifi {
  const _Connected();

  @override
  Future<bool> pick() async => true;
  @override
  Future<void> leave() async {}
}
