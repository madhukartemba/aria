import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'api/client.dart';
import 'api/status.dart';
import 'discovery.dart';
import 'phone_sound.dart';
import 'phone_speaker.dart';
import 'saved_group.dart';
import 'speaker.dart';

typedef ClientFactory = AriaClient Function(String host, int port);

/// All known speakers: found on the network or added by address, remembered between starts,
/// and asked for their status while someone is looking.
///
/// A speaker is recognized by its ID. Older firmware has none: then by its address, or by its
/// name when nothing answers at the old address any more.
class Speakers extends ChangeNotifier {
  Speakers(this._prefs, {this._discovery, ClientFactory? connect})
    : _connect = connect ?? ((host, port) => AriaClient(host, port: port)) {
    phoneSound.addListener(() {
      for (final s in _all) {
        s.playsPhone = phoneSound.playsOn(s);
      }
      notifyListeners();
    });
    phoneSpeaker
      ..onProblem = ((why) => _phonesLeader?.problem.value = why)
      ..addListener(() {
        notifyListeners();
        unawaited(phoneLeaves());
      });
    for (final text in _prefs.getStringList(_key) ?? const <String>[]) {
      final j = jsonDecode(text) as Map<String, dynamic>;
      _insert(
        j['name'] as String,
        j['host'] as String,
        j['port'] as int,
        j['service'] as String,
        j['id'] as String? ?? '',
      );
    }
  }

  static const _key = 'speakers', _groupsKey = 'groups';
  late final List<SavedGroup> _groups = [
    for (final text in _prefs.getStringList(_groupsKey) ?? const <String>[]) SavedGroup.fromJson(text),
  ];
  final SharedPreferences _prefs;
  final ClientFactory _connect;
  final Discovery? _discovery;
  final _all = <Speaker>[];
  String _saved = '';

  /// The one on screen is asked every second, the others every third.
  Speaker? focus;
  Timer? _timer;
  int _ticks = 0;
  bool _visible = false;

  late final phoneSound = PhoneSound(_prefs);
  late final phoneSpeaker = PhoneSpeaker(_prefs);
  Future<void>? _leaving;

  List<Speaker> get all => List.unmodifiable(_all);

  /// The app is on screen: look for speakers and ask them all.
  void show() {
    _visible = true;
    _run();
    _tick();
    unawaited(_discovery?.start(found));
    unawaited(phoneSound.look());
    unawaited(phoneSpeaker.look());
  }

  void hide() {
    _visible = false;
    unawaited(_discovery?.stop());
  }

  Future<void> searchAgain() async {
    await _discovery?.stop();
    if (_visible) await _discovery?.start(found);
    await Future.wait([
      for (final s in [..._all]) s.refresh(),
    ]);
  }

  void _run() => _timer ??= Timer.periodic(const Duration(seconds: 1), (_) => _tick());

  void _tick() {
    final t = _ticks++;
    if (!_visible) {
      _timer?.cancel();
      _timer = null;
      return;
    }
    for (final s in [..._all]) {
      if (s == focus || t % 3 == 0) unawaited(s.refresh());
    }
  }

  /// A speaker announced itself.
  Future<void> found(String name, String host, int port) async {
    final there = _at(host, port);
    if (there != null) {
      there.service = name;
      return there.refresh();
    }
    if (_all.any((s) => s.id.isNotEmpty)) {
      final id = await _idAt(host, port);
      if (_at(host, port) != null) return;
      final moved = _withId(id);
      if (moved != null) {
        moved
          ..service = name
          ..moveTo(_connect(host, port));
        return moved.refresh();
      }
    }
    for (final s in _all.where((s) => s.service == name || s.name == name).toList()) {
      final stillThere = await s.answers();
      if (_at(host, port) != null) return;
      if (!stillThere && _all.contains(s)) {
        s
          ..service = name
          ..moveTo(_connect(host, port));
        return s.refresh();
      }
    }
    if (_at(host, port) == null) await _insert(name, host, port, name).refresh();
  }

