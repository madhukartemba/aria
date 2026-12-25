import 'package:material_ui/material_ui.dart';

import '../speaker.dart';
import '../speakers.dart';
import 'setup_page.dart';
import 'theme.dart';
import 'widgets.dart';

class SettingsPage extends StatelessWidget {
  const SettingsPage(this.speakers, this.speaker, {super.key});

  final Speakers speakers;
  final Speaker speaker;

  Future<void> _restart(BuildContext context) async {
    final sure = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        title: Text('Restart ${speaker.name}?'),
        content: const Text('Music stops, and it takes about ten seconds.'),
        actions: [
          TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
          FilledButton(onPressed: () => Navigator.pop(context, true), child: const Text('Restart')),
        ],
      ),
    );
    if (sure ?? false) await speaker.restart();
  }

  static String _signal(int rssi) => rssi == 0
      ? ''
      : '${rssi >= -60
            ? 'Strong'
            : rssi >= -72
            ? 'Medium'
            : 'Weak'} ($rssi dBm)';

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: speaker,
    builder: (context, _) {
      final s = speaker, status = s.status!;
      final chime = s.chime, brightness = s.brightness;
      Widget info(String label, String value) => ListTile(
        title: Text(label),
        trailing: ConstrainedBox(
          constraints: const BoxConstraints(maxWidth: 210),
          child: Text(value.isEmpty ? '–' : value, overflow: TextOverflow.ellipsis, style: context.dim),
        ),
      );
      return Scaffold(
        appBar: AppBar(title: const Text('Settings')),
        body: Problems(
          speakers: [s],
          child: ListView(
            padding: const EdgeInsets.fromLTRB(16, 0, 16, 32),
            children: [
              const Heading('Speaker'),
              Card(
                child: Column(
                  children: [
                    MergeSemantics(
                      child: ListTile(
                        title: const Text('Name'),
                        subtitle: Text(s.name, style: context.dim),
                        trailing: const Icon(Icons.edit_outlined),
                        onTap: () => rename(context, s),
                      ),
                    ),
                    if (chime != null)
                      SwitchListTile(
                        title: const Text('Start-up chime'),
                        subtitle: Text('Turning it on plays it once', style: context.dim),
                        value: chime,
                        onChanged: s.setChime,
                      ),
                    if (brightness != null)
                      Padding(
                        padding: const EdgeInsets.fromLTRB(18, 10, 8, 10),
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            Text('Display brightness', style: context.texts.bodyLarge),
                            Row(
                              children: [
                                Expanded(
                                  child: Slider(
                                    padding: const EdgeInsets.symmetric(vertical: 16, horizontal: 4),
                                    min: 1,
                                    max: 100,
                                    value: brightness.toDouble(),
                                    semanticFormatterCallback: (v) => '${v.round()} percent',
                                    onChanged: (v) => s.setBrightness(v.round()),
                                  ),
                                ),
                                SizedBox(
                                  width: 56,
                                  child: Text('$brightness %', textAlign: TextAlign.center, style: context.dim),
                                ),
                              ],
                            ),
                          ],
                        ),
                      ),
                  ],
                ),
              ),
              const Heading('Wi-Fi'),
              Card(
                child: Column(
                  children: [
                    MergeSemantics(
                      child: ListTile(
                        title: const Text('Network'),
                        subtitle: Text(status.ssid, style: context.dim),
                        trailing: const Icon(Icons.edit_outlined),
                        onTap: () => Navigator.push(
                          context,
                          MaterialPageRoute<Speaker>(builder: (_) => SetupPage(speakers, change: s)),
                        ),
                      ),
                    ),
                    info('Signal', _signal(status.rssi)),
                    info('Address', s.address),
                  ],
                ),
              ),
              const Heading('Help'),
              Card(
                child: Column(
                  children: [
                    ListTile(
                      title: const Text('Play a sound'),
                      subtitle: Text('To hear which speaker this is', style: context.dim),
                      trailing: const Icon(Icons.notifications_active_outlined),
                      onTap: s.playSound,
                    ),
                    ListTile(
                      title: const Text('Restart'),
                      trailing: const Icon(Icons.restart_alt_rounded),
                      onTap: () => _restart(context),
                    ),
                    info('Firmware', status.version),
                  ],
                ),
              ),
              Padding(
                padding: const EdgeInsets.fromLTRB(6, 14, 6, 0),
                child: Text(
                  'To update the firmware or reset the speaker, '
                  'open http://${s.address}/ in a browser.',
                  style: context.texts.bodySmall?.merge(context.dim),
                ),
              ),
            ],
          ),
        ),
      );
    },
  );
}
