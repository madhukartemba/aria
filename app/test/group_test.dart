import 'dart:async';
import 'dart:io';

import 'package:aria/api/client.dart';
import 'package:aria/api/status.dart';
import 'package:aria/saved_group.dart';
import 'package:aria/speaker.dart';
import 'package:aria/speakers.dart';
import 'package:aria/ui/widgets.dart';
import 'package:flutter/services.dart' show MethodCall, MethodChannel;
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'fake.dart';

/// Playing together, against the fake speakers.
void main() {
  late FakeSpeakers fake;
  late Speakers speakers;
  late List<Speaker> s;

  Future<void> start(List<String> which) async {
    HttpOverrides.global = null;
    SharedPreferences.setMockInitialValues({});
    speakers = Speakers(await SharedPreferences.getInstance());
    fake = await FakeSpeakers.start(which);
    s = [for (final p in fake.ports) await speakers.add('127.0.0.1:$p')];
  }

  Future<void> ask() => Future.wait([for (final x in s) x.refresh()]);
  Future<List<String>> members(Speaker x) async => [for (final m in (await x.client.group()).members) m.address];

  group('regrouping', () {
    setUp(() => start(['Living Room=dlna', 'Kitchen=idle', 'Bath=airplay', 'Garden=idle']));
    tearDown(() {
      fake.stop();
      speakers.dispose();
    });

    test('makes speakers play along, and ends it', () async {
      final [living, kitchen, _, garden] = s;
      expect((living.status!.group, speakers.leaderOf(kitchen)), (0, null));
      final g = await speakers.regroup(living, {kitchen.address, garden.address});
      expect(
        [for (final m in g.members) (m.address, m.id, m.state)],
        [(kitchen.address, kitchen.id, 'playing'), (garden.address, garden.id, 'playing')],
      );
      expect(g.max, 4);
      await ask();
      expect(living.status!.group, 2);
      expect((speakers.leaderOf(kitchen), speakers.leaderOf(living)), (living, null));
      expect(speakers.followersOf(living), [garden, kitchen]);
      expect(describe(kitchen, speakers.leaderOf(kitchen)), (
        source: 'With Living Room',
        title: 'First Light',
        subtitle: 'The Paper Boats — Harbour Songs',
      ));

      expect((await speakers.regroup(living, {})).members, isEmpty);
      await ask();
      expect((speakers.leaderOf(kitchen), kitchen.status!.source), (null, ''));
    });

    test('a speaker is in one group only', () async {
      final [living, kitchen, bath, garden] = s;
      await speakers.regroup(living, {kitchen.address, garden.address});
      await ask();
      // Another leader takes one of them.
      await speakers.regroup(bath, {kitchen.address});
      await ask();
      expect(await members(living), [garden.address]);
      expect((speakers.leaderOf(kitchen), speakers.leaderOf(garden)), (bath, living));
      // A leader joins: its group ends, and it leads no more.
      await speakers.regroup(living, {garden.address, bath.address});
      await ask();
      expect(await members(bath), isEmpty);
      expect(speakers.leaderOf(kitchen), isNull);
      expect(speakers.leaderOf(bath), living);
      // A member leads: it leaves the group that it was in.
      await speakers.regroup(garden, {kitchen.address});
      await ask();
      expect(await members(living), [bath.address]);
      expect((speakers.leaderOf(garden), speakers.leaderOf(kitchen)), (null, garden));
    });

    test('low delay for line-in', () async {
      final [living, kitchen, _, _] = s;
      final before = await speakers.regroup(living, {kitchen.address});
      expect((before.low, before.direct), (false, false));
      final g = await living.client.setLowDelay(true);
      expect((g.low, g.direct, g.members.length), (true, true, 1));
      // Another choice of speakers does not change it.
      expect((await speakers.regroup(living, {})).low, isTrue);
      expect((await living.client.setLowDelay(false)).low, isFalse);
      expect(Group.fromJson(const {'max': 4}).low, isNull); // older firmware
    });

    test('saved groups', () async {
      final [living, kitchen, bath, garden] = s;
      expect(speakers.groups.single.name, SavedGroup.everywhere);
      expect(speakers.groups.single.speakers, hasLength(4));
      final wet = SavedGroup('Wet', [kitchen.id, bath.id]), out = SavedGroup('Out', [kitchen.id, garden.id]);
      speakers
        ..saveGroup(wet)
        ..saveGroup(out);
      expect([for (final g in speakers.groups) g.name], [SavedGroup.everywhere, 'Wet', 'Out']);

      // The one that plays leads, although it is not the first.
      expect(await speakers.startGroup(wet), isEmpty);
      expect(await members(bath), [kitchen.address]);
      expect((speakers.leaderIn(wet), speakers.leaderIn(out)), (bath, null));
      // A speaker can be in several, but plays in one.
      await speakers.startGroup(out);
      expect((speakers.leaderIn(wet), speakers.leaderIn(out)), (null, kitchen));
      await speakers.startGroup(speakers.groups.first);
      expect(speakers.leaderIn(out), isNull);
      expect(await members(kitchen), <String>[]); // others play something, so one of them leads
      expect(speakers.leaderIn(speakers.groups.first), isNotNull);
      expect(living.reachable, isTrue);

      // They are still there after a restart, with the changes.
      final other = SavedGroup('Outside', [garden.id, living.id]);
      speakers
        ..saveGroup(other, out)
        ..deleteGroup(wet);
      final again = Speakers(await SharedPreferences.getInstance());
      expect([for (final g in again.groups) g.name], [SavedGroup.everywhere, 'Outside']);
      expect(again.speakersOf(again.groups.last).map((s) => s.name), ['Garden', 'Living Room']);
      await expectLater(again.startGroup(again.groups.last), throwsA(isA<AriaException>())); // not reached yet
      again.dispose();
    });

    test('saved groups are the same everywhere', () async {
      final [living, kitchen, bath, garden] = s;
      final wet = SavedGroup('Wet', [kitchen.id, bath.id]);
      speakers.saveGroup(wet);
      Future<List<String>> lists() async => [for (final x in s) await x.client.savedGroups()];
      Future<void> settled(String text) async {
        for (var i = 0; i < 100 && !(await lists()).every((l) => l == text); i++) {
          await speakers.syncGroups();
          await Future<void>.delayed(const Duration(milliseconds: 20));
        }
        expect(await lists(), everyElement(text));
      }

      final wetLine = 'Wet\t${kitchen.id} ${bath.id}\n';
      await settled('rev 1\n$wetLine');

      // Changed on a computer, at one of them only: the app gets it and tells the others, and keeps its own changes.
      final outLine = 'Ünten\t${garden.id} ${living.id}\n';
      await garden.client.setSavedGroups('rev 4\n$wetLine$outLine');
      await expectLater(garden.client.setSavedGroups('rev 3\n'), throwsA(isA<AriaException>()));
      speakers.saveGroup(SavedGroup('Damp', [bath.id, garden.id]), wet);
      final all = 'Damp\t${bath.id} ${garden.id}\n$outLine';
      await settled('rev 5\n$all');
      expect([for (final g in speakers.savedGroups) g.name], ['Damp', 'Ünten']);

      // Groups that were made while no speaker could be reached are added.
      SharedPreferences.setMockInitialValues({
        'groups': [
          SavedGroup('Old', [living.id, bath.id]).toJson(),
          wet.toJson(),
        ],
      });
      final old = Speakers(await SharedPreferences.getInstance());
      expect([for (final g in old.savedGroups) g.name], ['Old', 'Wet']);
      await old.add('127.0.0.1:${living.port}');
      await old.syncGroups();
      expect([for (final g in old.savedGroups) g.name], ['Damp', 'Ünten', 'Old', 'Wet']);
      expect((await SharedPreferences.getInstance()).getStringList('groups'), isNull);
      old.dispose();
      await settled('rev 6\n${all}Old\t${living.id} ${bath.id}\n$wetLine');
    });

    test('which list counts', () {
      const a = SavedList(2, []),
          b = SavedList(2, [
            SavedGroup('A', ['0']),
          ]);
      expect((a.counts(b), b.counts(a), a.counts(a)), (false, true, false));
      expect(const SavedList(3, []).counts(b), isTrue);
      expect(SavedList.parse(b.text).text, b.text);
      expect(() => SavedList.parse('<html>'), throwsFormatException);
    });

    test('sides and limit', () async {
      final living = s.first;
      expect((living.channel, living.volumeLimit), ('stereo', 100));
      living
        ..setVolume(80)
        ..setChannel('left')
        ..setVolumeLimit(60);
      expect((living.channel, living.volumeLimit, living.volume), ('left', 60, 60)); // at once
      await Future<void>.delayed(const Duration(milliseconds: 300));
      await living.refreshAfterChange();
      expect((living.status!.channel, living.status!.volumeLimit, living.status!.volume), ('left', 60, 60));
      living.setVolume(90);
      expect(living.volume, 60);
      expect(Status.fromJson(const {}).volumeLimit, isNull); // older firmware
    });

    test('what the speaker refuses', () async {
      await expectLater(
        s[0].client.setGroup([for (var i = 1; i < 6; i++) '10.0.0.$i']),
        throwsA(isA<AriaException>().having((e) => e.message, 'message', contains('4 speakers'))),
      );
      await expectLater(s[0].client.setGroup([s[0].address]), throwsA(isA<AriaException>()));
      expect(await members(s[0]), isEmpty);
    });
  });

  testWidgets('ticking a speaker, and its leader\'s controls on its page', (t) async {
    t.view
      ..physicalSize = const Size(1080, 2400)
      ..devicePixelRatio = 2.625;
    addTearDown(t.view.reset);
    await t.runAsync(() => start(['Living Room=dlna', 'Kitchen=idle', 'Bath=idle']));
    addTearDown(() => fake.stop());
    Future<void> until(bool Function() ok) async {
      for (var i = 0; i < 120 && !ok(); i++) {
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 30)));
        await t.pump(const Duration(milliseconds: 100));
      }
      expect(ok(), isTrue);
    }

    bool shown(Object what) => (what is Finder ? what : find.text(what as String)).evaluate().isNotEmpty;

    await t.pumpWidget(await ariaApp(speakers));
    await t.tap(find.text('Living Room'));
    await until(() => shown('Play together') && shown('Off'));
    await t.tap(find.text('Play together'));
    await until(() => find.byType(CheckboxListTile).evaluate().length == 2 && !shown('Equalizer'));
    expect(find.byType(Slider), findsOneWidget); // only the leader's volume
    await t.tap(find.text('Kitchen'));
    await until(() => shown('Plays along'));
    expect(find.byType(Slider), findsNWidgets(3)); // and one for all

    final low = find.widgetWithText(SwitchListTile, 'Low delay');
    await until(() => shown(low) && !t.hasRunningAnimations);
    await t.tap(low);
    await until(() => shown('Line-in is about 60 ms behind, USB 85'));

    await t.pageBack();
    await until(() => shown('With Kitchen') && !shown('Other speakers') && shown('All 2 speakers'));
    expect(shown('Leader'), isTrue);
    // A slider for all, which keeps the difference between them.
    expect((shown('All 2 speakers'), find.byType(GroupVolume).evaluate().length), (true, 1));
    final [living, kitchen, _] = s;
    living.setVolume(60);
    kitchen.setVolume(40);
    await until(() => living.volume == 60 && kitchen.volume == 40);
    final all = find.descendant(of: find.byType(GroupVolume), matching: find.byType(Slider));
    final slider = t.widget<Slider>(all);
    slider.onChangeStart!(60);
    slider.onChanged!(80);
    await until(() => shown('80'));
    expect((living.volume, kitchen.volume), (80, 60));
    await t.pageBack();
    await until(() => shown('With Living Room') && shown('Speakers') && !shown('Play together'));
    expect(find.text('Leader'), findsOneWidget);
    await t.tap(find.text('Kitchen'));
    await until(() => shown('The Paper Boats — Harbour Songs') && shown(find.byTooltip('Next')));
    await t.tap(find.byTooltip('Next')); // the leader's
    await until(() => shown('Überall Regen'));

    await t.pumpWidget(const SizedBox());
    speakers.hide();
    // Requests still under way finish, then the unused connections close.
    for (var i = 0; i < 10; i++) {
      await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 30)));
      await t.pump(const Duration(milliseconds: 100));
    }
    await t.pump(const Duration(seconds: 12));
  });

  testWidgets('making a saved group, starting and ending it', (t) async {
    t.view
      ..physicalSize = const Size(1080, 2400)
      ..devicePixelRatio = 2.625;
    addTearDown(t.view.reset);
    await t.runAsync(() => start(['Living Room=dlna', 'Kitchen=idle', 'Bath=idle']));
    addTearDown(() => fake.stop());
    Future<void> until(bool Function() ok) async {
      for (var i = 0; i < 120 && !ok(); i++) {
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 30)));
        await t.pump(const Duration(milliseconds: 100));
      }
      expect(ok(), isTrue);
    }

    /// The bars of a speaker that plays never stop moving, so wait for the pages and sheets.
    Future<void> settle() async {
      for (var i = 0; i < 8; i++) {
        await t.pump(const Duration(milliseconds: 100));
      }
    }

    bool shown(String text) => find.text(text).evaluate().isNotEmpty;
    bool on(String name) => t.widget<FilterChip>(find.widgetWithText(FilterChip, name)).selected;

    await t.pumpWidget(await ariaApp(speakers));
    await until(() => shown('Everywhere') && shown('New group'));
    await t.tap(find.text('New group'));
    await until(() => shown('Save') && !shown('Everywhere'));
    await settle();
    bool ready() => t.widget<FilledButton>(find.widgetWithText(FilledButton, 'Save')).onPressed != null;
    await t.tap(find.text('Downstairs'));
    await t.tap(find.widgetWithText(CheckboxListTile, 'Kitchen'));
    await t.pump();
    expect(ready(), isFalse);
    await t.tap(find.widgetWithText(CheckboxListTile, 'Living Room'));
    await t.pump();
    expect(ready(), isTrue);
    await t.tap(find.text('Save'));
    await until(() => shown('Everywhere') && shown('Downstairs') && !shown('Save'));
    await settle();
    await t.tap(find.text('Downstairs'));
    await until(() => on('Downstairs') && shown('With Kitchen') && shown('With Living Room'));
    expect(on('Everywhere'), isFalse);
    await until(() => find.byType(CircularProgressIndicator).evaluate().isEmpty);
    await t.tap(find.text('Downstairs'));
    await until(() => !on('Downstairs') && !shown('With Kitchen'));
    await t.longPress(find.text('Downstairs'));
    await until(() => shown('Delete'));
    await settle();
    await t.tap(find.text('Delete'));
    await until(() => !shown('Downstairs') && !shown('Delete'));

    await t.pumpWidget(const SizedBox());
    speakers.hide();
    for (var i = 0; i < 10; i++) {
      await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 30)));
      await t.pump(const Duration(milliseconds: 100));
    }
    await t.pump(const Duration(seconds: 12));
  });

  testWidgets('this phone joins and leaves', (t) async {
    t.view
      ..physicalSize = const Size(1080, 2400)
      ..devicePixelRatio = 2.625;
    addTearDown(t.view.reset);
    const channel = MethodChannel('aria/phone_speaker'), at = '192.0.2.77';
    final messenger = t.binding.defaultBinaryMessenger;
    final calls = <String>[];
    var running = false;
    Future<void> changed(String? why) {
      running = why == null && calls.last == 'start';
      return messenger.handlePlatformMessage(
        channel.name,
        channel.codec.encodeMethodCall(MethodCall('changed', why)),
        null,
      );
    }

    messenger.setMockMethodCallHandler(channel, (call) async {
      switch (call.method) {
        case 'supported':
          return true;
        case 'running':
          return running;
        case 'start':
          calls.add('start');
          expect((call.arguments as Map)['id'], matches(r'^02[0-9A-F]{10}$'));
          Future<void>.delayed(const Duration(milliseconds: 100), () => changed(null));
          return at;
        case 'stop':
          calls.add('stop');
          running = false;
      }
      return null;
    });
    addTearDown(() => messenger.setMockMethodCallHandler(channel, null));

    await t.runAsync(() => start(['Living Room=dlna', 'Kitchen=idle']));
    addTearDown(() => fake.stop());
    final flashed = <String>{};
    Future<void> until(bool Function() ok) async {
      for (var i = 0; i < 120 && !ok(); i++) {
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 30)));
        await t.pump(const Duration(milliseconds: 100));
        if (find.text('Volume of all').evaluate().isNotEmpty) flashed.add('volume');
        if (find.textContaining('Speaker at').evaluate().isNotEmpty) flashed.add('stranger');
      }
      expect(ok(), isTrue);
    }

    bool shown(String text) => find.text(text).evaluate().isNotEmpty;
    // Asked over a connection of its own: the app's may be waiting for the next frame.
    Future<List<String>> led() async => (await t.runAsync(() async {
      final client = fake.client(0);
      final list = [for (final m in (await client.group()).members) m.address];
      client.close();
      return list;
    }))!;
    bool ticked() => t.widget<CheckboxListTile>(find.byType(CheckboxListTile).first).value!;
    final phone = find.byType(CheckboxListTile).first;
    // The page has settled: nothing is being changed.
    bool ready() => t.widget<CheckboxListTile>(phone).onChanged != null;

    await t.pumpWidget(await ariaApp(speakers));
    await t.tap(find.text('Living Room'));
    await until(() => shown('Play together') && shown('Off'));
    await t.tap(find.text('Play together'));
    await until(() => shown("At the phone's own volume") && !shown('Equalizer'));
    await t.tap(find.text('Kitchen'));
    await until(() => shown('Plays along') && ready());
    await t.tap(phone);
    await until(() => ticked() && speakers.phoneSpeaker.running && ready());
    expect(await led(), unorderedEquals([s[1].address, at]));
    expect(find.textContaining('Speaker at'), findsNothing); // it is not a stranger
    expect(speakers.companionsOf(s[0]), ['Kitchen', 'this phone']);

    await t.tap(phone); // the others stay
    await until(() => !ticked() && ready());
    expect(calls, ['start', 'stop']);
    expect(await led(), [s[1].address]);
    expect(speakers.phoneSpeaker.leader, '');

    // Stopped in the notification, or by itself.
    await t.tap(phone);
    await until(() => ticked() && speakers.phoneSpeaker.running && ready());
    unawaited(changed('Living Room no longer sends to this phone'));
    await until(() => !ticked() && speakers.phoneSpeaker.leader.isEmpty && ready());
    expect(await led(), [s[1].address]);
    expect(shown('Living Room no longer sends to this phone'), isTrue);

    // Alone with the leader there is no volume of all, not even while it joins or leaves.
    await until(() => !shown('Living Room no longer sends to this phone')); // it covers the button
    await t.tap(find.text('Kitchen'));
    await until(() => !shown('Volume of all') && ready());
    expect(await led(), isEmpty);
    flashed.clear();
    await t.tap(phone);
    await t.pump();
    expect(ticked(), isTrue); // at once
    await until(() => speakers.phoneSpeaker.running && ready());
    expect(await led(), [at]);
    await t.tap(phone);
    await t.pump();
    expect(ticked(), isFalse);
    await until(() => speakers.phoneSpeaker.leader.isEmpty && ready());
    expect(await led(), isEmpty);
    expect(flashed, isEmpty);

    await t.pumpWidget(const SizedBox());
    speakers.hide();
    for (var i = 0; i < 10; i++) {
      await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 30)));
      await t.pump(const Duration(milliseconds: 100));
    }
    await t.pump(const Duration(seconds: 12));
  });
}
