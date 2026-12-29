// The handles over objects standing free in text, the Select tool's and the Text tool's (`anchor: free`, EDITOR_APP
// "Objects in text"): native paint names each one by its story and its index among the story's
// figures, and a drag of its box moves it (its `x` and `y`). Where its options size it, eight grips
// size it as InDesign's do (a drawn line's two ends move them), Shift keeping its proportions (a
// line its direction) and Alt sizing it about its centre; an image or an artwork's use keeps its
// proportions unasked. A grip dragged past the opposite side turns the box over, drawn there with a
// positive size; one with nothing left draws a line or a dot, and refuses on release. The canvas
// sends only the grip and the pointer's displacement in a gesture's steps (free_drag.ts); the
// session finds the object again in the current publication and writes only the values that change. A move, by the pointer or an arrow, stops where a quarter inch of the
// object is still on its page (on_page.ts).
import { dragPaint, outlinePaint, paintMatrices } from './drag_paint';
import { say, shown } from '../../messages/say';
import {
    dragWord,
    draggedBox,
    draggedRun,
    freeMode,
    sentDisplacement,
    vanishedBox,
    vanishedRun,
    type FreeDrag,
    type Grip,
    type Run,
} from './free_drag';
import { freeHandle, type Drag, type Handle } from './free_handle_draw';
import type { Arrow, Carrier, Gestures, Installation } from './installation';
import { placesOf, type PagePlaces } from './page_places';
import { arrowHandle, dropArrows, pressArrow } from './arrow_keys';
import { objectKeys } from './in_text_keys';
import { paintedObjects } from './near_pages';
import { followChosen, quietOutline, storyPaint, textOwns } from './quiet_handle';
import { pageSize, paintedBox, setAttributes } from './svg';
import { captured } from './pointer';
import { pressHandle, takeUp } from './waiting_press';
import { STEPS } from '../../edits/geometry';
import { keptPoint, keptSteps } from '../../edits/on_page';

/** A handle over each free object painted on the pages drawn over (near_pages.ts); with `reach`,
 * the Text tool's, pressed on the object's paint alone until it is chosen. `gestures` holds the
 * handle to focus again and the drag under way. */
export function installFreeHandles(inst: Installation, gestures: Gestures, reach = false) {
    const layers = new Map<string, SVGGElement>();
    for (const [page, shape] of paintedObjects(inst, 'g[data-object][data-free]')) {
        const key = shape.getAttribute('data-object') ?? '';
        const named = /^(.+) ([0-9]+)$/.exec(key);
        const mode = freeMode(shape.getAttribute('data-free'), inst.context.inText?.get(key));
        const box = paintedBox(page, shape);
        if (!named || !box) continue;
        const story = named[1]!;
        const h = freeHandle(inst, page, story, Number(named[2]), box, mode, reach ? shape : null);
        layers.set(key, h.layer);
        bind(h, shape, gestures, reach);
    }
    followChosen(inst, layers, gestures);
}

// A single preview changes only the display transform. The native transform and
// source remain intact, even if a gesture is cancelled or the edit is refused.
function previewPaint(h: Handle, shape: SVGGElement) {
    const key = h.layer.dataset.publishingFree!;
    const { document, revision, inText } = h.inst.context;
    const command = inText?.get(key);
    const resize = command === 'rectangle' || command === 'ellipse';
    const box = h.box;
    const move = dragPaint(h.page, shape, box, true);
    const marks = [...shape.querySelectorAll<SVGPathElement>('path[data-graphic]')];
    const space = paintMatrices(h.page, shape, true).back;
    const paint = resize ? outlinePaint(command, marks, space, box, [move]) : move;
    const outline = () =>
        h.page.querySelector<SVGRectElement>(`[data-chosen-in-text="${CSS.escape(key)}"]`);
    return (drag?: FreeDrag) => {
        h.draw(drag);
        if (!drag) {
            paint();
            const chosen = outline();
            if (chosen) setAttributes(chosen, box);
            h.inst.ports.previewFree?.({ key, document, revision, delta: null });
            return;
        }
        const sized = drag.grip.across || drag.grip.down;
        if (sized && !resize) return;
        const next = draggedBox(box, drag, h.mode);
        paint(next);
        const chosen = outline();
        if (chosen) setAttributes(chosen, next);
        h.inst.ports.previewFree?.({
            key,
            document,
            revision,
            delta: {
                x: next.x - box.x,
                y: next.y - box.y,
                width: next.width - box.width,
                height: next.height - box.height,
            },
        });
    };
}

function reset(h: Handle) {
    h.preview?.();
    delete h.preview;
}

