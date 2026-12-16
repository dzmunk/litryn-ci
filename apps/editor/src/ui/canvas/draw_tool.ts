// The drawing tools (Frame, Image, Rectangle, Ellipse, Line): a drag on a page proposes the new
// object's box on the 1/64-inch grid, and the session creates it. On a paginate's generated page a
// shape goes into the paginate's text, free beside the line under the drag's start (EDITOR_APP
// "Drawing on a paginate's page"); a frame or an image takes a page of its own, which a press
// there names. A press while the publication is on its way to the page waits for it
// (waiting_press.ts).
import { say, shown } from '../../messages/say';
import type { Gestures, Installation, ObjectPress } from './installation';
import { pagePoint, setAttributes } from './svg';
import { captured, carryPress, waitPress } from './waiting_press';

type Surface = { page: number; svg: SVGSVGElement; surface: SVGRectElement; ghost: SVGRectElement };
type Point = { x: number; y: number };
type Drawing = {
    start: ({ pointer: number } & Point) | null;
    bounds: number[] | null;
    reset(): void;
};

/** Covers every page with a drawing surface; a generated page's refuses a frame or an image,
 * saying why. */
export function installDrawTool(inst: Installation, gestures: Gestures) {
    for (const [page, svg] of inst.pages.entries()) {
        const layer = inst.svg('g'),
            surface = inst.svg('rect');
        layer.dataset.publishingDraw = inst.context.tool;
        setAttributes(surface, {
            width: svg.viewBox.baseVal.width,
            height: svg.viewBox.baseVal.height,
            fill: 'transparent',
        });
        surface.style.touchAction = 'none';
        layer.append(surface);
        svg.append(layer);
        inst.add(layer);
        const tool = inst.context.tool;
        if (
            inst.context.graph.pages[page]?.flow != null &&
            (tool === 'frame' || tool === 'image')
        ) {
            refuseDrawing(inst, page, surface);
            continue;
        }
        surface.style.cursor = 'crosshair';
        const ghost = inst.svg('rect');
        setAttributes(ghost, {
            fill: '#315cc722',
            stroke: '#315cc7',
            'stroke-width': '.02',
            'pointer-events': 'none',
        });
        layer.append(ghost);
        bindDrawing(inst, gestures, { page, svg, surface, ghost });
    }
}

/** A generated page takes no frame or placed image: a press names the page and where to place one
 * instead. */
function refuseDrawing(inst: Installation, page: number, surface: SVGRectElement) {
    surface.style.cursor = 'not-allowed';
    surface.dataset.publishingDrawRefused = '';
    surface.addEventListener(
        'pointerdown',
        (event) => {
            if (event.button !== 0) return;
            event.preventDefault();
            event.stopImmediatePropagation();
            inst.report(say('canvas.draw-on-generated-page', { page: page + 1 }));
        },
        { capture: true, signal: inst.signal },
    );
}

// The pointer on the page, in sixty-fourths of an inch, kept within the page.
function gridPoint(svg: SVGSVGElement, event: { clientX: number; clientY: number }) {
    const q = pagePoint(svg, event);
    const { width, height } = svg.viewBox.baseVal;
    const within = (value: number, extent: number) =>
        Math.max(0, Math.min(Math.round(value * 64), Math.floor(extent * 64)));
    return { x: within(q.x, width), y: within(q.y, height) };
}

const drawKey = (page: number) => `draw/${page}`;

function bindDrawing(inst: Installation, gestures: Gestures, s: Surface) {
    const drawing: Drawing = {
        start: null,
        bounds: null,
        reset() {
            if (drawing.start) gestures.drawing = false;
            drawing.start = null;
            drawing.bounds = null;
            s.ghost.setAttribute('width', '0');
            s.ghost.setAttribute('height', '0');
        },
    };
    const signal = inst.signal;
    gestures.starts.set(drawKey(s.page), (waited) => taken(inst, gestures, s, drawing, waited));
    s.surface.addEventListener('pointerdown', (event) => press(inst, gestures, s, drawing, event), {
        capture: true,
        signal,
    });
    s.surface.addEventListener('pointermove', (event) => move(inst, s, drawing, event), { signal });
    s.surface.addEventListener('pointerup', (event) => finish(inst, gestures, s, drawing, event), {
        signal,
    });
    for (const type of ['pointercancel', 'lostpointercapture'])
        s.surface.addEventListener(type, () => drawing.reset(), { signal });
    inst.context.root.addEventListener(
        'keydown',
        (event) => {
            if (event.key === 'Escape') drawing.reset();
        },
        { signal },
    );
}

