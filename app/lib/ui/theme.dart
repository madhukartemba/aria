import 'dart:async';

import 'package:material_ui/material_ui.dart';
import 'package:shared_preferences/shared_preferences.dart';

/// The colours of the web app (firmware/main/web/index.html).
const violet = Color(0xff7c5cff), pink = Color(0xffff5c9a);
const ariaGradient = LinearGradient(begin: Alignment.topLeft, end: Alignment.bottomRight, colors: [violet, pink]);

/// Light, dark or as the phone; remembered between starts.
class Look extends ValueNotifier<ThemeMode> {
  Look(this._prefs) : super(ThemeMode.values.asNameMap()[_prefs.getString(_key)] ?? ThemeMode.system);

  static const _key = 'theme';
  final SharedPreferences _prefs;

  void choose(ThemeMode mode) {
    value = mode;
    unawaited(_prefs.setString(_key, mode.name));
  }
}

ThemeData ariaTheme(Brightness brightness) {
  final dark = brightness == Brightness.dark;
  Color c(int d, int l) => Color(dark ? d : l);
  final scheme = ColorScheme.fromSeed(seedColor: violet, brightness: brightness).copyWith(
    primary: c(0xff9a82ff, 0xff6a48f5),
    onPrimary: Colors.white,
    surface: c(0xff0d0c14, 0xfff4f3f8),
    onSurface: c(0xfff2f1f7, 0xff17161f),
    onSurfaceVariant: c(0xff9a98ab, 0xff6d6b7e),
    surfaceContainerLowest: c(0xff17161f, 0xffffffff),
    surfaceContainerLow: c(0xff17161f, 0xffffffff),
    surfaceContainer: c(0xff17161f, 0xffffffff),
    surfaceContainerHigh: c(0xff1f1e2a, 0xffffffff),
    surfaceContainerHighest: c(0xff2a2937, 0xffe4e2ec),
    outlineVariant: c(0xff2a2937, 0xffe4e2ec),
    error: c(0xffff7c89, 0xffc7283a),
  );
  return ThemeData(
    colorScheme: scheme,
    scaffoldBackgroundColor: scheme.surface,
    appBarTheme: AppBarTheme(
      backgroundColor: scheme.surface,
      surfaceTintColor: Colors.transparent,
      titleTextStyle: TextStyle(color: scheme.onSurface, fontSize: 22, fontWeight: FontWeight.w700),
    ),
    cardTheme: CardThemeData(
      color: scheme.surfaceContainer,
      elevation: 0,
      margin: EdgeInsets.zero,
      clipBehavior: Clip.antiAlias,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(22),
        side: BorderSide(color: scheme.outlineVariant),
      ),
    ),
    sliderTheme: SliderThemeData(
      trackHeight: 6,
      activeTrackColor: scheme.primary,
      inactiveTrackColor: scheme.surfaceContainerHighest,
      thumbColor: scheme.primary,
      overlayShape: const RoundSliderOverlayShape(overlayRadius: 20),
    ),
    snackBarTheme: const SnackBarThemeData(behavior: SnackBarBehavior.floating),
    listTileTheme: const ListTileThemeData(contentPadding: EdgeInsets.symmetric(horizontal: 18)),
  );
}

extension Colours on BuildContext {
  ColorScheme get colours => Theme.of(this).colorScheme;
  TextTheme get texts => Theme.of(this).textTheme;
  TextStyle get dim => TextStyle(color: colours.onSurfaceVariant);
}
