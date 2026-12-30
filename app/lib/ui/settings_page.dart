import 'package:material_ui/material_ui.dart';

import '../speaker.dart';
import '../speakers.dart';
import 'firmware_card.dart';
import 'play_on_page.dart';
import 'setup_page.dart';
import 'theme.dart';
import 'widgets.dart';

/// What [Speaker.channel] means.
const sides = {'stereo': 'Both sides', 'left': 'Left side', 'right': 'Right side', 'mono': 'Both sides mixed (mono)'};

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

  Future<void> _forget(BuildContext context) async {
    final sure = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        title: const Text('Forget all Bluetooth devices?'),
        content: const Text('Phones, headphones and speakers have to be connected anew.'),
        actions: [
          TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
          FilledButton(onPressed: () => Navigator.pop(context, true), child: const Text('Forget')),
        ],
      ),
    );
    if (sure ?? false) await speaker.forgetBluetooth();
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
      final limit = s.volumeLimit, channel = s.channel;
      final chime = s.chime, brightness = s.brightness;
      final lineIn = s.lineIn, mix = s.mixLineIn, optical = s.optical, delay = s.outputDelay;
      final bluetooth = s.bluetooth, autoBrightness = s.autoBrightness, pairing = status.pairing;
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
                    if (lineIn != null)
                      SwitchListTile(
                        title: const Text('Line-in'),
                        subtitle: Text('Plays by itself when there is sound on it', style: context.dim),
                        value: lineIn,
                        onChanged: s.setLineIn,
                      ),
                    if (lineIn == true && mix != null)
                      SwitchListTile(
                        title: const Text('Always mix line-in'),
                        subtitle: Text('Together with other music, instead of taking turns', style: context.dim),
                        value: mix,
                        onChanged: s.setMixLineIn,
                      ),
                    if (optical != null)
                      SwitchListTile(
                        title: const Text('Optical output'),
                        subtitle: Text('The same sound, for a receiver', style: context.dim),
                        value: optical,
                        onChanged: s.setOptical,
                      ),
                    if (s.touch case final touch?)
                      SwitchListTile(
                        title: const Text('Touch'),
                        subtitle: Text(
                          'Tap to play or pause, swipe for the next song, hold right or left for the volume',
                          style: context.dim,
                        ),
                        value: touch,
                        onChanged: s.setTouch,
                      ),
                    if (s.touch ?? false)
                      SwitchListTile(
                        title: const Text('Swap left and right'),
                        subtitle: Text('If a swipe to the right goes back', style: context.dim),
                        value: s.touchTurned,
                        onChanged: s.setTouchTurned,
                      ),
                    if (autoBrightness != null)
                      SwitchListTile(
                        title: const Text('Automatic brightness'),
                        subtitle: Text(
                          'Follows the light in the room, and remembers how you like it',
                          style: context.dim,
                        ),
                        value: autoBrightness,
                        onChanged: s.setAutoBrightness,
                      ),
                    if (autoBrightness == true && status.learned)
                      ListTile(title: const Text('Forget the brightness it learned'), onTap: s.forgetBrightness),
                    if (s.followsNoise case final follows?)
                      SwitchListTile(
                        title: const Text('Adjust to room noise'),
                        subtitle: Text(
                          'Louder in a noisy room, softer in a quiet one. The microphone only measures; nothing is '
                          'recorded or sent',
                          style: context.dim,
                        ),
                        value: follows,
                        onChanged: s.setFollowsNoise,
                      ),
                    if (s.displayTurned case final turned?)
                      SwitchListTile(
                        title: const Text('Turn the display round'),
                        subtitle: Text('If the picture is upside down', style: context.dim),
                        value: turned,
                        onChanged: s.setDisplayTurned,
                      ),
                    if (delay != null)
                      _SliderTile(
                        title: 'Output delay',
                        subtitle:
                            'Raise it if this speaker is behind the others in a group, '
                            "for example through an Echo's line-in",
                        max: 500,
                        divisions: 100,
                        value: delay,
                        unit: 'ms',
                        spokenUnit: 'milliseconds',
                        onChanged: s.setOutputDelay,
                      ),
                    if (channel != null)
                      MergeSemantics(
                        child: ListTile(
                          title: const Text('Plays'),
                          subtitle: Text(
                            channel == 'left' || channel == 'right'
                                ? '${sides[channel]}, while it plays together with others'
                                : sides[channel] ?? channel,
                            style: context.dim,
                          ),
                          trailing: const Icon(Icons.chevron_right_rounded),
                          onTap: () => choose(
                            context,
                            title: 'Plays',
                            text:
                                'For a stereo pair, choose the left side on one speaker and the right side on '
                                'another, then let them play together. Alone, each plays both sides.',
                            choices: [
                              for (final MapEntry(:key, :value) in sides.entries)
                                Choice(value, () => s.setChannel(key), chosen: key == channel),
                            ],
                          ),
                        ),
                      ),
                    if (limit != null)
                      _SliderTile(
                        title: 'Volume limit',
                        subtitle: 'It never gets louder than this, whoever turns it up',
                        min: 10,
                        max: 100,
                        value: limit,
                        unit: '',
                        spokenUnit: 'of 100',
                        onChanged: s.setVolumeLimit,
                      ),
                    if (brightness != null)
                      _SliderTile(
                        title: 'Display brightness',
                        min: 1,
                        max: 100,
                        value: brightness,
                        unit: '%',
                        spokenUnit: 'percent',
                        onChanged: s.setBrightness,
                      ),
                  ],
                ),
              ),
              if (bluetooth != null) ...[
                const Heading('Bluetooth'),
                Card(
                  child: Column(
                    children: [
                      SwitchListTile(
                        title: const Text('Bluetooth'),
                        subtitle: Text(switch (status.bluetoothState) {
                          _ when status.bluetoothNote.isNotEmpty => status.bluetoothNote,
                          'failed' => 'Did not start. Turn it off and on again',
                          'starting' => 'Starting…',
                          _ when status.headphones.isNotEmpty => 'Plays on ${status.headphones}',
                          _ when status.bluetoothName.isNotEmpty => 'Connected to ${status.bluetoothName}',
                          _ => 'Play from any phone, or on your headphones',
                        }, style: context.dim),
                        value: bluetooth,
                        onChanged: s.setBluetooth,
                      ),
                      ListTile(
                        title: const Text('Connect a phone'),
                        subtitle: Text(
                          pairing > Duration.zero
                              ? 'Choose “${s.name}” in its Bluetooth settings'
                              : 'So that it can play here',
                          style: context.dim,
                        ),
                        trailing: pairing > Duration.zero ? Text(clock(pairing), style: context.dim) : null,
                        onTap: () => s.setPairing(pairing == Duration.zero),
                      ),
                      ListTile(
                        title: const Text('Headphones and speakers'),
                        subtitle: Text('Plays on: ${PlayOnPage.where(s)}', style: context.dim),
                        trailing: const Icon(Icons.chevron_right_rounded),
                        onTap: () => Navigator.push(context, MaterialPageRoute<void>(builder: (_) => PlayOnPage(s))),
                      ),
                      ListTile(
                        title: Text('Forget all Bluetooth devices', style: TextStyle(color: context.colours.error)),
                        onTap: () => _forget(context),
                      ),
                    ],
                  ),
                ),
              ],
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
                    if (s.followsNoise != null)
                      ListTile(
                        title: const Text('Sound check'),
                        subtitle: Text(switch (status.soundCheck) {
                          'listening' => 'Listening…',
                          'heard' => 'Yes, it sounds',
                          'silent' => 'No sound came out. Is the amplifier on and plugged in?',
                          'broken' => 'The microphone does not answer',
                          _ => 'Plays a short sound and listens for it',
                        }, style: context.dim),
                        trailing: const Icon(Icons.hearing_rounded),
                        onTap: s.checkSound,
                      ),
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
                  ],
                ),
              ),
              const Heading('Firmware'),
              FirmwareSettings(s),
              Padding(
                padding: const EdgeInsets.fromLTRB(6, 14, 6, 0),
                child: Text(
                  'To install firmware from a file or reset the speaker, '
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

class _SliderTile extends StatelessWidget {
  const _SliderTile({
    required this.title,
    this.subtitle,
    this.min = 0,
    required this.max,
    this.divisions,
    required this.value,
    required this.unit,
    required this.spokenUnit,
    required this.onChanged,
  });

  final String title, unit, spokenUnit;
  final String? subtitle;
  final int min, max, value;
  final int? divisions;
  final ValueChanged<int> onChanged;

  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.fromLTRB(18, 10, 8, 10),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text(title, style: context.texts.bodyLarge),
        if (subtitle != null)
          Padding(
            padding: const EdgeInsets.only(right: 10),
            child: Text(subtitle!, style: context.dim),
          ),
        Row(
          children: [
            Expanded(
              child: Slider(
                padding: const EdgeInsets.symmetric(vertical: 16, horizontal: 4),
                min: min.toDouble(),
                max: max.toDouble(),
                divisions: divisions,
                value: value.clamp(min, max).toDouble(),
                semanticFormatterCallback: (v) => '${v.round()} $spokenUnit',
                onChanged: (v) => onChanged(v.round()),
              ),
            ),
            SizedBox(
              width: 64,
              child: Text('$value $unit', textAlign: TextAlign.center, style: context.dim),
            ),
          ],
        ),
      ],
    ),
  );
}
