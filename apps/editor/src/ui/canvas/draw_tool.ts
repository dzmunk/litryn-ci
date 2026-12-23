// The drawing tools (Frame, Image, Rectangle, Ellipse, Line): a drag on a page proposes the new
// object's box on the 1/64-inch grid, and the session creates it. On a paginate's generated page a
// shape goes into the paginate's text, free beside the line under the drag's start (EDITOR_APP
// "Drawing on a paginate's page"); a frame or an image takes a page of its own, which a press
// there names. A press while the publication is on its way to the page waits for it
// (waiting_press.ts), on the page it was made on, by that page's key. What a drawing proposes is
// written by that key at the session's revision (publishing.ts `createObject`), whatever was read
// meanwhile.
import { say, shown } from '../../messages/say';
import type { Gestures, Installation, ObjectPress } from './installation';
import { pagePoint, setAttributes } from './svg';
import { captured, carryPress, waitPress } from './waiting_press';

type Surface = {
    page: number;
    svg: SVGSVGElement;
    surface: SVGRectElement;
    /** What the drag draws so far: its box, or for Line the line itself. */
    ghost: SVGRectElement | SVGLineElement;
};
type Point = { x: number; y: number };
type Drawing = {
    start: ({ pointer: number } & Point) | null;
    bounds: number[] | null;
    /** Where the drag is now: a line runs from the start to it. */
    end: Point | null;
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
        // Line previews the line it draws, from where the drag began; the others their box.
        const ghost = inst.svg(tool === 'line' ? 'line' : 'rect');
        setAttributes(ghost, {
            fill: '#315cc722',
            stroke: '#315cc7',
            'stroke-width': tool === 'line' ? '.03' : '.02',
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

// The pointer on the page, in sixty-fourths of an inch, kept within the page; with `screen`, on
// the page as it stood when that was its screen transform.
function gridPoint(
    svg: SVGSVGElement,
    event: { clientX: number; clientY: number },
    screen?: DOMMatrix,
) {
    const q = pagePoint(svg, event, screen);
    const { width, height } = svg.viewBox.baseVal;
    const within = (value: number, extent: number) =>
        Math.max(0, Math.min(Math.round(value * 64), Math.floor(extent * 64)));
    return { x: within(q.x, width), y: within(q.y, height) };
}

// What a drawing's press waiting for the next installation is taken by: the key of the page it was
// made on. A page drawn again before its graph is read (a stand-in) has none it can name: the page
// the person sees under the press then takes it (waiting_press.ts `takePress`).
const drawKey = (inst: Installation, page: number) =>
    `draw/${inst.standIn ? '' : (inst.context.graph.pages[page]?.id ?? '')}`;

function bindDrawing(inst: Installation, gestures: Gestures, s: Surface) {
    const drawing: Drawing = {
        start: null,
        bounds: null,
        end: null,
        reset() {
            if (drawing.start) gestures.drawing = false;
            drawing.start = null;
            drawing.bounds = null;
            drawing.end = null;
            for (const field of ['width', 'height', 'x1', 'y1', 'x2', 'y2'])
                s.ghost.removeAttribute(field);
        },
    };
    const signal = inst.signal;
    gestures.starts.set(drawKey(inst, s.page), (waited) =>
        taken(inst, gestures, s, drawing, waited),
    );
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
    // A publication on its way to the page is waited for: the page pressed takes the press, the
    // drawing standing where it was made on it (`drawnOn`).
    if (!inst.kept()) {
        const drawnOn = inst.standIn ? undefined : (s.svg.getScreenCTM() ?? undefined);
        return waitPress(gestures, inst, s.surface, drawKey(inst, s.page), event, { drawnOn });
    }
    begin(inst, gestures, s, drawing, event.pointerId, () => gridPoint(s.svg, event));
}

function begin(
    inst: Installation,
    gestures: Gestures,
    s: Surface,
    drawing: Drawing,
    pointer: number,
    at: () => Point,
    carry?: () => void,
) {
    try {
        drawing.start = { pointer, ...at() };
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
// it; released meanwhile, what the drag drew is placed. Taken by the page it was made on, it stands
// where it was made on that page, wherever the page now is; by the page under it, where the
// pointer is on that page.
function taken(
    inst: Installation,
    gestures: Gestures,
    s: Surface,
    drawing: Drawing,
    press: ObjectPress,
) {
    const at = (x: number, y: number) =>
        gridPoint(s.svg, { clientX: x, clientY: y }, press.drawnOn);
    if (press.down) {
        // Its pointer is followed on the page and around it (waiting_press.ts `carryPress`).
        const carry = () =>
            carryPress(gestures, s.surface.ownerDocument, press, {
                live: () => !!drawing.start,
                move: (e) => move(inst, s, drawing, e),
                end: (e) => finish(inst, gestures, s, drawing, e),
                cancel: () => drawing.reset(),
            });
        const start = () => at(press.x, press.y);
        return begin(inst, gestures, s, drawing, press.pointer, start, carry);
    }
    if (!press.to) return;
    try {
        const start = at(press.x, press.y);
        const end = at(press.to.x, press.to.y);
        propose(inst, gestures, s, start, boxOf(start, end), end);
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
    // Work landing meanwhile ends no drawing: it goes on, and what it places is written by the key
    // of its page at the session's revision.
    try {
        const end = gridPoint(s.svg, event);
        const bounds = boxOf(start, end);
        drawing.bounds = bounds;
        drawing.end = end;
        if (s.ghost.localName === 'line')
            setAttributes(s.ghost, {
                x1: String(start.x / 64),
                y1: String(start.y / 64),
                x2: String(end.x / 64),
                y2: String(end.y / 64),
            });
        else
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
    const { start, bounds, end } = drawing;
    if (!start || start.pointer !== event.pointerId) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    // What the drag drew, kept to stand on the page while the session makes it (`afterimage`).
    const drawn = s.ghost.cloneNode() as SVGElement;
    drawing.reset();
    if (s.surface.hasPointerCapture(event.pointerId))
        s.surface.releasePointerCapture(event.pointerId);
    propose(inst, gestures, s, start, bounds, end, drawn);
}

function propose(
    inst: Installation,
    gestures: Gestures,
    s: Surface,
    start: Point,
    bounds: number[] | null,
    end: Point | null = null,
    drawn: SVGElement | null = null,
) {
    const tool = inst.context.tool;
    if (tool === 'line' && end)
        return place(inst, gestures, s.page, lineProposal(inst, start, end), drawn);
    const image = tool === 'image';
    const proposed = image && (!bounds || bounds[2]! < 4) ? [start.x, start.y, 0, 0] : bounds;
    if (!proposed || (!image && (proposed[2]! < 4 || proposed[3]! < 4))) {
        inst.report(say('canvas.draw-too-small'));
        return;
    }
    place(inst, gestures, s.page, proposed, drawn);
}

/** A line runs from where the drag began to where it ended, in any direction, at least a
 * sixteenth of an inch long. One running down and right is its box; any other is proposed as the
 * box it takes (a straight side a sixteenth) with its run after it, `[x, y, width, height, dx,
 * dy]`, which the editor writes as that line (publishing.ts). */
function lineProposal(inst: Installation, start: Point, end: Point): number[] {
    const dx = end.x - start.x,
        dy = end.y - start.y;
    if (Math.max(Math.abs(dx), Math.abs(dy)) < 4) {
        inst.report(say('canvas.draw-line-too-short'));
        return [];
    }
    if (dx >= 4 && dy >= 4) return [start.x, start.y, dx, dy];
    const box = boxOf(start, end);
    return [box[0]!, box[1]!, Math.max(box[2]!, 4), Math.max(box[3]!, 4), dx, dy];
}

// A finished gesture is placed by the key of its page (publishing.ts `createObject`), which waits
// for what is in flight. Until it no longer needs the publication it was drawn on (an image's bytes
// are read first), a completion's publication waits.
function place(
    inst: Installation,
    gestures: Gestures,
    page: number,
    proposed: number[],
    drawn: SVGElement | null = null,
) {
    const create = inst.ports.create;
    if (!create || !proposed.length) return;
    let handed = false;
    gestures.proposing += 1;
    const after = afterimage(inst, page, drawn);
    create(
        page,
        proposed,
        inst.context,
        () => {
            if (!handed) gestures.proposing -= 1;
            handed = true;
        },
        (made) => {
            // Made, it stands until the page that paints the shape replaces this one; refused,
            // it goes at once.
            if (!made) after?.remove();
            else setTimeout(() => after?.remove(), 3000);
        },
    );
}

/** What was drawn, left on the page while the session makes it: the page's own drawing of the
 * shape replaces this page, taking it along, so the shape never blinks out in between. */
function afterimage(inst: Installation, page: number, drawn: SVGElement | null) {
    const svg = inst.pages[page];
    if (!svg || !drawn) return null;
    drawn.dataset.publishingAfterimage = '';
    svg.append(drawn);
    return drawn;
}
