import 'dart:async';
import 'dart:math';

import 'package:flutter/services.dart' show HapticFeedback;
import 'package:material_ui/material_ui.dart';

import '../api/client.dart';
import '../saved_group.dart';
import '../speaker.dart';
import '../speakers.dart';
import 'theme.dart';
import 'widgets.dart';

/// Picking up a speaker: held and put on another card it plays along there, put on the place at the lower edge it
/// leaves its group. The ticks in the cards do the same, for screen readers for example. all.html has it too (grab()).
class PickUp extends ChangeNotifier {
  PickUp(this.speakers);

  final Speakers speakers;

  /// By the speaker whose card it is.
  final cards = <Speaker, GlobalKey>{};
  final _alone = GlobalKey();

  /// The page's: what a speaker was picked up from may be gone when it has been put down.
  BuildContext? _page;

  Speaker? _held;
  Offset _at = Offset.zero, _from = Offset.zero;
  bool _moved = false, _out = false;
  Speaker? _over, _busy;

  Speaker? get held => _held;

  /// Whose card it would come to now, and whose is being changed.
  Speaker? get over => _over;
  Speaker? get busy => _busy;

  Speaker _head(Speaker s) => speakers.leaderOf(s) ?? s;
  int _count(Speaker head) => 1 + (head.status?.group ?? 0);
  bool _grouped(Speaker s) => _count(_head(s)) > 1;
  bool _stays(Speaker s) => _head(s) == s && s.hasSource;

  bool isOwn(Speaker head) => _held != null && _head(_held!) == head;
  bool _full(Speaker head) => _count(head) >= SavedGroup.most;
  bool takes(Speaker head) =>
      _held != null && !isOwn(head) && head.reachable && head.status?.group != null && !_full(head);

  bool can(Speaker s) => s.reachable && s.status?.group != null && _busy == null;

  void start(Speaker s, Offset at) {
    if (!can(s)) return;
    _held = s;
    _at = _from = at;
    _moved = false;
    unawaited(HapticFeedback.mediumImpact());
    follow(at);
  }

  static bool _within(GlobalKey? key, Offset at) {
    final box = key?.currentContext?.findRenderObject();
    return box is RenderBox && box.hasSize && box.attached && (Offset.zero & box.size).contains(box.globalToLocal(at));
  }

  void follow([Offset? at]) {
    final s = _held;
    if (s == null) return;
    _at = at ?? _at;
    _moved = _moved || (_at - _from).distance > 18;
    final was = (_over, _out);
    _out = _grouped(s) && !_stays(s) && _within(_alone, _at);
    _over = _out ? null : cards.keys.where((c) => takes(c) && _within(cards[c], _at)).firstOrNull;
    if (was != (_over, _out) && (_out || _over != null)) unawaited(HapticFeedback.selectionClick());
    notifyListeners();
  }

  void cancel() {
    if (_held == null) return;
    _held = _over = null;
    _out = false;
    notifyListeners();
  }

  /// Lets go. False if it has not been moved at all.
  bool drop() {
    follow();
    final s = _held, to = _over, out = _out, moved = _moved;
    cancel();
    if (s != null && (to != null || out)) unawaited(_move(s, to));
    return moved;
  }

  void _say(String text, {String? action, VoidCallback? onAction}) {
    if (_page case final page? when page.mounted) say(page, text, action: action, onAction: onAction);
  }

  Future<void> _move(Speaker s, Speaker? to) async {
    _busy = to ?? _head(s);
    notifyListeners();
    try {
      final undo = await speakers.move(s, to: to);
      speakers.pickedUp();
      _say(
        to == null
            ? '${s.name} is on its own'
            : '${inWords([s.name, for (final x in speakers.together(s))
                if (x != s) x.name])} play together',
        action: 'Undo',
        onAction: () => unawaited(_undo(undo)),
      );
    } on AriaException catch (e) {
      _say(e.message);
    }
    _busy = null;
    notifyListeners();
  }

  Future<void> _undo(Future<void> Function() undo) async {
    try {
      await undo();
    } on AriaException catch (e) {
      _say(e.message);
    }
  }

  String get _says {
    if (_out) return 'on its own';
    if (_over case final to?) return 'with ${inWords([for (final x in speakers.together(to)) x.name])}';
    return '';
  }
}

/// Where speakers can be picked up. [scroll] goes along at the edges.
class PickUpArea extends StatefulWidget {
  const PickUpArea(this.pickUp, {required this.scroll, required this.child, super.key});

