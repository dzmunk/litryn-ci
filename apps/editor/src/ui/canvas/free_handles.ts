// The select tool's handles over objects standing free in text (`anchor: free`, EDITOR_APP
// "Objects in text"): native paint names each one by its story and its index among the story's
// figures, and a drag of its box moves it (its `x` and `y`). Where its options size it, eight grips
// size it as InDesign's do (a drawn line's two ends move them), Shift keeping its proportions (a
// line its direction) and Alt sizing it about its centre; an image or an artwork's use keeps its
// proportions unasked. A grip dragged past the opposite side turns the box over, drawn there with a
// positive size; one with nothing left draws a line or a dot, and refuses on release. The canvas
// sends only the grip and the pointer's exact displacement in sixty-fourths of an inch
// (free_drag.ts); the session finds the object again in the current publication and writes only
// the values that change.
import { dragPaint } from './drag_paint';
import { addGrips, drawGrips, gripSide } from './box_grips';
import { say, shown } from '../../messages/say';
import {
    dragWord,
    draggedBox,
    draggedRun,
    freeMode,
    sentDisplacement,
    vanishedBox,
    vanishedRun,
    type Box,
    type FreeDrag,
    type FreeMode,
    type Grip,
    type Run,
} from './free_drag';
import type { Gestures, Installation } from './installation';
import { inTextObjectMenu } from './object_menu_keys';
import { focusStroke, pagePoint, paintedBox, setAttributes } from './svg';

type Drag = FreeDrag & { pointer: number; x: number; y: number };
type Handle = {
    inst: Installation;
    page: SVGSVGElement;
    story: string;
    figure: number;
    mode: FreeMode;
    layer: SVGGElement;
    box: Box;
    grips: Map<Element, Grip>;
    draw(drag?: FreeDrag): void;
    drag: Drag | null;
    preview?: ReturnType<typeof previewPaint>;
};

/** A handle over each free object painted on the installation's pages. */
export function installFreeHandles(inst: Installation, gestures?: Gestures) {
    for (const page of inst.pages)
        for (const shape of page.querySelectorAll<SVGGElement>('g[data-object][data-free]')) {
            const key = shape.getAttribute('data-object') ?? '';
            const named = /^(.+) ([0-9]+)$/.exec(key);
            const mode = freeMode(shape.getAttribute('data-free'), inst.context.inText?.get(key));
            const box = paintedBox(page, shape);
            if (!named || !box) continue;
            const h = freeHandle(inst, page, named[1]!, Number(named[2]), box, mode);
            if (gestures) bind(h, shape, gestures);
            else {
                h.layer.removeAttribute('tabindex');
                h.layer.setAttribute('aria-hidden', 'true');
                h.layer.style.pointerEvents = 'none';
            }
        }
}

const LABEL: Record<FreeMode, string> = {
    move: 'Object in text. Drag to move.',
    size: 'Object in text. Drag to move; drag a grip to size it, with Shift to keep its proportions, with Alt about its centre.',
    scale: 'Object in text. Drag to move; drag a grip to scale it, with Alt about its centre.',
    run: 'Line in text. Drag to move; drag an end to move it, with Shift along the line, with Alt both ends.',
};

