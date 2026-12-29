// Arrows on the focused handle of an object on a page or standing free in text
// (EDITOR_APP "Arrows that meet pending work"): each moves it a sixty-fourth of an inch, Shift an
// eighth, or with Alt sizes it, one change each, a move no farther than keeps a quarter inch of it
// on its page (on_page.ts). One pressed while the handle is not kept, whatever the session is busy
// with (a read, a render, the change of an arrow before it, the quiet completion of pending pages),
// is remembered while its object is chosen and its handle has the keyboard, the arrows after it of
// the same kind added to it. The object's handle drawn last, anew or the same one, makes them as
// one change from its own graph once it is kept on the same document and tree; Escape, a press,
// another choice or another tool drops them.
import { ordinalShape, STEPS } from '../../edits/geometry';
import { say } from '../../messages/say';
import type { Arrow, ArrowHandle, Gestures, Installation } from './installation';
import { toolOf } from './waiting_press';

const ARROWS = ['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown'];

/** The arrow `event` presses, or null: another key, or one with Ctrl or Meta. */
export function arrowOf(event: KeyboardEvent): Arrow | null {
    const direction = ARROWS.indexOf(event.key);
    if (direction < 0 || event.ctrlKey || event.metaKey) return null;
    const step = (event.shiftKey ? STEPS / 8 : STEPS / 64) * (direction % 2 ? 1 : -1);
    const across = direction < 2;
    return { dx: across ? step : 0, dy: across ? 0 : step, resize: event.altKey };
}

/** `handle`, drawn by `inst`: from now on the one that makes the arrows remembered for its object. */
export function arrowHandle(inst: Installation, gestures: Gestures, handle: ArrowHandle) {
    if (gestures.nudge?.target === handle.key) gestures.nudge.at = { inst, handle };
    return handle;
}

/** Arrow `arrow` on `handle`, drawn by `inst`, unless a drag is under way or a press waits: made at
 * once while the handle is kept, after those remembered before it; else remembered while its object
 * is chosen and the handle has the keyboard, and otherwise the canvas says it is still updating.
 * Whether the handle took it. */
export function pressArrow(
    inst: Installation,
    gestures: Gestures,
    handle: ArrowHandle,
    arrow: Arrow,
) {
    if (gestures.drag || gestures.waiting || gestures.drawing) return false;
    // Those remembered for another object: another one has been chosen since.
    if (gestures.nudge && gestures.nudge.target !== handle.key) delete gestures.nudge;
    const kept = inst.kept();
    if (kept && !gestures.nudge) handle.make(arrow);
    else if (kept || (handle.chosen() && inst.context.root.activeElement === handle.layer)) {
        remember(inst, gestures, handle, arrow);
        if (kept) takeArrows(gestures);
    } else inst.report(say('editor.still-updating'));
    return true;
}

function remember(inst: Installation, g: Gestures, handle: ArrowHandle, arrow: Arrow) {
    const { context } = inst;
    g.nudge ??= {
        target: handle.key,
        tool: toolOf(context),
        document: context.document,
        owners: ordinalShape(context.graph),
        runs: [],
        at: { inst, handle },
    };
    g.nudge.at = { inst, handle };
    const last = g.nudge.runs.at(-1);
    if (last?.resize === arrow.resize) {
        last.dx += arrow.dx;
        last.dy += arrow.dy;
    } else g.nudge.runs.push({ ...arrow });
}

/** Drops the arrows remembered: Escape, a press. */
export function dropArrows(gestures: Gestures) {
    delete gestures.nudge;
}

/** The arrows remembered, made by their object's handle drawn last once it is kept, its object
 * still chosen and the handle focused, on the same document and tree, with no gesture under way;
 * dropped where not, and said where the document changed under them. `kept` tells whether the
 * canvas drawn now is kept: then a handle whose installation ended is that of an object gone. */
export function takeArrows(gestures: Gestures, kept?: () => boolean) {
    const held = gestures.nudge;
    if (!held) return;
    queueMicrotask(() => {
        if (gestures.nudge !== held) return;
        const { inst, handle } = held.at;
        const gone = inst.signal.aborted;
        // An installation drawn meanwhile, or this one kept again, takes them in its turn.
        if (gone ? !kept?.() : !inst.kept()) return;
        delete gestures.nudge;
        const { context } = inst;
        if (held.document !== context.document) return;
        if (gone || context.graph.outcome !== 0 || held.owners !== ordinalShape(context.graph))
            return inst.report(say('editor.changed-meanwhile'));
        const host = context.root.defaultView?.frameElement;
        const focused = context.root.activeElement === handle.layer;
        if (!focused || !host || host.ownerDocument.activeElement !== host || !handle.chosen())
            return;
        if (gestures.drag || gestures.waiting || gestures.drawing) return;
        const [run, ...rest] = held.runs;
        if (rest.length) gestures.nudge = { ...held, runs: rest };
        handle.make(run!);
    });
}