  final PickUp pickUp;
  final ScrollController scroll;
  final Widget child;

  static PickUp? of(BuildContext context) => context.dependOnInheritedWidgetOfExactType<_Scope>()?.notifier;

  @override
  State<PickUpArea> createState() => _PickUpAreaState();
}

class _PickUpAreaState extends State<PickUpArea> {
  Timer? _timer;

  PickUp get _p => widget.pickUp;

  @override
  void initState() {
    super.initState();
    _p._page = context;
    _p.addListener(_watch);
  }

  @override
  void dispose() {
    _p.removeListener(_watch);
    _p._page = null;
    _timer?.cancel();
    super.dispose();
  }

  void _watch() {
    if (_p.held == null) {
      _timer?.cancel();
      _timer = null;
    } else {
      _timer ??= Timer.periodic(const Duration(milliseconds: 16), (_) => _scrollAlong());
    }
  }

  void _scrollAlong() {
    final box = context.findRenderObject();
    if (box is! RenderBox || !widget.scroll.hasClients || !_p._moved || _p._out) return;
    const edge = 90.0;
    final y = box.globalToLocal(_p._at).dy, low = y - box.size.height + edge;
    final by = y < edge ? y - edge : max(low, 0.0);
    final position = widget.scroll.position;
    final to = (position.pixels + by / 7).clamp(position.minScrollExtent, position.maxScrollExtent);
    if (to == position.pixels) return;
    position.jumpTo(to);
    _p.follow();
  }

  @override
  Widget build(BuildContext context) => _Scope(
    notifier: _p,
    child: Stack(
      children: [
        Positioned.fill(child: widget.child),
        Positioned.fill(
          child: IgnorePointer(
            child: ListenableBuilder(listenable: _p, builder: _above),
          ),
        ),
      ],
    ),
  );

  Widget _above(BuildContext context, Widget? _) {
    final s = _p.held, box = context.findRenderObject();
    if (s == null) return const SizedBox.shrink();
    final stays = _p._stays(s);
    return Stack(
      children: [
        if (_p._grouped(s))
          Align(
            alignment: Alignment.bottomCenter,
            child: Padding(
              padding: const EdgeInsets.fromLTRB(16, 16, 16, 24),
              child: Appear(
                child: _Alone(
                  key: _p._alone,
                  over: _p._out,
                  text: stays ? 'The music comes in at ${s.name}, so it stays' : 'Put it here to play on its own',
                  can: !stays,
                ),
              ),
            ),
          ),
        if (box is RenderBox && box.hasSize)
          CustomSingleChildLayout(delegate: _AboveFinger(box.globalToLocal(_p._at)), child: _HeldPill(s, _p._says)),
      ],
    );
  }
}

class _Scope extends InheritedNotifier<PickUp> {
  const _Scope({required PickUp super.notifier, required super.child});
}

/// Over the finger, but never beyond the screen.
class _AboveFinger extends SingleChildLayoutDelegate {
  const _AboveFinger(this.at);

  final Offset at;

  @override
  BoxConstraints getConstraintsForChild(BoxConstraints constraints) =>
      BoxConstraints(maxWidth: max(constraints.maxWidth - 16, 0));

  @override
  Offset getPositionForChild(Size size, Size child) => Offset(
    (at.dx - child.width / 2).clamp(8, max(8, size.width - child.width - 8)),
    max(at.dy - child.height - 28, 4),
  );

  @override
  bool shouldRelayout(_AboveFinger old) => old.at != at;
}

class _HeldPill extends StatelessWidget {
  const _HeldPill(this.speaker, this.says);

  final Speaker speaker;
  final String says;

  @override
  Widget build(BuildContext context) => TweenAnimationBuilder(
    tween: Tween(begin: MediaQuery.disableAnimationsOf(context) ? 1.0 : .7, end: 1.0),
    duration: const Duration(milliseconds: 260),
    curve: Curves.easeOutBack,
    builder: (_, scale, child) => Transform.scale(scale: scale, child: child),
    child: Material(
      color: context.colours.primary,
      elevation: 10,
      shape: const StadiumBorder(),
      child: Padding(
        padding: const EdgeInsets.fromLTRB(7, 7, 18, 7),
        child: Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            AriaBadge(size: 34, playing: speaker.playing),
            const SizedBox(width: 10),
            Flexible(
              child: Text.rich(
                TextSpan(
                  text: speaker.name,
                  style: const TextStyle(fontWeight: FontWeight.w700),
                  children: [
                    if (says.isNotEmpty)
                      TextSpan(
                        text: '  $says',
                        style: const TextStyle(fontWeight: FontWeight.w400),
                      ),
                  ],
                ),
                maxLines: 1,
                overflow: TextOverflow.ellipsis,
                style: TextStyle(color: context.colours.onPrimary, fontSize: 16),
              ),
            ),
          ],
        ),
      ),
    ),
  );
}

