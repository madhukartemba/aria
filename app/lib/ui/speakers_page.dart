import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../speaker.dart';
import '../speakers.dart';
import '../updater.dart';
import 'firmware_card.dart';
import 'pick_up.dart';
import 'saved_groups.dart';
import 'setup_page.dart';
import 'speaker_page.dart';
import 'theme.dart';
import 'together.dart';
import 'update_sheet.dart';
import 'widgets.dart';

/// Every Aria on the network. Speakers that play together share a card.
class SpeakersPage extends StatefulWidget {
  const SpeakersPage(this.speakers, this.look, this.updater, {super.key});

  final Speakers speakers;
  final Look look;
  final Updater updater;

  @override
  State<SpeakersPage> createState() => _SpeakersPageState();
}

class _SpeakersPageState extends State<SpeakersPage> {
  Speakers get speakers => widget.speakers;
  Look get look => widget.look;
  Updater get updater => widget.updater;

  /// The card of each leader, and of each speaker that is on its own.
  Map<Speaker, _Place> _cards = {};

  /// Those, in the order of the list. A group keeps its card when another of its speakers leads, and where two cards
  /// become one, the one in which the user is choosing speakers stays.
  List<Speaker> _heads() {
    final heads = <Speaker>{for (final s in speakers.all) speakers.leaderOf(s) ?? s}.toList();
    _cards = {
      for (final s in heads)
        s: () {
          final before = [
            ?_cards[s],
            for (final x in speakers.together(s))
              if (!heads.contains(x)) ?_cards[x],
          ];
          return before.where((c) => c.open.value).firstOrNull ?? before.firstOrNull ?? _Place();
        }(),
    };
    _pickUp.cards
      ..clear()
      ..addAll({for (final MapEntry(:key, :value) in _cards.entries) key: value.box});
    return heads;
  }

  late final _pickUp = PickUp(speakers);
  final _scroll = ScrollController();

  @override
  void dispose() {
    _pickUp.dispose();
    _scroll.dispose();
    super.dispose();
  }

  void _open(BuildContext context, Speaker s) =>
      Navigator.push(context, MaterialPageRoute<void>(builder: (_) => SpeakerPage(speakers, s)));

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

  static Widget _spaced(Widget child, {Key? key}) =>
      Padding(key: key, padding: const EdgeInsets.only(bottom: 12), child: child);

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([speakers, updater]),
    builder: (context, _) {
      final all = speakers.all;
      final grouping = all.where((s) => s.id.isNotEmpty && s.status?.group != null).length > 1;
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
                : PickUpArea(
                    _pickUp,
                    scroll: _scroll,
                    child: ListView(
                      controller: _scroll,
                      padding: const EdgeInsets.fromLTRB(16, 8, 16, 20),
                      physics: const AlwaysScrollableScrollPhysics(),
                      children: [
                        if (updater.offered) _spaced(UpdateCard(updater)),
                        if (FirmwareCard.needed(all)) _spaced(FirmwareCard(all)),
                        if (grouping) _spaced(SavedGroups(speakers)),
                        for (final s in _heads())
                          _spaced(
                            key: _cards[s]!.key,
                            Appear(
                              child: _SpeakerCard(
                                speakers,
                                s,
                                box: _cards[s]!.box,
                                unfolded: _cards[s]!.open,
                                onOpen: () => _open(context, s),
                                onForget: () => speakers.forget(s),
                              ),
                            ),
                          ),
                        if (grouping && !speakers.knowsPickUp)
                          Padding(
                            padding: const EdgeInsets.all(12),
                            child: Text(
                              'Hold a speaker and put it on another, and they play together',
                              textAlign: TextAlign.center,
                              style: context.dim,
                            ),
                          ),
                      ],
                    ),
                  ),
          ),
        ),
      );
    },
  );
}

/// A card in the list, whoever is on it.
class _Place {
  final key = UniqueKey();
  final box = GlobalKey();

  /// Whether the choice of speakers is unfolded.
  final open = ValueNotifier(false);
}

/// A speaker, or all that play together with it.
class _SpeakerCard extends StatelessWidget {
  const _SpeakerCard(
    this.speakers,
    this.speaker, {
    required this.box,
    required this.unfolded,
    required this.onOpen,
    required this.onForget,
  });

  final Speakers speakers;
  final Speaker speaker;
  final Key box;
  final ValueNotifier<bool> unfolded;
  final VoidCallback onOpen, onForget;

  @override
  Widget build(BuildContext context) {
    final s = speaker, gone = s.online == false, all = speakers.together(s), name = nameOf(all);
    final line = switch (s.online) {
      null => 'Connecting…',
      false => 'Not reachable',
      true when s.status!.active => describe(s).title,
      _ => 'Ready',
    };
    final sound = gone ? '' : soundOf(s.status, speakers.weak(s));
    // Of several, each has its own menu, and is picked up by its name.
    Widget grab(Widget child) => gone || all.length > 1 || !s.reachable
        ? child
        : Grab(s, onHold: () => unawaited(speakerMenu(context, speakers, s)), child: child);
    return PutOn(
      s,
      child: Card(
        key: box,
        child: InkWell(
          onTap: gone ? null : onOpen,
          child: Padding(
            padding: const EdgeInsets.fromLTRB(16, 16, 16, 8),
            child: Column(
              children: [
                grab(
                  Row(
                    children: [
                      SpeakerBadge(s, faded: !s.reachable),
                      const SizedBox(width: 20), // the text starts where the volume's line does
                      Expanded(
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            Text(
                              name,
                              maxLines: 1,
                              overflow: TextOverflow.ellipsis,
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
                        IconButton(
                          tooltip: 'Forget ${s.name}',
                          onPressed: onForget,
                          icon: const Icon(Icons.close_rounded),
                        )
                      else if (s.status?.controls.available ?? false)
                        PlayButton(s, size: 48),
                    ],
                  ),
                ),
                if (sound.isNotEmpty)
                  Container(
                    padding: const EdgeInsets.only(top: 10),
                    alignment: Alignment.centerLeft,
                    child: Text(
                      sound,
                      maxLines: 1,
                      overflow: TextOverflow.ellipsis,
                      style: context.texts.bodySmall?.merge(context.dim),
                    ),
                  ),
                const SizedBox(height: 4),
                if (gone)
                  const SizedBox(height: 4)
                else ...[
                  Volumes(speakers, s),
                  GroupControls(speakers, s),
                  Together(speakers, s, unfolded: unfolded),
                ],
              ],
            ),
          ),
        ),
      ),
    );
  }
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
