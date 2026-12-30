import 'dart:async';
import 'dart:io';

import 'package:aria/api/client.dart';
import 'package:aria/api/status.dart';
import 'package:aria/saved_group.dart';
import 'package:aria/speaker.dart';
import 'package:aria/speakers.dart';
import 'package:aria/ui/together.dart';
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

  Future<void> start(List<String> which, [List<String> options = const []]) async {
    HttpOverrides.global = null;
    SharedPreferences.setMockInitialValues({});
    speakers = Speakers(await SharedPreferences.getInstance());
    fake = await FakeSpeakers.start(which, options);
    s = [for (final p in fake.ports) await speakers.add('127.0.0.1:$p')];
  }

  Future<void> ask() => Future.wait([for (final x in s) x.refresh()]);
  Future<List<String>> members(Speaker x) async => [for (final m in (await x.client.group()).members) m.address];

  test('says who gets compressed sound', () async {
    await start(['Living Room=dlna', 'Kitchen=idle', 'Bath=idle'], ['--weak', 'Kitchen']);
    addTearDown(() {
      fake.stop();
      speakers.dispose();
    });
    final [living, kitchen, bath] = s;
    expect(speakers.weak(living), isEmpty);
    await speakers.regroup(living, {kitchen.address, bath.address});
    await ask();
    expect(speakers.weak(living), ['Kitchen']);
    expect(soundOf(living.status, speakers.weak(living)), endsWith('  ·  compressed for Kitchen'));
    expect(soundOf(living.status, ['Kitchen', 'this phone']), endsWith('compressed for 2 speakers'));
  });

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
      expect(describe(speakers.leaderOf(kitchen)!), (
        source: 'DLNA',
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

    test('several groups, and whoever leads one leaves it', () async {
      final [living, kitchen, bath, garden] = s;
      Future<List<List<String>>> now() async {
        await ask();
        final groups = {for (final x in s) speakers.together(x).map((y) => y.name).join(' ')};
        return [for (final g in groups) g.split(' ')]..sort((a, b) => a.join().compareTo(b.join()));
      }

      await speakers.join(living, kitchen.address);
      await speakers.join(garden, bath.address);
      expect(await now(), [
        ['Bath', 'Garden'],
        ['Kitchen', 'Living', 'Room'],
      ]);
      // Only the bath had music: it goes on.
      expect((speakers.leaderOf(garden), speakers.leaderOf(kitchen)), (bath, living));
      // To the group of either, whichever of its speakers is meant.
      await speakers.regroup(living, {});
      await speakers.join(garden, kitchen.address);
      expect(await members(bath), [garden.address, kitchen.address]);
      expect(speakers.together(kitchen), [bath, garden, kitchen]);
      expect(speakers.together(living), [living]);
      // Another group takes the one that leads: the others stay together.
      await speakers.join(living, bath.address);
      expect(await now(), [
        ['Bath', 'Living', 'Room'],
        ['Garden', 'Kitchen'],
      ]);
      // And one that has nothing to play can be taken out although it leads.
      await speakers.regroup(living, {});
      await speakers.regroup(garden, {bath.address, kitchen.address});
      await speakers.leave(kitchen, garden.address);
      expect(await now(), [
        ['Bath', 'Kitchen'],
        ['Garden'],
        ['Living', 'Room'],
      ]);
      await speakers.leave(kitchen, bath.address);
      expect(speakers.together(kitchen), [kitchen]);
      // A saved group takes the leader of a larger one.
      await speakers.regroup(garden, {bath.address, kitchen.address});
      await ask();
      final out = SavedGroup('Out', [garden.id, living.id]);
      await speakers.startGroup(out);
      expect(await now(), [
        ['Bath', 'Kitchen'],
        ['Garden', 'Living', 'Room'],
      ]);
      expect(speakers.leaderIn(out), isNotNull);
    });

    test('while one speaker takes over from another', () async {
      final [living, kitchen, bath, _] = s;
      await speakers.regroup(living, {kitchen.address, bath.address});
      // Only the new leader has been asked since: they seem to follow each other.
      await living.client.setGroup(const []);
      await kitchen.client.setGroup([living.address, bath.address]);
      await living.refresh();
      expect(living.status!.syncLeader, isNotEmpty);
      expect(kitchen.status!.syncLeader, isNotEmpty);
      expect({
        for (final x in [living, kitchen, bath]) speakers.leaderOf(x) ?? x,
      }, hasLength(1));
      expect(speakers.together(living), [bath, kitchen, living]);
      // Only the new one has been: each says that it leads the other.
      await speakers.regroup(living, {kitchen.address, bath.address});
      await living.client.setGroup(const []);
      await kitchen.client.setGroup([living.address, bath.address]);
      await kitchen.refresh();
      expect(speakers.together(living), [bath, kitchen, living]);
      await ask();
      expect(speakers.leaderOf(living), kitchen);
      expect(speakers.together(living), [bath, kitchen, living]);
    });

    test('low delay for line-in', () async {
      final [living, kitchen, _, _] = s;
      final before = await speakers.regroup(living, {kitchen.address});
      expect((before.low, before.direct), (false, false));
      final g = await living.client.setLowDelay(true);
      expect((g.low, g.direct, g.members.length), (true, true, 1));
      // Another choice of speakers does not change it.
      expect((await speakers.regroup(living, {})).low, isTrue);
      await speakers.regroup(living, {kitchen.address});
      expect((await kitchen.client.group()).low, isTrue); // it is the group's
      expect((await living.client.setLowDelay(false)).low, isFalse);
      expect((await kitchen.client.group()).low, isFalse);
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

  testWidgets('speakers are picked up and put together', (t) async {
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

    bool shown(String what) => find.text(what).evaluate().isNotEmpty;
    Future<void> settle() async {
      for (var i = 0; i < 8; i++) {
        await t.pump(const Duration(milliseconds: 100));
      }
    }

    Future<TestGesture> hold(Finder what) async {
      final g = await t.startGesture(t.getCenter(what));
      await t.pump(const Duration(milliseconds: 600));
      return g;
    }

    Future<void> to(TestGesture g, Offset where) async {
      for (var i = 0; i < 4; i++) {
        await g.moveTo(where + Offset(0, 3.0 - i));
        await t.pump(const Duration(milliseconds: 50));
      }
      await settle();
    }

    const hint = 'Hold a speaker and put it on another, and they play together',
        alone = 'Put it here to play on its own';
    final [living, kitchen, bath] = s;
    await t.pumpWidget(await ariaApp(speakers));
    await until(() => shown('Living Room') && find.text('Play on other speakers too').evaluate().length == 3);
    expect(shown(hint), isTrue);

    // The kitchen on the living room.
    var g = await hold(find.text('Kitchen'));
    await to(g, t.getCenter(find.text('Living Room')));
    expect(find.textContaining('with Living Room'), findsOneWidget);
    expect(shown(alone), isFalse);
    await g.up();
    await until(() => shown('Kitchen + Living Room') && shown('Kitchen and Living Room play together'));
    expect(speakers.leaderOf(kitchen), living);
    expect(shown(hint), isFalse);

    // Undone.
    await settle();
    await t.tap(find.text('Undo'));
    await until(() => shown('Kitchen') && !shown('Kitchen + Living Room'));
    await until(() => speakers.leaderOf(kitchen) == null && living.status!.group == 0);

    // The one with the music on a silent one: it goes on, on both.
    await settle();
    g = await hold(find.text('Living Room'));
    await to(g, t.getCenter(find.text('Bath')));
    await g.up();
    await until(() => shown('Bath + Living Room') && speakers.leaderOf(bath) == living);
    await until(() => shown('Undo'));
    await settle();

    // It cannot leave, since the music comes in there. The bath can.
    g = await hold(find.text('Living Room'));
    await settle();
    expect(shown('The music comes in at Living Room, so it stays'), isTrue);
    await g.up();
    await settle();
    g = await hold(find.text('Bath'));
    await settle();
    await to(g, t.getCenter(find.text(alone)));
    expect(find.textContaining('on its own', findRichText: true), findsNWidgets(2));
    await g.up();
    await until(() => shown('Bath is on its own') && speakers.leaderOf(bath) == null);
    await until(() => shown('Bath') && !shown('Bath + Living Room'));

    // Let go anywhere else, nothing happens.
    await settle();
    g = await hold(find.text('Kitchen'));
    await to(g, const Offset(200, 12));
    await g.up();
    await settle();
    expect(find.text('Play a sound'), findsNothing);
    expect([for (final x in s) x.status!.group], [0, 0, 0]);
    await t.pumpWidget(const SizedBox());
    speakers.hide();
    for (var i = 0; i < 10; i++) {
      await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 30)));
      await t.pump(const Duration(milliseconds: 100));
    }
    await t.pump(const Duration(seconds: 12));
  });

  testWidgets('one card for all that play together, and its page', (t) async {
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

    Finder tick(String name) => find.widgetWithText(CheckboxListTile, name);
    Future<void> settle() async {
      for (var i = 0; i < 8; i++) {
        await t.pump(const Duration(milliseconds: 100));
      }
    }

    final [living, kitchen, bath] = s;
    await t.pumpWidget(await ariaApp(speakers));
    await until(() => shown('Living Room') && find.text('Play on other speakers too').evaluate().length == 3);
    expect(find.byType(Slider), findsNWidgets(3));
    await t.tap(find.text('Play on other speakers too').last); // of the living room
    await until(() => shown(tick('Kitchen')));
    await settle();
    expect(tick('Living Room'), findsNothing);
    await t.tap(tick('Kitchen'));
    await until(() => shown('Kitchen + Living Room') && speakers.leaderOf(kitchen) == living);
    await until(() => find.byType(CircularProgressIndicator).evaluate().isEmpty);
    // One card for both: a slider for all, and one for each. It is still unfolded, and nothing names a leader.
    await settle();
    expect(find.byType(GroupVolume), findsOneWidget);
    expect(find.byType(Slider), findsNWidgets(4));
    expect(shown('Add or remove speakers'), isTrue);
    expect(find.textContaining(RegExp('lead', caseSensitive: false)), findsNothing);
    // What has the music cannot go.
    expect(t.widget<CheckboxListTile>(tick('Living Room')).onChanged, isNull);

    // What is for the whole group is on the card as well.
    Finder chip(String text) => find.widgetWithText(FilterChip, text);
    bool solid(String text) => t.widget<FilterChip>(chip(text)).selected;
    await t.tap(chip('Low delay'));
    await until(() => shown(chip('Low delay · ready')));
    expect(solid('Low delay · ready'), isFalse); // DLNA does not go that way
    await t.tap(chip('Sleep timer'));
    await settle();
    await t.tap(find.text('30 minutes'));
    await until(() => shown(find.textContaining('Sleep timer · ')));
    await settle();
    await t.tap(chip('Stereo pair'));
    await settle();
    await t.tap(find.text('Living Room left, Kitchen right'));
    await until(() => living.status!.channel == 'left' && kitchen.status!.channel == 'right' && solid('Stereo pair'));
    await settle();

    // The slider for all keeps the difference between them.
    living.setVolume(60);
    kitchen.setVolume(40);
    await until(() => living.volume == 60 && kitchen.volume == 40);
    final slider = t.widget<Slider>(find.descendant(of: find.byType(GroupVolume), matching: find.byType(Slider)));
    slider.onChangeStart!(60);
    slider.onChanged!(80);
    await until(() => shown('80'));
    expect((living.volume, kitchen.volume), (80, 60));

    // Another one leads: the same card, still unfolded.
    final card = t.state(find.ancestor(of: tick('Kitchen'), matching: find.byType(Together)));
    // With connections of their own: the app's may be waiting for the next frame.
    Future<void> lead(int from, int to) => t.runAsync(() async {
      final a = fake.client(from), b = fake.client(to);
      await a.setGroup(const []);
      await b.setGroup([s[from].address]);
      a.close();
      b.close();
    });
    await lead(0, 1);
    await until(() => speakers.leaderOf(living) == kitchen);
    await settle();
    expect(shown('Kitchen + Living Room'), isTrue);
    expect(t.state(find.ancestor(of: tick('Kitchen'), matching: find.byType(Together))), same(card));
    await lead(1, 0);
    await until(() => speakers.leaderOf(kitchen) == living);

    // Its page is about all of them.
    await t.ensureVisible(find.text('Kitchen + Living Room'));
    await settle();
    await t.tap(find.text('Kitchen + Living Room'));
    await until(() => shown('The Paper Boats — Harbour Songs') && shown(find.byTooltip('Next')));
    await settle();
    await t.tap(find.byTooltip('Next'));
    await until(() => shown('Überall Regen'));
    await t.tap(find.byTooltip('Settings'));
    await settle();
    expect(find.widgetWithText(Choice, 'Kitchen'), findsOneWidget);
    await t.tap(find.widgetWithText(Choice, 'Living Room'));
    await until(() => shown('Start-up chime'));
    await settle();
    await t.pageBack();
    await settle();
    await t.ensureVisible(find.byTooltip('More for Kitchen'));
    await t.tap(find.byTooltip('More for Kitchen'));
    await settle();
    expect(find.widgetWithText(Choice, 'Rename'), findsOneWidget);
    await t.tapAt(const Offset(200, 60)); // beside it
    await settle();
    await t.tap(find.byTooltip('Mute Kitchen'));
    await until(() => kitchen.status!.muted && !living.muted && shown(find.byTooltip('Unmute Kitchen')));
    await settle();
    await t.pageBack();
    await until(() => shown('Speakers') && !shown('Sleep timer'));
    await settle();

    // Taken out again.
    await t.ensureVisible(tick('Kitchen'));
    await settle();
    await t.tap(tick('Kitchen'));
    await until(() => !shown('Kitchen + Living Room') && speakers.together(living).length == 1);
    expect(speakers.together(bath), [bath]);

    // All at once.
    await t.runAsync(() async {
      final a = fake.client(0);
      await a.setGroup([kitchen.address, bath.address]);
      a.close();
    });
    await until(() => shown('Bath + 2'));
    expect(chip('Stereo pair'), findsNothing); // of three
    await settle();
    await t.ensureVisible(chip('Separate'));
    await settle();
    await t.tap(chip('Separate'));
    await until(() => !shown('Bath + 2') && speakers.together(bath).length == 1);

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
    await until(() => on('Downstairs') && shown('Kitchen + Living Room'));
    expect(on('Everywhere'), isFalse);
    await until(() => find.byType(CircularProgressIndicator).evaluate().isEmpty);
    await t.tap(find.text('Downstairs'));
    await until(() => !on('Downstairs') && !shown('Kitchen + Living Room'));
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
        if (find.byType(GroupVolume).evaluate().isNotEmpty) flashed.add('volume');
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
    final phone = find.widgetWithText(CheckboxListTile, 'This phone');
    final kitchen = find.widgetWithText(CheckboxListTile, 'Kitchen');
    bool ticked() => t.widget<CheckboxListTile>(phone).value!;
    Future<void> settle() async {
      for (var i = 0; i < 8; i++) {
        await t.pump(const Duration(milliseconds: 100));
      }
    }

    // Nothing is being changed.
    bool ready() => t.widget<CheckboxListTile>(phone).onChanged != null;

    await t.pumpWidget(await ariaApp(speakers));
    await until(() => shown('Living Room') && shown('Play on other speakers too'));
    await t.tap(find.text('Play on other speakers too').last);
    await until(() => shown("At the phone's own volume") && ready());
    await settle();
    await t.tap(kitchen);
    await until(() => shown('Kitchen + Living Room') && ready());
    await settle();
    await t.tap(phone);
    await until(() => ticked() && speakers.phoneSpeaker.running && ready());
    expect(await led(), unorderedEquals([s[1].address, at]));
    expect(find.textContaining('Speaker at'), findsNothing); // it is not a stranger

    // Another speaker leads: the phone is still in the group, and can leave it.
    Future<void> lead(int from, int to) => t.runAsync(() async {
      final a = fake.client(from), b = fake.client(to);
      await a.setGroup(const []);
      await b.setGroup([s[from].address, at]);
      a.close();
      b.close();
    });
    await lead(0, 1);
    await until(() => speakers.phoneSpeaker.leader == s[1].address && ticked() && ready());
    await lead(1, 0);
    await until(() => speakers.phoneSpeaker.leader == s[0].address && ticked() && ready());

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
    await t.tap(kitchen);
    await until(() => !shown('Kitchen + Living Room') && ready());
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
