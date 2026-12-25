import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../updater.dart';
import 'theme.dart';
import 'widgets.dart';

/// Above the speakers when there is a new version of the app.
class UpdateCard extends StatelessWidget {
  const UpdateCard(this.updater, {super.key});

  final Updater updater;

  @override
  Widget build(BuildContext context) => Card(
    child: ListTile(
      contentPadding: const EdgeInsets.fromLTRB(18, 4, 6, 4),
      title: Text('Version ${updater.update!.version} is here', style: const TextStyle(fontWeight: FontWeight.w700)),
      subtitle: Text('See what is new', style: context.dim),
      trailing: IconButton(tooltip: 'Later', onPressed: updater.later, icon: const Icon(Icons.close_rounded)),
      onTap: () => unawaited(showUpdate(context, updater)),
    ),
  );
}

/// The user asks for it.
Future<void> checkForUpdate(BuildContext context, Updater updater) async {
  final asked = await updater.check();
  if (!context.mounted) return;
  if (updater.update != null) {
    await showUpdate(context, updater);
  } else {
    say(context, asked ? 'This is the newest version' : 'Could not check for updates. Is the phone online?');
  }
}

Future<void> showUpdate(BuildContext context, Updater updater) => showModalBottomSheet<void>(
  context: context,
  showDragHandle: true,
  isScrollControlled: true,
  builder: (_) => _UpdateSheet(updater),
);

class _UpdateSheet extends StatefulWidget {
  const _UpdateSheet(this.updater);

  final Updater updater;

  @override
  State<_UpdateSheet> createState() => _UpdateSheetState();
}

class _UpdateSheetState extends State<_UpdateSheet> {
  late final AppRelease release = widget.updater.update!;
  String? problem;

  Future<void> _install() async {
    setState(() => problem = null);
    final why = await widget.updater.install();
    if (mounted) setState(() => problem = why);
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: widget.updater,
    builder: (context, _) {
      final progress = widget.updater.progress;
      return SafeArea(
        child: SingleChildScrollView(
          padding: const EdgeInsets.fromLTRB(18, 0, 18, 16),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            mainAxisSize: MainAxisSize.min,
            children: [
              Text('Aria ${release.version}', style: context.texts.titleLarge?.copyWith(fontWeight: FontWeight.w700)),
              Text(
                'You have ${widget.updater.version}. The download is ${(release.size / 1e6).ceil()} MB.',
                style: context.dim,
              ),
              const SizedBox(height: 16),
              for (final change in release.changes)
                Padding(
                  padding: const EdgeInsets.only(bottom: 8),
                  child: Row(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text('•', style: context.dim),
                      const SizedBox(width: 10),
                      Expanded(child: Text(change)),
                    ],
                  ),
                ),
              if (problem != null)
                Padding(
                  padding: const EdgeInsets.only(top: 8),
                  child: Text(problem!, style: TextStyle(color: context.colours.error)),
                ),
              const SizedBox(height: 16),
              if (progress != null) ...[
                LinearProgressIndicator(
                  value: progress,
                  minHeight: 6,
                  borderRadius: BorderRadius.circular(3),
                  semanticsLabel: 'Download',
                ),
                const SizedBox(height: 12),
                TextButton(onPressed: widget.updater.stop, child: const Text('Stop')),
              ] else
                FilledButton(onPressed: _install, child: Text(problem == null ? 'Update' : 'Try again')),
            ],
          ),
        ),
      );
    },
  );
}