function press(
    inst: Installation,
    gestures: Gestures,
    s: Surface,
    drawing: Drawing,
    event: PointerEvent,
) {
    if (!event.isTrusted || event.button !== 0) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    // A read in flight refuses no press: the drawing goes on, and what it places waits the read.
    // A publication on its way to the page is waited for: its page takes the press.
    if (!inst.kept()) return waitPress(gestures, inst, s.surface, drawKey(s.page), event);
    begin(inst, gestures, s, drawing, event.pointerId, event);
}

function begin(
    inst: Installation,
    gestures: Gestures,
    s: Surface,
    drawing: Drawing,
    pointer: number,
    at: { clientX: number; clientY: number },
    carry?: () => void,
) {
    try {
        drawing.start = { pointer, ...gridPoint(s.svg, at) };
        gestures.drawing = true;
        // A press taken still down is carried, whether or not the surface could take the pointer;
        // any other pointer the surface cannot capture was released.
        const held = captured(s.surface, pointer);
        if (carry) carry();
        else if (!held) drawing.reset();
    } catch (error) {
        drawing.reset();
        inst.report(shown(error));
    }
}

// A press that waited, taken by this installation's page: still down, the drawing starts from
// it; released meanwhile, what the drag drew is placed.
function taken(
    inst: Installation,
    gestures: Gestures,
    s: Surface,
    drawing: Drawing,
    press: ObjectPress,
) {
    if (press.down) {
        // Its pointer is followed on the page and around it (waiting_press.ts `carryPress`).
        const carry = () =>
            carryPress(gestures, s.surface.ownerDocument, press, {
                live: () => !!drawing.start,
                move: (e) => move(inst, s, drawing, e),
                end: (e) => finish(inst, gestures, s, drawing, e),
                cancel: () => drawing.reset(),
            });
        const at = { clientX: press.x, clientY: press.y };
        return begin(inst, gestures, s, drawing, press.pointer, at, carry);
    }
    if (!press.to) return;
    try {
        const start = gridPoint(s.svg, { clientX: press.x, clientY: press.y });
        const end = gridPoint(s.svg, { clientX: press.to.x, clientY: press.to.y });
        propose(inst, gestures, s, start, boxOf(start, end));
    } catch (error) {
        inst.report(shown(error));
    }
}

const boxOf = (start: Point, p: Point) => [
    Math.min(start.x, p.x),
    Math.min(start.y, p.y),
    Math.abs(p.x - start.x),
    Math.abs(p.y - start.y),
];

function move(inst: Installation, s: Surface, drawing: Drawing, event: PointerEvent) {
    const start = drawing.start;
    if (!start || start.pointer !== event.pointerId) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    // A read (the press's own, when focus left the text) leaves no context for a moment: the
    // drag goes on, and only a real change of publication or source cancels it, as when it ends.
    if (!inst.kept()) {
        drawing.reset();
        inst.report(say('editor.changed-meanwhile'));
        return;
    }
    try {
        const bounds = boxOf(start, gridPoint(s.svg, event));
        drawing.bounds = bounds;
        ['x', 'y', 'width', 'height'].forEach((field, i) =>
            s.ghost.setAttribute(field, String(bounds[i]! / 64)),
        );
    } catch (error) {
        drawing.reset();
        inst.report(shown(error));
    }
}

// An image takes its width from a drag, and its height follows; a click places it at its natural
// size, width zero here.
function finish(
    inst: Installation,
    gestures: Gestures,
    s: Surface,
    drawing: Drawing,
    event: PointerEvent,
) {
    const { start, bounds } = drawing;
    if (!start || start.pointer !== event.pointerId) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    drawing.reset();
    if (s.surface.hasPointerCapture(event.pointerId))
        s.surface.releasePointerCapture(event.pointerId);
    propose(inst, gestures, s, start, bounds);
}

function propose(
    inst: Installation,
    gestures: Gestures,
    s: Surface,
    start: Point,
    bounds: number[] | null,
) {
    const image = inst.context.tool === 'image';
    const proposed = image && (!bounds || bounds[2]! < 4) ? [start.x, start.y, 0, 0] : bounds;
    if (!proposed || (!image && (proposed[2]! < 4 || proposed[3]! < 4))) {
        inst.report(say('canvas.draw-too-small'));
        return;
    }
    place(inst, gestures, s.page, proposed);
}

// A finished gesture is placed unless its publication or source changed; a read still in flight
// (the press's own, when focus left the text) is waited out by the change it makes. Until the
// session has the proposal (an image's bytes are read first), a completion's publication waits.
function place(inst: Installation, gestures: Gestures, page: number, proposed: number[]) {
    const create = inst.ports.create;
    if (!create) return;
    if (!inst.kept()) return inst.report(say('editor.changed-meanwhile'));
    let handed = false;
    gestures.proposing += 1;
    create(page, proposed, inst.context, () => {
        if (!handed) gestures.proposing -= 1;
        handed = true;
    });
}