class _Alone extends StatelessWidget {
  const _Alone({required this.over, required this.can, required this.text, super.key});

  final bool over, can;
  final String text;

  @override
  Widget build(BuildContext context) => AnimatedScale(
    scale: over ? 1.06 : 1,
    duration: const Duration(milliseconds: 180),
    child: Material(
      color: context.colours.surfaceContainerHigh,
      elevation: 6,
      shape: StadiumBorder(
        side: BorderSide(color: over ? context.colours.primary : context.colours.outline, width: over ? 3 : 1.5),
      ),
      child: Padding(
        padding: const EdgeInsets.symmetric(horizontal: 28, vertical: 20),
        child: Text(
          text,
          textAlign: TextAlign.center,
          style: can ? const TextStyle(fontWeight: FontWeight.w600) : context.dim,
        ),
      ),
    ),
  );
}

/// What a speaker is picked up by. Held and let go without moving, it does [onHold].
class Grab extends StatefulWidget {
  const Grab(this.speaker, {required this.child, this.onHold, super.key});

  final Speaker speaker;
  final Widget child;
  final VoidCallback? onHold;

  @override
  State<Grab> createState() => _GrabState();
}

class _GrabState extends State<Grab> with AutomaticKeepAliveClientMixin {
  PickUp? _p;
  bool _holds = false;

  /// The list may scroll it out of sight meanwhile.
  @override
  bool get wantKeepAlive => _holds;

  void _hold(bool on) {
    _holds = on;
    updateKeepAlive();
  }

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    _p = PickUpArea.of(context);
  }

  @override
  void dispose() {
    final p = _p;
    if (_holds && p != null) scheduleMicrotask(p.cancel);
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    super.build(context);
    final p = _p;
    if (p == null) return widget.child;
    return Listener(
      onPointerCancel: (_) {
        if (!_holds) return;
        _hold(false);
        p.cancel();
      },
      child: GestureDetector(
        behavior: HitTestBehavior.opaque,
        onLongPressStart: (d) {
          ScaffoldMessenger.of(context).hideCurrentSnackBar(); // it would lie on the place at the lower edge
          _hold(true);
          p.start(widget.speaker, d.globalPosition);
        },
        onLongPressMoveUpdate: (d) => p.follow(d.globalPosition),
        onLongPressEnd: (_) {
          _hold(false);
          if (!p.drop()) widget.onHold?.call();
        },
        child: widget.child,
      ),
    );
  }
}

/// The card of [head], which shows whether what is held can come to it.
class PutOn extends StatelessWidget {
  const PutOn(this.head, {required this.child, super.key});

  final Speaker head;
  final Widget child;

  @override
  Widget build(BuildContext context) {
    final p = PickUpArea.of(context);
    if (p == null) return child;
    final over = p.over == head, free = p.takes(head), busy = p.busy == head;
    final colour = over || busy
        ? context.colours.primary
        : free
        ? context.colours.outline
        : context.colours.outline.withValues(alpha: 0);
    return AnimatedScale(
      scale: over ? 1.025 : 1,
      duration: const Duration(milliseconds: 220),
      curve: Curves.easeOutBack,
      child: AnimatedOpacity(
        opacity: p.held != null && !free ? .4 : 1,
        duration: const Duration(milliseconds: 180),
        child: AnimatedContainer(
          duration: const Duration(milliseconds: 180),
          foregroundDecoration: ShapeDecoration(
            shape: switch (Theme.of(context).cardTheme.shape) {
              final RoundedRectangleBorder shape => shape.copyWith(
                side: BorderSide(color: colour, width: over ? 3 : 1.5),
              ),
              _ => RoundedRectangleBorder(
                side: BorderSide(color: colour, width: over ? 3 : 1.5),
              ),
            },
          ),
          child: child,
        ),
      ),
    );
  }
}
