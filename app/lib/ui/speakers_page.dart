import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../speaker.dart';
import '../speakers.dart';
import 'settings_page.dart';
import 'setup_page.dart';
import 'speaker_page.dart';
import 'theme.dart';
import 'widgets.dart';

/// Every Aria on the network.
class SpeakersPage extends StatelessWidget {
  const SpeakersPage(this.speakers, this.look, {super.key});

  final Speakers speakers;
  final Look look;

  void _open(BuildContext context, Speaker s) =>
      Navigator.push(context, MaterialPageRoute<void>(builder: (_) => SpeakerPage(speakers, s)));

  /// What holding a speaker offers.
  Future<void> _more(BuildContext context, Speaker s) => choose(
    context,
    title: s.name,
    choices: [
      Choice('Rename', () => unawaited(rename(context, s)), icon: Icons.edit_outlined),
      Choice('Play a sound', () => unawaited(s.playSound()), icon: Icons.notifications_active_outlined),
      Choice(
        'Settings',
        () => unawaited(Navigator.push(context, MaterialPageRoute<void>(builder: (_) => SettingsPage(speakers, s)))),
        icon: Icons.settings_outlined,
      ),
    ],
  );

  Future<void> _setUp(BuildContext context) async {
    final s = await Navigator.push(context, MaterialPageRoute<Speaker>(builder: (_) => SetupPage(speakers)));
    if (s != null && context.mounted) _open(context, s);
  }

  Future<void> _add(BuildContext context) async {
    final s = await askText(
      context,
      title: 'Add by address',
      action: 'Add',
      hint: '192.168.1.20',
      help: 'For a speaker that is not found by itself. Its display shows the address.',
      keyboard: TextInputType.url,
      submit: speakers.add,
    );
    if (s != null && context.mounted) _open(context, s);
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: speakers,
    builder: (context, _) {
      final all = speakers.all;
      return Scaffold(
        appBar: AppBar(
          title: const Text('Speakers'),
          actions: [
            PopupMenuButton<ThemeMode>(
              tooltip: 'Light or dark',
              icon: Icon(
                context.colours.brightness == Brightness.dark ? Icons.dark_mode_outlined : Icons.light_mode_outlined,
              ),
              onSelected: look.choose,
              itemBuilder: (_) => [
                for (final (mode, text) in const [
                  (ThemeMode.system, 'Same as phone'),
                  (ThemeMode.light, 'Light'),
                  (ThemeMode.dark, 'Dark'),
                ])
                  CheckedPopupMenuItem(value: mode, checked: look.value == mode, child: Text(text)),
              ],
            ),
            PopupMenuButton<void Function()>(
              tooltip: 'Add a speaker',
              icon: const Icon(Icons.add_rounded),
              onSelected: (f) => f(),
              itemBuilder: (_) => [
                PopupMenuItem(value: () => unawaited(_setUp(context)), child: const Text('Set up a new speaker')),
                PopupMenuItem(value: () => unawaited(_add(context)), child: const Text('Add by address')),
              ],
            ),
            const SizedBox(width: 4),
          ],
        ),
        body: Problems(
          speakers: all,
          child: RefreshIndicator(
            onRefresh: speakers.searchAgain,
            child: all.isEmpty
                ? _Empty(onSetUp: () => _setUp(context), onAdd: () => _add(context))
                : ListView.separated(
                    padding: const EdgeInsets.fromLTRB(16, 8, 16, 32),
                    physics: const AlwaysScrollableScrollPhysics(),
                    itemCount: all.length,
                    separatorBuilder: (_, _) => const SizedBox(height: 12),
                    itemBuilder: (context, i) => Appear(
                      key: ObjectKey(all[i]),
                      child: _SpeakerCard(
                        all[i],
                        leader: speakers.leaderOf(all[i]),
                        followers: speakers.followersOf(all[i]),
                        onOpen: () => _open(context, all[i]),
                        onMore: () => _more(context, all[i]),
                        onForget: () => speakers.forget(all[i]),
                      ),
                    ),
                  ),
          ),
        ),
      );
    },
  );
}

