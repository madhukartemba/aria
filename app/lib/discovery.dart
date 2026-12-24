import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:nsd/nsd.dart' as nsd;

typedef Found = void Function(String name, String host, int port);

abstract class Discovery {
  Future<void> start(Found found);
  Future<void> stop();
}

/// Finds Arias with mDNS. They announce two services under the speaker's name: `_aria._tcp`,
/// which only Arias have, and `_http._tcp` with the address and port of the API.
class MdnsDiscovery implements Discovery {
  static const _types = ['_aria._tcp', '_http._tcp'];
  final _running = <nsd.Discovery>[];
  final _arias = <String>{}, _done = <String>{};
  final _web = <String, nsd.Service>{};
  int _round = 0;

  @override
  Future<void> start(Found found) async {
    await stop();
    final round = _round;
    for (final type in _types) {
      try {
        // Resolved here and not by the plugin, which would resolve every printer's web page too.
        final d = await nsd.startDiscovery(type, autoResolve: false);
        if (round != _round) {
          unawaited(nsd.stopDiscovery(d));
          return;
        }
        _running.add(d);
        void seen(nsd.Service s) {
          final name = s.name;
          if (name == null || round != _round) return;
          if (type == _types.last) {
            _web[name] = s;
          } else {
            _arias.add(name);
            // Without its web service in sight, it is on the usual port of the same host.
            Timer(const Duration(seconds: 2), () => _report(name, s, round, found));
          }
          if (_arias.contains(name) && _web[name] != null) _report(name, _web[name]!, round, found);
        }

        d.addServiceListener((s, status) {
          if (status == nsd.ServiceStatus.found) {
            seen(s);
          } else {
            _done.remove(s.name);
          }
        });
        d.services.forEach(seen);
      } on nsd.NsdError catch (e) {
        debugPrint('discovery of $type: $e');
      }
    }
  }

  Future<void> _report(String name, nsd.Service service, int round, Found found) async {
    if (round != _round || !_done.add(name)) return;
    for (var attempt = 0; attempt < 3 && round == _round; attempt++) {
      try {
        final s = await nsd.resolve(service).timeout(const Duration(seconds: 6));
        final host = await _ipv4(s);
        if (host != null) {
          if (round == _round) found(serviceName(name), host, service.type == _types.last ? s.port ?? 80 : 80);
          return;
        }
      } on Object catch (e) {
        debugPrint('address of $name: $e');
      }
      await Future<void>.delayed(const Duration(seconds: 1));
    }
    if (round == _round) _done.remove(name);
  }

  /// The speaker serves IPv4 only.
  static Future<String?> _ipv4(nsd.Service s) async {
    for (final a in s.addresses ?? const <InternetAddress>[]) {
      if (a.type == InternetAddressType.IPv4) return a.address;
    }
    if (s.host == null) return null;
    final found = await InternetAddress.lookup(s.host!, type: InternetAddressType.IPv4);
    return found.firstOrNull?.address;
  }

  @override
  Future<void> stop() async {
    _round++;
    _arias.clear();
    _done.clear();
    _web.clear();
    final old = [..._running];
    _running.clear();
    for (final d in old) {
      try {
        await nsd.stopDiscovery(d);
      } on nsd.NsdError catch (e) {
        debugPrint('stopping discovery: $e');
      }
    }
  }
}

/// Some Android versions leave the escapes of DNS in names: `Living\032Room`.
String serviceName(String name) {
  if (!name.contains(r'\')) return name;
  final bytes = <int>[];
  for (var i = 0; i < name.length; i++) {
    final code = RegExp(r'\\(\d{3})').matchAsPrefix(name, i);
    if (code != null && int.parse(code[1]!) < 256) {
      bytes.add(int.parse(code[1]!));
      i += 3;
    } else if (name[i] == r'\' && i + 1 < name.length) {
      bytes.addAll(utf8.encode(name[++i]));
    } else {
      bytes.addAll(utf8.encode(name[i]));
    }
  }
  return utf8.decode(bytes, allowMalformed: true);
}
