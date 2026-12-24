import 'dart:async';

import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'discovery.dart';
import 'media_controls.dart';
import 'speakers.dart';
import 'ui/intro.dart';
import 'ui/speakers_page.dart';
import 'ui/theme.dart';

Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();
  final prefs = await SharedPreferences.getInstance();
  final speakers = Speakers(prefs, discovery: MdnsDiscovery());
  runApp(AriaApp(speakers, Look(prefs), controls: _controls(speakers)));
}

/// The app works without them, and does not wait for them.
Future<MediaControls?> _controls(Speakers speakers) async {
  try {
    return await MediaControls.start(speakers);
  } on PlatformException catch (e) {
    debugPrint('no notification controls: $e');
    return null;
  }
}

class AriaApp extends StatefulWidget {
  const AriaApp(this.speakers, this.look, {this.controls, super.key});

  final Speakers speakers;
  final Look look;
  final Future<MediaControls?>? controls;

  @override
  State<AriaApp> createState() => _AriaAppState();
}

class _AriaAppState extends State<AriaApp> {
  late final AppLifecycleListener _lifecycle;
  MediaControls? _controls;
  bool _visible = false;

  @override
  void initState() {
    super.initState();
    _lifecycle = AppLifecycleListener(onShow: _show, onHide: _hide);
    _show();
    unawaited(
      widget.controls?.then((c) {
        _controls = c;
        c?.visible = _visible;
      }),
    );
  }

  void _show() {
    _visible = true;
    widget.speakers.show();
    _controls?.visible = true;
  }

  void _hide() {
    _visible = false;
    _controls?.visible = false;
    widget.speakers.hide();
  }

  @override
  void dispose() {
    _lifecycle.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => ValueListenableBuilder(
    valueListenable: widget.look,
    builder: (context, mode, _) => MaterialApp(
      title: 'Aria',
      debugShowCheckedModeBanner: false,
      theme: ariaTheme(Brightness.light),
      darkTheme: ariaTheme(Brightness.dark),
      themeMode: mode,
      home: Intro(child: SpeakersPage(widget.speakers, widget.look)),
    ),
  );
}
