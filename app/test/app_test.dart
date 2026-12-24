import 'dart:io';

import 'package:aria/api/eq.dart';
import 'package:aria/main.dart';
import 'package:aria/setup_wifi.dart';
import 'package:aria/speaker.dart';
import 'package:aria/speakers.dart';
import 'package:aria/ui/eq_page.dart';
import 'package:aria/ui/setup_page.dart';
import 'package:aria/ui/theme.dart';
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

  Future<void> start(WidgetTester t, List<String> which) => t.runAsync(() async {
    fake = await FakeSpeakers.start(which);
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
    await t.pumpWidget(AriaApp(speakers, Look(await SharedPreferences.getInstance())));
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
    await t.pump(const Duration(seconds: 12)); // until the unused connection is closed
  });

  testWidgets('light, dark or as the phone, and remembered', (t) async {
    addTearDown(t.platformDispatcher.clearPlatformBrightnessTestValue);
    final prefs = await SharedPreferences.getInstance();
    await t.pumpWidget(AriaApp(speakers, Look(prefs)));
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