class _SpeakerCard extends StatelessWidget {
  const _SpeakerCard(
    this.speaker, {
    required this.leader,
    required this.followers,
    required this.onOpen,
    required this.onMore,
    required this.onForget,
  });

  final Speaker speaker;
  final Speaker? leader;
  final List<Speaker> followers;
  final VoidCallback onOpen, onMore, onForget;

  @override
  Widget build(BuildContext context) {
    final s = speaker, d = describe(s, leader), gone = s.online == false;
    final line = switch (s.online) {
      null => 'Connecting…',
      false => 'Not reachable',
      true when s.status!.active => d.title,
      _ => 'Ready',
    };
    final own = s.status?.active == true && s.status!.source != 'sync';
    final together = leader != null && !own
        ? 'With ${leader!.name}'
        : followers.isNotEmpty
        ? 'With ${followers.map((f) => f.name).join(', ')}'
        : '';
    return Card(
      child: InkWell(
        onTap: gone ? null : onOpen,
        onLongPress: s.reachable ? onMore : null,
        child: Padding(
          padding: const EdgeInsets.fromLTRB(16, 16, 12, 8),
          child: Column(
            children: [
              Row(
                children: [
                  SpeakerBadge(s, faded: !s.reachable),
                  const SizedBox(width: 14),
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Text(
                          s.name,
                          maxLines: 1,
                          overflow: TextOverflow.ellipsis,
                          style: context.texts.titleMedium?.copyWith(fontWeight: FontWeight.w700),
                        ),
                        Swap(
                          alignment: Alignment.centerLeft,
                          child: Text(
                            line,
                            key: ValueKey(line),
                            maxLines: 1,
                            overflow: TextOverflow.ellipsis,
                            style: context.dim,
                          ),
                        ),
                        if (together.isNotEmpty)
                          Row(
                            children: [
                              Icon(Icons.speaker_group_rounded, size: 15, color: context.colours.primary),
                              const SizedBox(width: 5),
                              Expanded(
                                child: Text(
                                  together,
                                  maxLines: 1,
                                  overflow: TextOverflow.ellipsis,
                                  style: context.texts.bodySmall?.copyWith(color: context.colours.primary),
                                ),
                              ),
                            ],
                          ),
                      ],
                    ),
                  ),
                  const SizedBox(width: 8),
                  if (gone)
                    IconButton(tooltip: 'Forget ${s.name}', onPressed: onForget, icon: const Icon(Icons.close_rounded))
                  else if (s.status?.controls.available ?? false)
                    PlayButton(s, size: 48),
                ],
              ),
              if (!gone) VolumeRow(s) else const SizedBox(height: 8),
            ],
          ),
        ),
      ),
    );
  }
}

class _Empty extends StatelessWidget {
  const _Empty({required this.onSetUp, required this.onAdd});

  final VoidCallback onSetUp, onAdd;

  @override
  Widget build(BuildContext context) => ListView(
    padding: const EdgeInsets.fromLTRB(32, 96, 32, 32),
    physics: const AlwaysScrollableScrollPhysics(),
    children: [
      const Center(child: AriaBadge(size: 84, playing: true)),
      const SizedBox(height: 28),
      Text('Looking for speakers…', textAlign: TextAlign.center, style: context.texts.titleLarge),
      const SizedBox(height: 8),
      Text('Your phone and your Aria must be on the same Wi-Fi.', textAlign: TextAlign.center, style: context.dim),
      const SizedBox(height: 32),
      FilledButton(onPressed: onSetUp, child: const Text('Set up a new speaker')),
      const SizedBox(height: 4),
      TextButton(onPressed: onAdd, child: const Text('Add by address')),
    ],
  );
}
