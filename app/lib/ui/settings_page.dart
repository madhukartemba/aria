import 'package:material_ui/material_ui.dart';

import '../speaker.dart';
import 'theme.dart';
import 'widgets.dart';

class SettingsPage extends StatelessWidget {
  const SettingsPage(this.speaker, {super.key});

  final Speaker speaker;

  Future<void> _rename(BuildContext context) => askText<void>(
    context,
    title: 'Name',
    action: 'Save',
    initial: speaker.name,
    help: 'Shown in AirPlay and DLNA apps too.',
    submit: speaker.rename,
  );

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
                        onTap: () => _rename(context),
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
              const Heading('About'),
              Card(
                child: Column(
                  children: [info('Wi-Fi', status.ssid), info('Address', s.address), info('Firmware', status.version)],
                ),
              ),
              Padding(
                padding: const EdgeInsets.fromLTRB(6, 14, 6, 0),
                child: Text(
                  'To change the Wi-Fi network, update the firmware or reset the speaker, '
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
