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
import { say, shown } from '../../messages/say';
import {
    dragWord,
    draggedBox,
    draggedRun,
    freeMode,
    gripsOf,
    sentDisplacement,
    vanishedBox,
    vanishedRun,
    type Box,
    type FreeDrag,
    type FreeMode,
    type Grip,
} from './free_drag';
import type { Installation } from './installation';
import { focusStroke, pagePoint, setAttributes } from './svg';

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
};

// A grip's side: a tenth of an inch, less on a small box, so that a quarter of the way in from
// each corner the box itself stays to be pressed.
const gripSide = (box: Box, mode: FreeMode) => {
    const extent =
        mode === 'run' ? Math.max(box.width, box.height) : Math.min(box.width, box.height);
    return Math.min(0.1, Math.max(0.03, extent / 4));
};

/** A handle over each free object painted on the installation's pages. */
export function installFreeHandles(inst: Installation) {
    for (const page of inst.pages)
        for (const shape of page.querySelectorAll<SVGGElement>('g[data-object][data-free]')) {
            const key = shape.getAttribute('data-object') ?? '';
            const named = /^(.+) ([0-9]+)$/.exec(key);
            const mode = freeMode(shape.getAttribute('data-free'), inst.context.inText?.get(key));
            const box = paintedBox(page, shape);
            if (named && box) bind(freeHandle(inst, page, named[1]!, Number(named[2]), box, mode));
        }
}

/** The shape's painted extent in the page's inches. */
export function paintedBox(page: SVGSVGElement, shape: SVGGElement): Box | null {
    const local = shape.getBBox(),
        toPage = page.getScreenCTM()?.inverse().multiply(shape.getScreenCTM()!);
    if (!toPage) return null;
    const corners = [
        [local.x, local.y],
        [local.x + local.width, local.y],
        [local.x, local.y + local.height],
        [local.x + local.width, local.y + local.height],
    ].map(([x, y]) => {
        const p = page.createSVGPoint();
        p.x = x!;
        p.y = y!;
        return p.matrixTransform(toPage);
    });
    const xs = corners.map((p) => p.x),
        ys = corners.map((p) => p.y);
    const x = Math.min(...xs),
        y = Math.min(...ys);
    return { x, y, width: Math.max(...xs) - x, height: Math.max(...ys) - y };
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
    const at = (side: number, start: number, extent: number) => start + (extent * side) / 2;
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
        // Grips stand at its corners and the middles of its sides, as drawn the right way round.
        for (const [g, grip] of placed) {
            const across = grip.across === 1 ? 0 : grip.across === 2 ? 2 : 1,
                down = grip.down === 1 ? 0 : grip.down === 2 ? 2 : 1;
            setAttributes(g, {
                x: at(across, b.x, b.width) - square / 2,
                y: at(down, b.y, b.height) - square / 2,
            });
        }
    };
}

// The grips of a box in `mode`, appended to `layer`: a side too short for three grips takes none
// at its middle, so its box stays to be pressed.
function addGrips(inst: Installation, layer: SVGGElement, key: string, box: Box, mode: FreeMode) {
    const square = gripSide(box, mode);
    const placed: [SVGRectElement, Grip][] = [];
    const shown = gripsOf(mode).filter(
        (g) => (g.across || box.width >= 3 * square) && (g.down || box.height >= 3 * square),
    );
    for (const grip of shown) {
        const g = inst.svg('rect');
        setAttributes(g, {
            width: String(square),
            height: String(square),
            fill: '#fff',
            'stroke-width': '.015625',
        });
        g.dataset.grip = grip.name;
        // The bottom right corner, as every resizable object's handle names it.
        if (grip.name === 'se') g.dataset.publishingResize = key;
        g.style.cursor = grip.cursor;
        layer.append(g);
        placed.push([g, grip]);
    }
    return placed;
}

export function objectKeys(inst: Installation, layer: SVGGElement, key: string) {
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

function bind(h: Handle) {
    objectKeys(h.inst, h.layer, `${h.story} ${h.figure}`);
    const signal = h.inst.signal;
    h.layer.addEventListener('pointerdown', (event) => press(h, event), { capture: true, signal });
    h.layer.addEventListener('pointermove', (event) => move(h, event), { signal });
    // A click selects it, a drag too: Properties shows its options.
    h.layer.addEventListener('click', () => h.inst.ports.selectInText?.(`${h.story} ${h.figure}`), {
        signal,
    });
    h.layer.addEventListener('pointerup', (event) => finish(h, event), { signal });
    for (const type of ['pointercancel', 'lostpointercapture'])
        h.layer.addEventListener(
            type,
            () => {
                if (!h.drag) return;
                h.drag = null;
                h.draw();
            },
            { signal },
        );
}

function press(h: Handle, event: PointerEvent) {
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
        h.layer.setPointerCapture(event.pointerId);
        h.layer.focus({ preventScroll: true });
    } catch (error) {
        h.drag = null;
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
    h.draw(drag);
}

// A release puts the box back where the shape stands, and sends the grip and the drag's whole
// displacement, once: the next publication draws the shape and its box where they move to. One
// left with no extent is refused here, as the session would.
function finish(h: Handle, event: PointerEvent) {
    const drag = h.drag;
    if (!drag || drag.pointer !== event.pointerId) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    follow(h, drag, event);
    h.drag = null;
    h.draw();
    if (h.layer.hasPointerCapture(event.pointerId)) h.layer.releasePointerCapture(event.pointerId);
    const { dx, dy } = sentDisplacement(drag);
    if (!dx && !dy) return;
    const { inst, story, figure, mode, box } = h;
    const run = { x1: box.x, y1: box.y, x2: box.x + box.width, y2: box.y + box.height };
    const gripped = !!(drag.grip.across || drag.grip.down);
    const vanished =
        mode === 'run'
            ? vanishedRun(draggedRun(run, drag))
            : vanishedBox(draggedBox(box, drag, mode));
    if (gripped && vanished) {
        inst.report(say('canvas.free-no-extent'));
        return;
    }
    // A line written in text has a size of its own only running right of and below its start
    // (LANGUAGE "Anchored objects", 3310): one turned up or left is drawn, and refused here.
    const ends = draggedRun(run, drag);
    if (mode === 'run' && gripped && (ends.x2 - ends.x1 < 1 / 128 || ends.y2 - ends.y1 < 1 / 128)) {
        inst.report(say('canvas.line-turned'));
        return;
    }
    if (!inst.kept()) {
        inst.report(say('canvas.select-again'));
        return;
    }
    inst.report('');
    const grip = dragWord(drag, mode);
    void inst.ports.change({ kind: 'free-move', story, figure, grip, dx, dy }, inst.context);
}
