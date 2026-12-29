import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../speaker.dart';
import '../speakers.dart';
import '../updater.dart';
import 'saved_groups.dart';
import 'settings_page.dart';
import 'setup_page.dart';
import 'speaker_page.dart';
import 'theme.dart';
import 'update_sheet.dart';
import 'widgets.dart';

/// Every Aria on the network.
class SpeakersPage extends StatelessWidget {
  const SpeakersPage(this.speakers, this.look, this.updater, {super.key});

  final Speakers speakers;
  final Look look;
  final Updater updater;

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
    listenable: Listenable.merge([speakers, updater]),
    builder: (context, _) {
      final all = speakers.all, offered = updater.offered ? 1 : 0;
      final grouping = all.where((s) => s.id.isNotEmpty && s.status?.group != null).length > 1 ? 1 : 0;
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
            if (updater.version.isNotEmpty)
              PopupMenuButton<void Function()>(
                tooltip: 'About this app',
                onSelected: (f) => f(),
                itemBuilder: (_) => [
                  PopupMenuItem(enabled: false, child: Text('Aria ${updater.version}')),
                  PopupMenuItem(
                    value: () => unawaited(checkForUpdate(context, updater)),
                    child: const Text('Check for updates'),
                  ),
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
                ? _Empty(
                    update: updater.offered ? UpdateCard(updater) : null,
                    onSetUp: () => _setUp(context),
                    onAdd: () => _add(context),
                  )
                : ListView.separated(
                    padding: const EdgeInsets.fromLTRB(16, 8, 16, 32),
                    physics: const AlwaysScrollableScrollPhysics(),
                    itemCount: all.length + offered + grouping,
                    separatorBuilder: (_, _) => const SizedBox(height: 12),
                    itemBuilder: (context, i) {
                      if (i < offered) return UpdateCard(updater);
                      if (i < offered + grouping) return SavedGroups(speakers);
                      final s = all[i - offered - grouping];
                      return Appear(
                        key: ObjectKey(s),
                        child: _SpeakerCard(
                          s,
                          leader: speakers.leaderOf(s),
                          followers: speakers.companionsOf(s),
                          leads: speakers.leads(s),
                          onOpen: () => _open(context, s),
                          onMore: () => _more(context, s),
                          onForget: () => speakers.forget(s),
                        ),
                      );
                    },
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
    required this.leads,
    required this.onOpen,
    required this.onMore,
    required this.onForget,
  });

  final Speaker speaker;
  final Speaker? leader;
  final List<String> followers;
  final bool leads;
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
        ? 'With ${inWords(followers)}'
        : '';
    return Card(
      child: InkWell(
        onTap: gone ? null : onOpen,
        onLongPress: s.reachable ? onMore : null,
        child: Padding(
          padding: const EdgeInsets.fromLTRB(16, 16, 16, 8),
          child: Column(
            children: [
              Row(
                children: [
                  SpeakerBadge(s, faded: !s.reachable),
                  const SizedBox(width: 20), // the text starts where the volume's line does
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        NameAndBadge(
                          s.name,
                          leads: leads,
                          style: context.texts.titleMedium?.copyWith(fontWeight: FontWeight.w700),
                        ),
                        const SizedBox(height: 2),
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
              Room(
                child: together.isEmpty
                    ? const SizedBox(width: double.infinity)
                    : Padding(
                        padding: const EdgeInsets.only(left: 68, top: 12, bottom: 4),
                        child: Align(alignment: Alignment.centerLeft, child: _Together(together)),
                      ),
              ),
              const SizedBox(height: 4),
              if (!gone) VolumeRow(s) else const SizedBox(height: 4),
            ],
          ),
        ),
      ),
    );
  }
}

/// Who a speaker plays with.
class _Together extends StatelessWidget {
  const _Together(this.text);

  final String text;

  @override
  Widget build(BuildContext context) => DecoratedBox(
    decoration: BoxDecoration(
      color: context.colours.onSurface.withValues(alpha: .07),
      borderRadius: BorderRadius.circular(8),
    ),
    child: Padding(
      padding: const EdgeInsets.fromLTRB(8, 5, 10, 5),
      child: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          Icon(Icons.speaker_group_rounded, size: 16, color: context.colours.onSurface),
          const SizedBox(width: 8),
          Flexible(
            child: Text(
              text,
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
              style: context.texts.bodySmall?.copyWith(color: context.colours.onSurface),
            ),
          ),
        ],
      ),
    ),
  );
}

class _Empty extends StatelessWidget {
  const _Empty({required this.onSetUp, required this.onAdd, this.update});

  final Widget? update;
  final VoidCallback onSetUp, onAdd;

  @override
  Widget build(BuildContext context) => ListView(
    padding: EdgeInsets.fromLTRB(32, update == null ? 96 : 8, 32, 32),
    physics: const AlwaysScrollableScrollPhysics(),
    children: [
      if (update != null) ...[update!, const SizedBox(height: 48)],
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