  /// Adds the speaker at "192.0.2.5", "aria.local" or "192.0.2.5:8081" if one answers there.
  Future<Speaker> add(String address) async {
    final uri = Uri.tryParse(address.contains('://') ? address.trim() : 'http://${address.trim()}');
    if (uri == null || uri.host.isEmpty) throw const AriaException('This is not an address');
    final host = await _resolve(uri.host);
    final known = _at(host, uri.port);
    if (known != null) {
      await known.refresh();
      return known;
    }
    final client = _connect(host, uri.port);
    try {
      final s = await client.status();
      if (s.name.isEmpty || s.state.isEmpty) throw const AriaException('This does not answer like an Aria');
      final moved = _withId(s.id);
      if (moved != null && moved.address != '$host:${uri.port}') moved.moveTo(_connect(host, uri.port));
      final speaker = moved ?? _at(host, uri.port) ?? _insert(s.name, host, uri.port);
      await speaker.refresh();
      return speaker;
    } finally {
      client.close();
    }
  }

  /// A name becomes the address it stands for: that is how the speaker is found, too.
  static Future<String> _resolve(String host) async {
    if (InternetAddress.tryParse(host) != null) return host;
    try {
      return (await InternetAddress.lookup(host, type: InternetAddressType.IPv4)).first.address;
    } on SocketException {
      return host;
    }
  }

  void forget(Speaker s) {
    _all.remove(s);
    if (focus == s) focus = null;
    _changed();
    s.dispose();
  }

  Speaker? _at(String host, int port) => _all.where((s) => s.host == host && s.port == port).firstOrNull;

  Speaker? _withId(String id) => id.isEmpty ? null : _all.where((s) => s.id == id).firstOrNull;

  Future<String> _idAt(String host, int port) async {
    final client = _connect(host, port);
    try {
      return (await client.status()).id;
    } on AriaException {
      return '';
    } finally {
      client.close();
    }
  }

  /// The speaker that [s] plays along with, also while nothing plays; null when it is on its own
  /// or follows something that is not in the list.
  Speaker? leaderOf(Speaker s) {
    final at = s.status?.syncLeader ?? '';
    return at.isEmpty || !s.reachable ? null : _all.where((x) => x != s && x.address == at).firstOrNull;
  }

  /// Whether others play what [s] plays, or will when it does.
  bool leads(Speaker s) => s.reachable && (s.status?.group ?? 0) > 0 && leaderOf(s) == null;

  List<Speaker> followersOf(Speaker s) => [
    if (s.status?.group != 0)
      for (final x in _all)
        if (leaderOf(x) == s) x,
  ];

  /// Who plays along with [s], as far as it is known.
  List<String> companionsOf(Speaker s) => [
    for (final f in followersOf(s)) f.name,
    if (phoneSpeaker.playsWith(s)) 'this phone',
  ];

  Speaker? get _phonesLeader => _all.where((s) => s.address == phoneSpeaker.leader).firstOrNull;

  /// Takes this phone out of its group once it has stopped playing, maybe while the app was closed.
  Future<void> phoneLeaves() => _leaving ??= _phoneLeaves().whenComplete(() => _leaving = null);

  Future<void> _phoneLeaves() async {
    if (phoneSpeaker.running || phoneSpeaker.starting || phoneSpeaker.leader.isEmpty) return;
    try {
      final leader = _phonesLeader;
      if (leader != null) {
        final members = (await leader.client.group()).members;
        if (members.any(phoneSpeaker.isMember)) {
          await leader.client.setGroup([
            for (final m in members)
              if (!phoneSpeaker.isMember(m)) member(m)?.address ?? m.address,
          ]);
          unawaited(leader.refreshAfterChange());
        }
      }
      if (!phoneSpeaker.running && !phoneSpeaker.starting) await phoneSpeaker.left();
    } on AriaException {
      // The next time the app is opened.
    }
  }

  /// The speaker a member of a group is, if it is in the list.
  Speaker? member(GroupMember m) => _withId(m.id) ?? _all.where((s) => s.address == m.address).firstOrNull;

  /// Makes the speakers at [addresses] play along with [leader], and only them. A speaker can be
  /// in one group only, so all of them leave the ones they are in.
  Future<Group> regroup(Speaker leader, Set<String> addresses) async {
    await Future.wait([
      for (final s in _all)
        if (s != leader && s.reachable && s.status?.group != null) _release(s, {leader.address, ...addresses}),
    ]);
    final group = await leader.client.setGroup(addresses);
    await Future.wait([
      for (final s in _all)
        if (s.reachable) s.refreshAfterChange(),
    ]);
    return group;
  }

