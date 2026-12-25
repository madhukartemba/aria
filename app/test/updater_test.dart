import 'dart:convert';
import 'dart:io';

import 'package:aria/speakers.dart';
import 'package:aria/updater.dart';
import 'package:crypto/crypto.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:http/http.dart' as http;
import 'package:http/testing.dart';
import 'package:material_ui/material_ui.dart' show SizedBox;
import 'package:shared_preferences/shared_preferences.dart';

import 'fake.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  const channel = MethodChannel('aria/updater');
  final apk = List.generate(200000, (i) => i * 7 & 255);
  late Directory folder;
  late List<String> installed, asked;
  late Map<String, http.Response Function()> web;

  String manifest(String version, {String? sha, int? size}) => jsonEncode({
    'app': 'aria',
    'version': version,
    'sha256': sha ?? '${sha256.convert(apk)}',
    'size': size ?? apk.length,
    'changes': ['Überall leiser', 'Finds updates'],
  });

  http.Response json(String text) => http.Response.bytes(utf8.encode(text), 200);

  Future<Updater> updater() async => Updater(
    await SharedPreferences.getInstance(),
    connect: () => MockClient((r) async {
      asked.add('${r.url}');
      return web['${r.url}']?.call() ?? http.Response('', 404);
    }),
  );

  setUp(() async {
    SharedPreferences.setMockInitialValues({});
    folder = Directory('${(await Directory.systemTemp.createTemp('aria')).path}/updates');
    installed = [];
    asked = [];
    web = {
      Updater.manifests[0]: () => json(manifest('0.10.0')),
      Updater.apk('0.10.0'): () => http.Response.bytes(apk, 200),
    };
    TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger.setMockMethodCallHandler(channel, (call) async {
      if (call.method == 'about') return {'version': '0.9.1', 'folder': folder.path};
      installed.add(call.arguments as String);
      return null;
    });
  });

  tearDown(() async {
    TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger.setMockMethodCallHandler(channel, null);
    await folder.parent.delete(recursive: true);
  });

  test('which version is newer', () {
    expect(isNewer('0.10.0', '0.9.9'), isTrue);
    expect(isNewer('1.0.0', '0.99.99'), isTrue);
    expect(isNewer('0.9.1', '0.9.1'), isFalse);
    expect(isNewer('0.9.0', '0.9.1'), isFalse);
    for (final odd in ['', '1.0', '1.0.0-beta', '../1.0.0', 'v2.0.0']) {
      expect(isNewer(odd, '0.0.1'), isFalse, reason: odd);
    }
  });

  test('only a manifest of this app counts', () {
    expect(AppRelease.read(manifest('1.2.3'))!.changes.first, 'Überall leiser');
    for (final odd in [
      '',
      '<html>',
      '[]',
      '{}',
      manifest('1.2.3').replaceFirst('aria', 'other'),
      manifest('1.2.3', sha: 'abc'),
      manifest('1.2.3', size: 0),
      manifest('../../x'),
    ]) {
      expect(AppRelease.read(odd), isNull, reason: odd);
    }
  });

  test('finds, downloads and installs an update', () async {
    final u = await updater();
    await u.look();
    expect((u.version, u.update?.version, u.offered), ('0.9.1', '0.10.0', true));
    await u.look(); // not again at once
    expect(asked, [Updater.manifests[0]]);

    final seen = <double>[];
    u.addListener(() => u.progress == null ? null : seen.add(u.progress!));
    expect(await u.install(), isNull);
    expect(await File(installed.single).readAsBytes(), apk);
    expect((seen.first, seen.last, u.progress), (0, 1, null));

    expect(await u.install(), isNull); // the user had said no to Android: no second download
    expect(installed.length, 2);
    expect(asked.where((a) => a.endsWith('.apk')).length, 1);
  });

  test('a damaged or endless download is not installed', () async {
    final u = await updater();
    await u.look();
    web[Updater.apk('0.10.0')] = () => http.Response.bytes([...apk]..[5] ^= 1, 200);
    expect(await u.install(), contains('damaged'));
    web[Updater.apk('0.10.0')] = () => http.Response.bytes([...apk, 1], 200);
    expect(await u.install(), contains('failed'));
    web.remove(Updater.apk('0.10.0'));
    expect(await u.install(), contains('failed'));
    expect(installed, isEmpty);
    expect(u.progress, isNull);
  });

  test('without the website, and without anything', () async {
    web[Updater.manifests[1]] = web.remove(Updater.manifests[0])!;
    final u = await updater();
    await u.look();
    expect(u.update?.version, '0.10.0');
    web.clear();
    expect(await u.check(), isFalse);
    expect(u.update?.version, '0.10.0');
  });

  test('later: until the next version', () async {
    var u = await updater();
    await u.look();
    u.later();
    expect((u.offered, u.update?.version), (false, '0.10.0'));
    u = await updater(); // the app is started again
    await u.look();
    expect((u.offered, u.update?.version), (false, '0.10.0'));
    web[Updater.manifests[0]] = () => json(manifest('0.10.1'));
    await u.check();
    expect(u.offered, isTrue);
  });

  test('once installed, the download is deleted', () async {
    final prefs = await SharedPreferences.getInstance();
    await prefs.setString('update_found', manifest('0.9.1'));
    await folder.create(recursive: true);
    await File('${folder.path}/Aria-0.9.1.apk').writeAsBytes(apk);
    web[Updater.manifests[0]] = () => json(manifest('0.9.1'));
    final u = await updater();
    await u.look();
    expect((u.update, u.offered), (null, false));
    expect(folder.existsSync(), isFalse);
  });

  testWidgets('asks when the app is opened, and every 15 minutes while it is', (t) async {
    web[Updater.manifests[0]] = () => json(manifest('0.9.1'));
    final u = await updater();
    u.show();
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 200))); // looks at real files
    await t.pump();
    expect(asked.length, 1);
    await t.pump(Updater.every);
    await t.pump(Updater.every);
    expect(asked.length, 3);
    u.hide();
    await t.pump(const Duration(hours: 1));
    expect(asked.length, 3);
  });

  testWidgets('the card, the sheet and the menu', (t) async {
    final u = await updater();
    await t.runAsync(u.look);
    final speakers = Speakers(await SharedPreferences.getInstance());
    await t.pumpWidget(await ariaApp(speakers, u));
    await t.pump(const Duration(seconds: 2));
    expect(find.text('Version 0.10.0 is here'), findsOneWidget);
    await t.tap(find.byTooltip('Later'));
    await t.pump();
    expect(find.text('Version 0.10.0 is here'), findsNothing);

    await t.tap(find.byTooltip('About this app'));
    await t.pump();
    await t.pump(const Duration(seconds: 1));
    expect(find.text('Aria 0.9.1'), findsOneWidget);
    await t.tap(find.text('Check for updates'));
    for (var i = 0; i < 10; i++) {
      await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 20)));
      await t.pump(const Duration(milliseconds: 200));
    }
    expect(find.text('Finds updates'), findsOneWidget);
    await t.tap(find.text('Update'));
    for (var i = 0; i < 50 && installed.isEmpty; i++) {
      await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 20)));
      await t.pump(const Duration(milliseconds: 100));
    }
    expect(installed.length, 1);
    await t.pumpWidget(const SizedBox());
    speakers.hide();
    await t.pump(const Duration(seconds: 12));
  });
}
