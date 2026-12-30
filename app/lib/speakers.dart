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

  static const _key = 'speakers', _listKey = 'saved_groups', _groupsKey = 'groups';

  /// The saved groups as the speakers had them last, ...
  late SavedList _list = SavedList.parse(_prefs.getString(_listKey) ?? SavedList.empty.text);

  /// ... and what has been changed since, which the speakers do not know yet. The preferences keep all groups as they
  /// are then.
  late final List<void Function(List<SavedGroup>)> _changes = [
    if (_prefs.getStringList(_groupsKey) case final kept?)
      _putBack(_list.text, [for (final text in kept) SavedGroup.fromJson(text)]),
  ];

  /// The groups as they were when the app was closed. If somebody else has changed them since, only new ones count.
  static void Function(List<SavedGroup>) _putBack(String then, List<SavedGroup> kept) => (list) {
    if (SavedList(0, list).text.split('\n').skip(1).join('\n') == then.split('\n').skip(1).join('\n')) list.clear();
    list.addAll([
      for (final g in kept)
        if (!list.any((x) => x.name == g.name)) g,
    ]);
  };
  bool _syncing = false, _disposed = false;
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
    if (t % 10 == 2) unawaited(syncGroups());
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

  // ---- who plays with whom ----
  // There can be several groups at once. In each of them one speaker leads: it gets the music and sends it to the
  // others. That changes by itself, to the one that is played to, so nothing on the screen names it.

  /// The speaker that [s] plays along with, also while nothing plays; null when it is on its own, leads
  /// or follows something that is not in the list.
  Speaker? leaderOf(Speaker s) {
    final way = [s];
    for (;;) {
      final next = _follows(way.last);
      if (next == null) return way.last == s ? null : way.last;
      // Two that follow each other: one has just taken over from the other, and one of the answers is old.
      if (way.contains(next)) {
        final first = _all.firstWhere(way.sublist(way.indexOf(next)).contains);
        return first == s ? null : first;
      }
      way.add(next);
    }
  }

  /// In its own words, or if it cannot be reached in those of its leader.
  Speaker? _follows(Speaker s) {
    bool has(Speaker x, Speaker y) => x.reachable && (x.group?.members.any((m) => member(m) == y) ?? false);
    if (s.online == false) return _all.where((x) => x != s && has(x, s)).firstOrNull;
    if (!s.reachable) return null;
    final at = s.status?.syncLeader ?? '';
    // Both say that they lead the other: one of them has just taken over.
    if (at.isEmpty) return _all.where((x) => x != s && has(x, s) && has(s, x)).firstOrNull;
    final leader = _all.where((x) => x != s && x.address == at).firstOrNull;
    // It has ended its group, which its followers notice later.
    return leader?.status?.group == 0 && leader!.status!.syncLeader.isEmpty ? null : leader;
  }

  List<Speaker> followersOf(Speaker s) => [
    for (final x in _all)
      if (leaderOf(x) == s) x,
  ];

  /// All that play together with [s], itself too, in the order of the list.
  List<Speaker> together(Speaker s) {
    final leader = leaderOf(s) ?? s, all = {leader, ...followersOf(leader)};
    return [
      for (final x in _all)
        if (all.contains(x)) x,
    ];
  }

  Speaker? get _phonesLeader => _all.where((s) => s.address == phoneSpeaker.leader).firstOrNull;

  Iterable<Speaker> get _havePhone => _all.where((s) => s.group?.members.any(phoneSpeaker.isMember) ?? false);

  /// The group that this phone plays in may have another leader now, or still have the phone after it has stopped.
  void _followPhone() {
    final now = _havePhone.firstOrNull, was = _phonesLeader;
    if (now == null || phoneSpeaker.starting || !phoneSpeaker.asked) return;
    if (!phoneSpeaker.running) {
      unawaited(phoneLeaves());
    } else if (now != was && was?.status?.group == 0) {
      unawaited(phoneSpeaker.follow(now));
    }
  }

  /// Takes this phone out of its group once it has stopped playing, maybe while the app was closed.
  Future<void> phoneLeaves() => _leaving ??= _phoneLeaves().whenComplete(() => _leaving = null);

  Future<void> _phoneLeaves() async {
    if (phoneSpeaker.running || phoneSpeaker.starting) return;
    try {
      for (final leader in {?_phonesLeader, ..._havePhone}) {
        final members = (await leader.client.group()).members;
        if (members.any(phoneSpeaker.isMember)) {
          await leader.client.setGroup([
            for (final m in members)
              if (!phoneSpeaker.isMember(m)) member(m)?.address ?? m.address,
          ]);
          unawaited(leader.refreshAfterChange());
        }
      }
      if (phoneSpeaker.leader.isEmpty) return;
      if (!phoneSpeaker.running && !phoneSpeaker.starting) await phoneSpeaker.left();
    } on AriaException {
      // The next time the app is opened.
    }
  }

  /// Who gets the sound of [leader]'s group compressed, since the Wi-Fi there does not carry more right now.
  List<String> weak(Speaker leader) => [
    for (final m in leader.group?.members ?? const <GroupMember>[])
      if (m.coded) phoneSpeaker.isMember(m) ? 'this phone' : member(m)?.name ?? 'a phone',
  ];

  /// The speaker a member of a group is, if it is in the list.
  Speaker? member(GroupMember m) => _withId(m.id) ?? _all.where((s) => s.address == m.address).firstOrNull;

  /// Adds the speaker or phone at [address] to the group of [s], or makes one of the two. If only the new one has
  /// music, that goes on, on all of them.
  Future<void> join(Speaker s, String address) async {
    final leader = leaderOf(s) ?? s, members = await _membersOf(leader);
    final comes = _all.where((x) => x.address == address).firstOrNull;
    if (comes != null && comes.hasSource && !leader.hasSource) {
      await _lead(comes, {leader.address, ...members}..remove(address));
    } else {
      await regroup(leader, {...members, address});
    }
  }

  /// [regroup] with a leader that may have another group now, which goes on without it.
  Future<void> _lead(Speaker leader, Set<String> addresses) async {
    final left = (await _membersOf(leader)).difference(addresses);
    await regroup(leader, addresses);
    if (left.length < 2) return;
    await _stayTogether(left);
    await _askAll();
  }

  /// Takes the speaker or phone at [address] out of the group of [s]. The others stay together, whoever leads.
  Future<void> leave(Speaker s, String address) async {
    final leader = leaderOf(s) ?? s, members = await _membersOf(leader);
    if (address != leader.address) {
      await regroup(leader, members..remove(address));
      return;
    }
    await leader.client.setGroup(const []);
    await _stayTogether(members);
    await _askAll();
  }

  /// Puts [s] into the group of [to], or on its own. Returns what takes that back.
  Future<Future<void> Function()> move(Speaker s, {Speaker? to}) async {
    final before = [
      for (final x in together(s))
        if (x != s) x,
    ];
    Future<void> put(Speaker? to) => to == null ? leave(s, s.address) : join(to, s.address);
    await put(to);
    return () => put(before.where((x) => x.reachable).firstOrNull);
  }

  /// Whether the user has found out that speakers can be picked up.
  bool get knowsPickUp => _prefs.getBool('picked_up') ?? false;
  void pickedUp() {
    if (!knowsPickUp) unawaited(_prefs.setBool('picked_up', true));
  }

  /// Ends the group of [s]: each of them is on its own again.
  Future<void> separate(Speaker s) async {
    final leader = leaderOf(s) ?? s, phone = phoneSpeaker.playsWith(leader);
    await leader.client.setGroup(const []);
    if (phone) {
      await phoneSpeaker.stop();
      await phoneLeaves();
    }
    await _askAll();
  }

  /// Without this phone if it has stopped, although the leader does not know yet.
  Future<Set<String>> _membersOf(Speaker leader) async => {
    for (final m in (await leader.client.group()).members)
      if (!phoneSpeaker.isMember(m))
        member(m)?.address ?? m.address
      else if (phoneSpeaker.playsWith(leader))
        phoneSpeaker.address,
  }..remove('');

  /// Makes the speakers at [addresses] play along with [leader], and only them. A speaker can be
  /// in one group only, so all of them leave the ones they are in. Those that lose their leader by that
  /// go on as a group.
  Future<Group> regroup(Speaker leader, Set<String> addresses) async {
    final left = await Future.wait([
      for (final s in _all)
        if (s != leader && s.reachable && s.status?.group != null) _release(s, {leader.address, ...addresses}),
    ]);
    final group = await leader.client.setGroup(addresses);
    await Future.wait(left.map(_stayTogether));
    await _askAll();
    return group;
  }

  Future<void> _askAll() => Future.wait([
    for (final s in _all)
      if (s.reachable) s.refreshAfterChange(),
  ]);

  /// Makes [leader] give up the speakers at [addresses], or its whole group if it is one of them. Returns
  /// those that it leaves behind then.
  Future<Set<String>> _release(Speaker leader, Set<String> addresses) async {
    final Set<String> has;
    try {
      has = await _membersOf(leader); // it may have changed since the last status
    } on AriaException catch (e) {
      if (e.unreachable) return const {};
      rethrow;
    }
    if (has.isEmpty) return const {};
    final rest = has.difference(addresses);
    if (addresses.contains(leader.address)) {
      await leader.client.setGroup(const []);
      return rest;
    }
    if (rest.length < has.length) await leader.client.setGroup(rest);
    return const {};
  }

  /// Makes a group of the speakers at [addresses], which had one with a leader that is gone from it.
  Future<void> _stayTogether(Set<String> addresses) async {
    final leader = _all.where((s) => s.reachable && addresses.contains(s.address)).firstOrNull;
    if (leader == null || addresses.length < 2) return;
    try {
      await leader.client.setGroup(addresses.difference({leader.address}));
    } on AriaException catch (e) {
      leader.problem.value = e.message; // what was asked for has worked
    }
  }

  // ---- saved groups ----

  /// The saved groups, after one with every speaker, which is there by itself.
  List<SavedGroup> get groups {
    final ids = [
      for (final s in _all)
        if (s.id.isNotEmpty) s.id,
    ];
    return [
      if (ids.length >= 2 && ids.length <= SavedGroup.most) SavedGroup(SavedGroup.everywhere, ids),
      ...savedGroups,
    ];
  }

  List<SavedGroup> get savedGroups => _withChanges(_list);

  List<SavedGroup> _withChanges(SavedList l) {
    final list = [...l.groups];
    for (final change in _changes) {
      change(list);
    }
    return list;
  }

  List<Speaker> speakersOf(SavedGroup g) => [for (final id in g.speakers) ?_withId(id)];

  /// Puts [g] in the place of [old], or adds it.
  void saveGroup(SavedGroup g, [SavedGroup? old]) {
    _changeGroups((list) {
      final at = list.indexWhere((x) => x.name == (old ?? g).name);
      at < 0 ? list.add(g) : list[at] = g;
    });
  }

  void deleteGroup(SavedGroup g) {
    _changeGroups((list) => list.removeWhere((x) => x.name == g.name));
  }

  void _changeGroups(void Function(List<SavedGroup>) change) {
    _changes.add(change);
    unawaited(_prefs.setStringList(_groupsKey, [for (final g in savedGroups) g.toJson()]));
    notifyListeners();
    unawaited(syncGroups());
  }

  /// All speakers have the same list, which the web page for all of them (`all.html`) changes as well. Takes the
  /// newest one, makes the changes of this app in it and gives it to the speakers that have another one.
  Future<void> syncGroups() async {
    if (_syncing) return;
    _syncing = true;
    var again = false;
    try {
      final lists = <Speaker, SavedList>{};
      await Future.wait([
        for (final s in _all)
          if (s.reachable)
            () async {
              try {
                lists[s] = SavedList.parse(await s.client.savedGroups());
              } on AriaException {
                // away
              } on FormatException {
                // something else answers there
              }
            }(),
      ]);
      if (lists.isEmpty || _disposed) return;
      var newest = lists.values.fold(_list, (a, b) => b.counts(a) ? b : a);
      final groups = _withChanges(newest), made = _changes.length, before = SavedList(0, savedGroups).text;
      if (SavedList(newest.rev, groups).text != newest.text) newest = SavedList(newest.rev + 1, groups);
      _list = newest;
      _changes.clear();
      unawaited(_prefs.setString(_listKey, newest.text));
      if (made > 0) unawaited(_prefs.remove(_groupsKey));
      if (SavedList(0, savedGroups).text != before) notifyListeners();
      await Future.wait([
        for (final MapEntry(key: s, value: l) in lists.entries)
          if (newest.counts(l)) s.client.setSavedGroups(newest.text).onError<AriaException>((_, _) {}), // the next time
      ]);
      again = _changes.isNotEmpty;
    } finally {
      _syncing = false;
    }
    if (again) await syncGroups();
  }

  /// The one that leads [g], if exactly its speakers play together now, as far as they can be reached.
  Speaker? leaderIn(SavedGroup g) {
    final here = speakersOf(g).where((s) => s.reachable).toSet();
    if (here.length < 2) return null;
    final now = together(here.first).where((s) => s.reachable).toSet();
    return setEquals(now, here) ? leaderOf(here.first) ?? here.first : null;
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
    final leader =
        here.where((s) => s.hasSource && s.playing).firstOrNull ??
        here.where((s) => s.hasSource).firstOrNull ??
        here.where((s) => followersOf(s).isNotEmpty).firstOrNull ??
        here.first;
    await _lead(leader, {
      for (final s in here)
        if (s != leader) s.address,
      if (phoneSpeaker.playsWith(leader)) phoneSpeaker.address,
    });
    return [
      for (final s in all)
        if (!s.reachable) s.name,
    ];
  }

  Speaker _insert(String name, String host, int port, [String service = '', String id = '']) {
    final s = Speaker(name, _connect(host, port), id: id)..service = service;
    s
      ..addListener(_changed)
      ..addListener(_followPhone);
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
    _disposed = true;
    _timer?.cancel();
    for (final s in _all) {
      s.dispose();
    }
    super.dispose();
  }
}