  // ---- saved groups ----

  /// The saved groups, after one with every speaker, which is there by itself.
  List<SavedGroup> get groups {
    final ids = [
      for (final s in _all)
        if (s.id.isNotEmpty) s.id,
    ];
    return [if (ids.length >= 2 && ids.length <= SavedGroup.most) SavedGroup(SavedGroup.everywhere, ids), ..._groups];
  }

  List<Speaker> speakersOf(SavedGroup g) => [for (final id in g.speakers) ?_withId(id)];

  /// Puts [g] in the place of [old], or adds it.
  void saveGroup(SavedGroup g, [SavedGroup? old]) {
    final at = old == null ? -1 : _groups.indexOf(old);
    at < 0 ? _groups.add(g) : _groups[at] = g;
    _groupsChanged();
  }

  void deleteGroup(SavedGroup g) {
    _groups.remove(g);
    _groupsChanged();
  }

  void _groupsChanged() {
    unawaited(_prefs.setStringList(_groupsKey, [for (final g in _groups) g.toJson()]));
    notifyListeners();
  }

  /// The one that leads [g], if exactly its speakers play together now, as far as they can be reached.
  Speaker? leaderIn(SavedGroup g) {
    final here = speakersOf(g).where((s) => s.reachable).toSet();
    final leader = here.where(leads).firstOrNull;
    if (leader == null || here.length < 2) return null;
    final together = {leader, ...followersOf(leader)};
    return together.length == here.length && together.containsAll(here) ? leader : null;
  }

  /// Makes the speakers of [g] play together. What one of them plays already goes on, on all of them. Returns
  /// those that cannot be reached.
  Future<List<String>> startGroup(SavedGroup g) async {
    final all = speakersOf(g), here = all.where((s) => s.reachable).toList();
    if (here.length < 2) {
      throw AriaException(
        here.isEmpty ? 'None of these speakers can be reached' : 'Only ${here.single.name} can be reached',
      );
    }
    bool own(Speaker s) => s.status!.source.isNotEmpty && s.status!.source != 'sync';
    final leader =
        here.where((s) => own(s) && s.playing).firstOrNull ??
        here.where(own).firstOrNull ??
        here.where(leads).firstOrNull ??
        here.first;
    await regroup(leader, {
      for (final s in here)
        if (s != leader) s.address,
      if (phoneSpeaker.playsWith(leader)) phoneSpeaker.address,
    });
    return [
      for (final s in all)
        if (!s.reachable) s.name,
    ];
  }

  /// Makes [leader] give up the speakers at [addresses], or its whole group if it is one of them.
  Future<void> _release(Speaker leader, Set<String> addresses) async {
    final List<GroupMember> members;
    try {
      members = (await leader.client.group()).members; // it may have changed since the last status
    } on AriaException catch (e) {
      if (e.unreachable) return;
      rethrow;
    }
    if (members.isEmpty) return;
    final has = [for (final m in members) member(m)?.address ?? m.address];
    final keeps = addresses.contains(leader.address)
        ? const <String>[]
        : [
            for (final a in has)
              if (a.isNotEmpty && !addresses.contains(a)) a,
          ];
    if (addresses.contains(leader.address) || has.any(addresses.contains)) await leader.client.setGroup(keeps);
  }

  Speaker _insert(String name, String host, int port, [String service = '', String id = '']) {
    final s = Speaker(name, _connect(host, port), id: id)..service = service;
    s.addListener(_changed);
    _all.add(s);
    _changed();
    return s;
  }

  void _changed() {
    _all.sort((a, b) => a.name.toLowerCase().compareTo(b.name.toLowerCase()));
    final list = [
      for (final s in _all)
        jsonEncode({'name': s.name, 'host': s.host, 'port': s.port, 'service': s.service, 'id': s.id}),
    ];
    final text = list.join('\n');
    if (text != _saved) {
      _saved = text;
      unawaited(_prefs.setStringList(_key, list));
    }
    notifyListeners();
  }

  @override
  void dispose() {
    _timer?.cancel();
    for (final s in _all) {
      s.dispose();
    }
    super.dispose();
  }
}