// Its box, its grips and, while a drag runs, what the drag draws: the box moved or sized (a line
// its two ends), or the line or dot left of a box with nothing left.
function freeHandle(
    inst: Installation,
    page: SVGSVGElement,
    story: string,
    figure: number,
    box: Box,
    mode: FreeMode,
): Handle {
    const layer = inst.svg('g'),
        rect = inst.svg('rect'),
        mark = inst.svg('path');
    layer.dataset.publishingFree = `${story} ${figure}`;
    layer.dataset.freeMode = mode;
    setAttributes(layer, {
        role: 'button',
        tabindex: '0',
        'aria-label': LABEL[mode],
        stroke: '#2254a2',
    });
    layer.style.touchAction = 'none';
    setAttributes(rect, {
        fill: 'transparent',
        'stroke-width': '0.015625',
        'stroke-dasharray': '.06 .03',
    });
    rect.style.cursor = 'move';
    focusStroke(layer, rect);
    // A line's run, or what is left of a box with no extent: drawn, never pressed.
    setAttributes(mark, {
        fill: 'none',
        'stroke-width': '0.03125',
        'stroke-linecap': 'square',
        'pointer-events': 'none',
    });
    mark.dataset.freeMark = '';
    layer.append(rect, mark);
    const placed = addGrips(inst, layer, `${story} ${figure}`, box, mode);
    const grips = new Map<Element, Grip>(placed);
    page.append(layer);
    inst.add(layer);
    const draw = drawer(rect, mark, placed, box, mode);
    draw();
    return { inst, page, story, figure, mode, layer, box, grips, draw, drag: null };
}

// What draws the handle: its box and grips as painted, or as a drag `drag` would leave them (a
// line its two ends), with the line or dot left of a box with nothing left.
function drawer(
    rect: SVGRectElement,
    mark: SVGPathElement,
    placed: [SVGRectElement, Grip][],
    box: Box,
    mode: FreeMode,
) {
    const square = gripSide(box, mode);
    return (drag?: FreeDrag) => {
        if (mode === 'run') {
            const run = { x1: box.x, y1: box.y, x2: box.x + box.width, y2: box.y + box.height };
            const r = drag ? draggedRun(run, drag) : run;
            const x = Math.min(r.x1, r.x2),
                y = Math.min(r.y1, r.y2);
            setAttributes(rect, {
                x,
                y,
                width: Math.abs(r.x2 - r.x1),
                height: Math.abs(r.y2 - r.y1),
            });
            if (drag) mark.setAttribute('d', `M${r.x1} ${r.y1}L${r.x2} ${r.y2}`);
            else mark.removeAttribute('d');
            for (const [g, grip] of placed)
                setAttributes(g, {
                    x: (grip.across === 1 ? r.x1 : r.x2) - square / 2,
                    y: (grip.down === 1 ? r.y1 : r.y2) - square / 2,
                });
            return;
        }
        const b = drag ? draggedBox(box, drag, mode) : box;
        setAttributes(rect, b);
        if (drag && (drag.grip.across || drag.grip.down) && vanishedBox(b))
            mark.setAttribute('d', `M${b.x} ${b.y}L${b.x + b.width} ${b.y + b.height}`);
        else mark.removeAttribute('d');
        drawGrips(placed, b, square);
    };
}

/** An object in text's keys: Delete removes it, Enter and Space select it, and the Menu key or
 * Shift+F10, like a right click, select it and open its menu (object_menu_keys.ts). */
export function objectKeys(inst: Installation, layer: SVGGElement, key: string) {
    inTextObjectMenu(inst, layer, key);
    layer.addEventListener(
        'keydown',
        (event) => {
            if (!inst.current()) return;
            const remove = event.key === 'Delete' || event.key === 'Backspace';
            if (!remove && event.key !== 'Enter' && event.key !== ' ') return;
            event.preventDefault();
            event.stopPropagation();
            if (event.repeat) return;
            if (remove) inst.ports.deleteInText?.(key);
            else inst.ports.selectInText?.(key);
        },
        { signal: inst.signal },
    );
}

