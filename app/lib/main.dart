import 'package:material_ui/material_ui.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'discovery.dart';
import 'speakers.dart';
import 'ui/intro.dart';
import 'ui/speakers_page.dart';
import 'ui/theme.dart';
import 'updater.dart';

Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();
  final prefs = await SharedPreferences.getInstance();
  final speakers = Speakers(prefs, discovery: MdnsDiscovery());
  runApp(AriaApp(speakers, Look(prefs), Updater(prefs)));
}

class AriaApp extends StatefulWidget {
  const AriaApp(this.speakers, this.look, this.updater, {super.key});

  final Speakers speakers;
  final Look look;
  final Updater updater;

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
    widget.updater.show();
  }

  void _hide() {
    widget.speakers.hide();
    widget.updater.hide();
  }

  @override
  void dispose() {
    _lifecycle.dispose();
    widget.updater.hide();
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
      home: Intro(child: SpeakersPage(widget.speakers, widget.look, widget.updater)),
    ),
  );
}