// A press on the handle chooses the object and begins its drag, the canvas's carried press
// (waiting_press.ts `pressHandle`): a page drawn anew while it runs takes it up where its pointer is,
// and a press made while a publication is on its way waits for it.
function bind(h: Handle, shape: SVGGElement, gestures: Gestures, reach: boolean) {
    const key = `${h.story} ${h.figure}`;
    const name = `in-text/${key}`;
    keys(h, gestures, key);
    const signal = h.inst.signal;
    const index = h.inst.pages.indexOf(h.page);
    const owns = textOwns(h.inst, index, h.layer, storyPaint(h.inst, index, h.story));
    quietOutline(h.layer, signal, reach ? owns : undefined);
    const cancel = () => {
        if (h.drag) gestures.drawing = false;
        h.drag = null;
        reset(h);
    };
    const carrier: Carrier = {
        live: () => !!h.drag,
        move: (event) => move(h, placesOf(gestures), event),
        end(event) {
            if (h.drag?.pointer !== event.pointerId) return;
            gestures.drawing = false;
            finish(h, event, gestures);
        },
        cancel,
    };
    const begin = (pointer: number, at: Point, grip?: Grip, keyboard = true) => {
        press(h, placesOf(gestures), shape, pointer, at, grip, keyboard);
        if (!h.drag) return;
        gestures.drawing = true;
        h.inst.ports.selectInText?.(key);
    };
    // A press that waited, or a drag an installation drawn anew left, goes on from where it is.
    gestures.starts.set(name, (waited) => {
        if (gestures.drawing || h.preview) return;
        const at = { clientX: waited.x, clientY: waited.y };
        const grip = waited.edge ?? (waited.on && h.grips.get(waited.on));
        begin(waited.pointer, at, grip, waited.keyboard);
        if (h.drag) takeUp(gestures, h.layer, waited, carrier);
    });
    h.layer.addEventListener(
        'pointerdown',
        (event) => {
            if (gestures.drawing || h.preview) return;
            if (owns(event)) return h.inst.ports.leaveInText?.();
            if (!event.isTrusted || event.button !== 0) return;
            dropArrows(gestures);
            const grip = h.grips.get(event.target as Element);
            // What its drag reads of the page's layout it reads now, before anything is drawn.
            placesOf(gestures).press(h.inst, h.page, event);
            paintMatrices(h.page, shape, true);
            const started = () => (begin(event.pointerId, event, grip, false), h.drag && carrier);
            pressHandle(gestures, h.inst, h.layer, name, event, started, grip);
        },
        { capture: true, signal },
    );
    signal.addEventListener('abort', cancel, { once: true });
    escapeEnds(h, gestures, cancel);
}

/** The handle's keys (in_text_keys.ts), its arrows' (arrow_keys.ts): its object chosen while it is
 * drawn chosen. */
function keys(h: Handle, gestures: Gestures, key: string) {
    const arrows = arrowHandle(h.inst, gestures, {
        key,
        layer: h.layer,
        chosen: () => h.layer.getAttribute('aria-pressed') === 'true',
        make: (arrow) => nudge(h, gestures, arrow),
    });
    objectKeys(h.inst, h.layer, key, (arrow) => pressArrow(h.inst, gestures, arrows, arrow));
}

// Escape drops the arrows remembered; during a drag it ends the drag alone, before the handle's own
// keys hear it, and its carried press ends with it (waiting_press.ts: a carrier no longer live).
function escapeEnds(h: Handle, gestures: Gestures, cancel: () => void) {
    h.layer.addEventListener(
        'keydown',
        (event) => {
            if (event.key === 'Escape') dropArrows(gestures);
            if (event.key !== 'Escape' || !h.drag) return;
            event.preventDefault();
            event.stopImmediatePropagation();
            const { pointer } = h.drag;
            cancel();
            if (h.layer.hasPointerCapture(pointer)) h.layer.releasePointerCapture(pointer);
        },
        { capture: true, signal: h.inst.signal },
    );
}

type Point = { clientX: number; clientY: number };

// Begins the drag from a press at `at` on `grip` (none: the box).
function press(
    h: Handle,
    places: PagePlaces,
    shape: SVGGElement,
    pointer: number,
    at: Point,
    grip: Grip | undefined,
    keyboard: boolean,
) {
    try {
        const p = places.point(h.inst, h.page, at);
        h.drag = {
            pointer,
            x: p.x,
            y: p.y,
            dx: 0,
            dy: 0,
            grip: grip ?? { across: 0, down: 0 },
            centred: !!(at as PointerEvent).altKey,
            proportional: !!(at as PointerEvent).shiftKey,
        };
        h.preview = previewPaint(h, shape);
        captured(h.layer, pointer);
        if (keyboard) h.layer.focus({ preventScroll: true });
    } catch (error) {
        h.drag = null;
        reset(h);
        h.inst.report(shown(error));
    }
}