// A single preview changes only the display transform. The native transform and
// source remain intact, even if a gesture is cancelled or the edit is refused.
function previewPaint(h: Handle, shape: SVGGElement) {
    const key = h.layer.dataset.publishingFree!;
    const { document, revision, inText } = h.inst.context;
    const command = inText?.get(key);
    const resize = command === 'rectangle' || command === 'ellipse';
    const paint = dragPaint(h.page, shape, h.box, true);
    const box = h.box;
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

function bind(h: Handle, shape: SVGGElement, gestures: Gestures) {
    objectKeys(h.inst, h.layer, `${h.story} ${h.figure}`);
    const signal = h.inst.signal;
    h.layer.addEventListener(
        'pointerdown',
        (event) => {
            if (gestures.drawing || h.preview) return;
            press(h, event, shape);
            if (h.drag) {
                gestures.drawing = true;
                h.inst.ports.selectInText?.(`${h.story} ${h.figure}`);
            }
        },
        { capture: true, signal },
    );
    h.layer.addEventListener('pointermove', (event) => move(h, event), { signal });
    h.layer.addEventListener(
        'pointerup',
        (event) => {
            if (h.drag?.pointer !== event.pointerId) return;
            gestures.drawing = false;
            finish(h, event, gestures);
        },
        { signal },
    );
    const cancel = () => {
        if (h.drag) gestures.drawing = false;
        h.drag = null;
        reset(h);
    };
    signal.addEventListener('abort', cancel, { once: true });
    h.layer.addEventListener(
        'keydown',
        (event) => {
            if (event.key !== 'Escape' || !h.drag) return;
            event.preventDefault();
            event.stopPropagation();
            const { pointer } = h.drag;
            cancel();
            if (h.layer.hasPointerCapture(pointer)) h.layer.releasePointerCapture(pointer);
        },
        { signal },
    );
    for (const type of ['pointercancel', 'lostpointercapture'] as const)
        h.layer.addEventListener(
            type,
            (event) => {
                if (h.drag?.pointer === event.pointerId) cancel();
            },
            { signal },
        );
}

function press(h: Handle, event: PointerEvent, shape: SVGGElement) {
    if (!event.isTrusted || event.button !== 0) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    if (!h.inst.kept()) {
        h.inst.report(say('editor.still-updating'));
        return;
    }
    try {
        const p = pagePoint(h.page, event);
        const grip = h.grips.get(event.target as Element) ?? { across: 0, down: 0 };
        h.drag = {
            pointer: event.pointerId,
            x: p.x,
            y: p.y,
            dx: 0,
            dy: 0,
            grip,
            centred: event.altKey,
            proportional: event.shiftKey,
        };
        h.preview = previewPaint(h, shape);
        h.layer.setPointerCapture(event.pointerId);
        h.layer.focus({ preventScroll: true });
    } catch (error) {
        h.drag = null;
        reset(h);
        h.inst.report(shown(error));
    }
}

// Shift and Alt count as they are held at each step, and at the release.
function follow(h: Handle, drag: Drag, event: PointerEvent) {
    const p = pagePoint(h.page, event);
    drag.dx = Math.round((p.x - drag.x) * 64);
    drag.dy = Math.round((p.y - drag.y) * 64);
    drag.centred = event.altKey;
    drag.proportional = event.shiftKey;
}

function move(h: Handle, event: PointerEvent) {
    const drag = h.drag;
    if (!drag || drag.pointer !== event.pointerId) return;
    event.preventDefault();
    follow(h, drag, event);
    h.preview?.(drag);
}

// Keep the preview in place while the one checked move lands. An installation
// replaced meanwhile has already restored its own paint.
/** A line in text dragged across, up or left (`ends` from its `run`): written held in a group sized
 * to it, its preview kept until that lands. Refused, the old publication is still current: the line
 * goes back as it was. */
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
    void inst.ports.lineInGroup(`${h.story} ${h.figure}`, move, inst.context).finally(() => {
        if (inst.kept()) reset(h);
    });
}

function finish(h: Handle, event: PointerEvent, gestures: Gestures) {
    const drag = h.drag;
    if (!drag || drag.pointer !== event.pointerId) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    follow(h, drag, event);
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
    void inst.ports
        .change({ kind: 'free-move', story, figure, grip, dx, dy }, inst.context)
        .finally(() => {
            // On refusal the old publication is still current. Otherwise keep
            // the paint until the next installation replaces this one.
            if (inst.kept()) {
                delete gestures.focusFree;
                reset(h);
            }
        });
}
