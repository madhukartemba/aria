import 'dart:async';

import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'discovery.dart';
import 'media_controls.dart';
import 'speakers.dart';
import 'ui/speakers_page.dart';
import 'ui/theme.dart';

Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();
  final prefs = await SharedPreferences.getInstance();
  final speakers = Speakers(prefs, discovery: MdnsDiscovery());
  MediaControls? controls;
  try {
    controls = await MediaControls.start(speakers);
  } on PlatformException catch (e) {
    debugPrint('no notification controls: $e'); // the app works without them
  }
  runApp(AriaApp(speakers, Look(prefs), controls: controls));
}

class AriaApp extends StatefulWidget {
  const AriaApp(this.speakers, this.look, {this.controls, super.key});

  final Speakers speakers;
  final Look look;
  final MediaControls? controls;

  @override
  State<AriaApp> createState() => _AriaAppState();
}

class _AriaAppState extends State<AriaApp> {
  late final AppLifecycleListener _lifecycle;

  @override
  void initState() {
    super.initState();
    _lifecycle = AppLifecycleListener(onShow: _show, onHide: _hide);
    _show();
  }

  void _show() {
    widget.speakers.show();
    widget.controls?.visible = true;
  }

  void _hide() {
    widget.controls?.visible = false;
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
      home: SpeakersPage(widget.speakers, widget.look),
    ),
  );
}
