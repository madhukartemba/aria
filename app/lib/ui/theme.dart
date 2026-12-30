import 'dart:async';

import 'package:material_ui/material_ui.dart';
import 'package:shared_preferences/shared_preferences.dart';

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

/// Black and white like the speaker's display, and like the web app (index.html). Only errors have a colour.
ThemeData ariaTheme(Brightness brightness) {
  final dark = brightness == Brightness.dark;
  Color c(int d, int l) => Color(dark ? d : l);
  final scheme =
      ColorScheme.fromSeed(
        seedColor: Colors.black,
        brightness: brightness,
        dynamicSchemeVariant: DynamicSchemeVariant.monochrome,
      ).copyWith(
        primary: c(0xffffffff, 0xff000000),
        onPrimary: c(0xff000000, 0xffffffff),
        surface: c(0xff000000, 0xfff4f4f4),
        onSurface: c(0xfff5f5f5, 0xff111111),
        onSurfaceVariant: c(0xff9b9b9b, 0xff666666),
        surfaceContainerLowest: c(0xff000000, 0xffffffff),
        surfaceContainerLow: c(0xff101010, 0xffffffff),
        surfaceContainer: c(0xff101010, 0xffffffff),
        surfaceContainerHigh: c(0xff1a1a1a, 0xffffffff),
        surfaceContainerHighest: c(0xff2e2e2e, 0xffe0e0e0),
        outlineVariant: c(0xff262626, 0xffe0e0e0),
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
    chipTheme: ChipThemeData(
      backgroundColor: scheme.surfaceContainer,
      selectedColor: scheme.primary,
      showCheckmark: false,
      side: BorderSide(color: scheme.outlineVariant),
      shape: const StadiumBorder(),
      labelStyle: TextStyle(
        color: WidgetStateColor.resolveWith(
          (states) => states.contains(WidgetState.selected) ? scheme.onPrimary : scheme.onSurface,
        ),
      ),
    ),
    snackBarTheme: const SnackBarThemeData(behavior: SnackBarBehavior.floating),
    // Room above and below also when the text wraps; one or two lines have it anyway.
    listTileTheme: const ListTileThemeData(
      contentPadding: EdgeInsets.symmetric(horizontal: 18),
      minVerticalPadding: 14,
    ),
  );
}

extension Colours on BuildContext {
  ColorScheme get colours => Theme.of(this).colorScheme;
  TextTheme get texts => Theme.of(this).textTheme;
  TextStyle get dim => TextStyle(color: colours.onSurfaceVariant);
}