// An arrow's move or size, from the handle's own graph (arrow_keys.ts); the handle keeps the
// keyboard once the page is drawn anew.
function nudge(h: Handle, gestures: Gestures, { dx, dy, resize }: Arrow) {
    const { inst, story, figure, mode } = h;
    // Alt holds the bottom right corner: across 2 and down 2 (free_drag.ts). None during the
    // handle's own drag, which the canvas's gestures do not hold.
    const grip = resize ? 2 | (2 << 2) : 0;
    if (h.drag || (grip && mode === 'move')) return;
    const steps = grip
        ? { dx, dy, given: 'nudged' as const }
        : keptSteps(h.box, ownSize(h), null, dx, dy);
    if (!steps.dx && !steps.dy) return;
    gestures.focusFree = h.layer.dataset.publishingFree;
    inst.report('');
    void inst.ports.change({ kind: 'free-move', story, figure, grip, ...steps }, inst.context);
}

/** The size of the page the handle stands on, its own and not the overflow its paint shows. */
const ownSize = (h: Handle) => pageSize(h.inst.context.graph, h.inst.pages.indexOf(h.page), h.page);

// Shift and Alt count as they are held at each step, and at the release.
function follow(h: Handle, places: PagePlaces, drag: Drag, event: PointerEvent) {
    const at = places.point(h.inst, h.page, event);
    const gripped = drag.grip.across || drag.grip.down;
    const p = gripped ? at : keptPoint(h.box, ownSize(h), drag, at);
    drag.dx = Math.round((p.x - drag.x) * STEPS);
    drag.dy = Math.round((p.y - drag.y) * STEPS);
    drag.centred = event.altKey;
    drag.proportional = event.shiftKey;
}

function move(h: Handle, places: PagePlaces, event: PointerEvent) {
    const drag = h.drag;
    if (!drag || drag.pointer !== event.pointerId) return;
    event.preventDefault();
    follow(h, places, drag, event);
    h.preview?.(drag);
}

/** A line in text dragged across, up or left (`ends` from its `run`): written held in a group sized
 * to it, its preview kept until that lands. Refused, the old publication is still current: the line
 * goes back as it was. An installation replaced meanwhile has already put back its own paint. */
function turnLine(h: Handle, drag: FreeDrag, run: Run, ends: Run) {
    const { inst } = h;
    if (!inst.ports.lineInGroup) {
        reset(h);
        inst.report(say('canvas.line-turned'));
        return;
    }
    h.preview?.(drag);
    const move = {
        sx: ends.x1 - run.x1,
        sy: ends.y1 - run.y1,
        ex: ends.x2 - run.x2,
        ey: ends.y2 - run.y2,
    };
    const settled = (landed: boolean) => {
        if (!landed || inst.kept()) reset(h);
    };
    void inst.ports
        .lineInGroup(`${h.story} ${h.figure}`, move, inst.context)
        .then(settled, () => settled(false));
}

function finish(h: Handle, event: PointerEvent, gestures: Gestures) {
    const drag = h.drag;
    if (!drag || drag.pointer !== event.pointerId) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    follow(h, placesOf(gestures), drag, event);
    h.drag = null;
    if (h.layer.hasPointerCapture(event.pointerId)) h.layer.releasePointerCapture(event.pointerId);
    const { dx, dy } = sentDisplacement(drag);
    if (!dx && !dy) return reset(h);
    const { inst, story, figure, mode, box } = h;
    const run = { x1: box.x, y1: box.y, x2: box.x + box.width, y2: box.y + box.height };
    const gripped = !!(drag.grip.across || drag.grip.down);
    const vanished =
        mode === 'run'
            ? vanishedRun(draggedRun(run, drag))
            : vanishedBox(draggedBox(box, drag, mode));
    if (gripped && vanished) {
        reset(h);
        inst.report(say('canvas.free-no-extent'));
        return;
    }
    // A line written in text has a size of its own only running right of and below its start
    // (LANGUAGE "Anchored objects", 3310): one dragged across, down, up or left is written held
    // in a group sized to it, as the language asks, its preview kept until that lands.
    const ends = draggedRun(run, drag);
    const turned =
        mode === 'run' && gripped && (ends.x2 - ends.x1 < 1 / 128 || ends.y2 - ends.y1 < 1 / 128);
    if (!inst.kept()) {
        reset(h);
        inst.report(say('canvas.select-again'));
        return;
    }
    inst.report('');
    if (turned) return turnLine(h, drag, run, ends);
    const grip = dragWord(drag, mode);
    gestures.focusFree = h.layer.dataset.publishingFree;
    h.preview?.(drag);
    const settled = (landed: boolean) => {
        // Refused, the publication shown is still the one the preview stands on: the object goes
        // back. Landed, its paint stays until the installation that follows replaces this one.
        if (landed && !inst.kept()) return;
        delete gestures.focusFree;
        reset(h);
    };
    void inst.ports
        .change({ kind: 'free-move', story, figure, grip, dx, dy, given: 'dragged' }, inst.context)
        .then(settled, () => settled(false));
}
