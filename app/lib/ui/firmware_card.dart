import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../firmware.dart';
import '../speaker.dart';
import 'theme.dart';
import 'widgets.dart';

/// When a speaker installs new firmware by itself. The website says the same (`when()` in all.html).
String whenInstalled(BuildContext context, Firmware f) {
  if (!f.auto) return 'Automatic updates are off';
  if (f.failed == f.newest) return 'It did not work on a speaker, which has gone back to the version before';
  final at = f.quietAt;
  if (at == null) return 'Installs by itself when nothing has played for a while';
  if (f.quietNow) return 'Installs by itself soon, when nothing plays';
  return 'Installs by itself around ${TimeOfDay.fromDateTime(at).format(context)}, when nothing plays';
}

/// Asks first when music would stop.
Future<void> installNow(BuildContext context, List<Speaker> speakers) async {
  if (speakers.any((s) => s.playing)) {
    final sure = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        title: const Text('Update now?'),
        content: const Text('The music stops for about a minute.'),
        actions: [
          TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
          FilledButton(onPressed: () => Navigator.pop(context, true), child: const Text('Update')),
        ],
      ),
    );
    if (!(sure ?? false)) return;
  }
  await Future.wait([for (final s in speakers) s.installFirmware()]);
}

String _words(List<String> a) => a.length < 2 ? a.join() : '${a.sublist(0, a.length - 1).join(', ')} and ${a.last}';

/// Above the speakers when some of them can get new firmware, or are at it.
class FirmwareCard extends StatefulWidget {
  const FirmwareCard(this.speakers, {super.key});

  final List<Speaker> speakers;

  static List<Speaker> _waiting(List<Speaker> all) => [
    for (final s in all)
      if (s.reachable && s.updating == null && s.status!.newFirmware.isNotEmpty && s.firmware?.newer == true) s,
  ];

  static bool needed(List<Speaker> all) => all.any((s) => s.updating != null) || _waiting(all).isNotEmpty;

  @override
  State<FirmwareCard> createState() => _FirmwareCardState();
}

class _FirmwareCardState extends State<FirmwareCard> {
  bool _asking = false;

  Future<void> _install(List<Speaker> speakers) async {
    setState(() => _asking = true);
    await installNow(context, speakers);
    if (mounted) setState(() => _asking = false);
  }

  @override
  Widget build(BuildContext context) {
    final all = widget.speakers, waiting = FirmwareCard._waiting(all);
    final going = [
      for (final s in all)
        if (s.updating != null) s,
    ];
    final bold = context.texts.titleMedium?.copyWith(fontWeight: FontWeight.w700);
    return Card(
      child: Padding(
        padding: const EdgeInsets.fromLTRB(18, 14, 18, 16),
        child: Room(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: going.isNotEmpty
                ? [
                    Text(going.every((s) => s.updating!.worked) ? 'Everything is up to date' : 'Updating', style: bold),
                    for (final s in going) ...[
                      const SizedBox(height: 12),
                      Text(s.name, maxLines: 1, overflow: TextOverflow.ellipsis),
                      const SizedBox(height: 4),
                      UpdateProgress(s.updating!),
                    ],
                  ]
                : [
                    Text('New firmware ${waiting.first.firmware!.newest}', style: bold),
                    const SizedBox(height: 2),
                    Text(
                      '${waiting.length < all.length ? 'For ${_words([for (final s in waiting) s.name])}. ' : ''}'
                      '${whenInstalled(context, waiting.first.firmware!)}',
                      style: context.dim,
                    ),
                    const SizedBox(height: 10),
                    for (final c in waiting.first.firmware!.changes)
                      Padding(padding: const EdgeInsets.only(bottom: 4), child: Text('•  $c')),
                    const SizedBox(height: 10),
                    FilledButton(
                      onPressed: _asking ? null : () => unawaited(_install(waiting)),
                      child: const Text('Update now'),
                    ),
                  ],
          ),
        ),
      ),
    );
  }
}

class UpdateProgress extends StatelessWidget {
  const UpdateProgress(this.updating, {super.key});

  final Updating updating;

  @override
  Widget build(BuildContext context) {
    final u = updating;
    final now = u.result.isNotEmpty
        ? u.result
        : u.restarting
        ? 'Restarting…'
        : 'Loading, ${u.progress} %';
    final part = u.worked
        ? 1.0
        : u.result.isNotEmpty
        ? 0.0
        : u.restarting
        ? .95
        : u.progress * .009;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        TweenAnimationBuilder(
          tween: Tween(end: part),
          duration: const Duration(milliseconds: 600),
          builder: (_, v, _) => LinearProgressIndicator(value: v, borderRadius: BorderRadius.circular(9), minHeight: 6),
        ),
        const SizedBox(height: 4),
        Text(now, style: context.texts.bodySmall?.merge(context.dim)),
      ],
    );
  }
}

/// In the settings of one speaker.
class FirmwareSettings extends StatelessWidget {
  const FirmwareSettings(this.speaker, {super.key});

  final Speaker speaker;

  @override
  Widget build(BuildContext context) {
    final s = speaker, f = s.firmware, u = s.updating;
    final checking = f?.state == 'checking';
    final at = f?.quietAt;
    return Card(
      child: Column(
        children: [
          ListTile(
            title: const Text('Version'),
            trailing: Text(s.status!.version, style: context.dim),
          ),
          if (f != null) ...[
            SwitchListTile(
              title: const Text('Automatic updates'),
              subtitle: Text(
                at == null
                    ? 'When nothing has played for a while'
                    : 'When nothing plays, next around ${TimeOfDay.fromDateTime(at).format(context)}',
                style: context.dim,
              ),
              value: s.autoUpdate,
              onChanged: s.setAutoUpdate,
            ),
            if (u != null)
              ListTile(
                title: Text('Update to ${u.to}'),
                subtitle: Padding(padding: const EdgeInsets.only(top: 8), child: UpdateProgress(u)),
              )
            else
              ListTile(
                title: Text(f.newer ? 'Update now to ${f.newest}' : 'Check for updates'),
                subtitle: switch (f) {
                  Firmware(newer: true) => Text(f.changes.join('\n'), style: context.dim),
                  Firmware(error: final e) when e.isNotEmpty => Text(
                    e[0].toUpperCase() + e.substring(1),
                    style: context.dim,
                  ),
                  Firmware(checked: true) when !checking => Text('This is the newest version', style: context.dim),
                  _ => null,
                },
                trailing: checking ? const Turning() : Icon(f.newer ? Icons.download_rounded : Icons.refresh_rounded),
                onTap: checking ? null : () => unawaited(f.newer ? installNow(context, [s]) : s.checkFirmware()),
              ),
          ],
        ],
      ),
    );
  }
}
