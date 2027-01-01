// The drawing tools (Frame, Image, Rectangle, Ellipse, Line): a drag on a page proposes the new
// object's box in a gesture's steps. The session rounds its edges once in the unit of the page
// rulers when it writes the call. On a text flow's generated page a
// shape or a picture goes into the paginate's text, free beside the line under the drag's start
// (EDITOR_APP "Drawing on a paginate's page"); a frame takes a page of its own, which a press
// there names. A press while the publication is on its way to the page waits for it
// (waiting_press.ts), on the page it was made on, by that page's key. What a drawing proposes is
// written by that key at the session's revision (publishing.ts `createObject`), whatever was read
// meanwhile.
import { STEPS } from '../../edits/geometry';
import type { DrawnEnds } from '../../edits/drawn_line';
import { say, shown } from '../../messages/say';
import type { Gestures, Installation, ObjectPress } from './installation';
import { type Ground, inches, lineTies, type Point } from './drawn_ties';
import { showTargets, type LineTarget } from './line_target';
import { placesOf, pointOn } from './page_places';
import { setAttributes, setStyle } from './svg';
import { captured } from './pointer';
import { carryPress, carryStarted, waitPress } from './waiting_press';

/** The least a drag draws, a sixteenth of an inch. */
const LEAST = STEPS / 16;
type Surface = Ground & {
    svg: SVGSVGElement;
    surface: SVGRectElement;
    /** What the drag draws so far: its box, or for Line the line itself. */
    ghost: SVGRectElement | SVGLineElement;
};
type Drawing = {
    start: ({ pointer: number } & Point) | null;
    bounds: number[] | null;
    /** Where the drag is now: a line runs from the start to it. */
    end: Point | null;
    reset(): void;
};

/** Covers each page drawn over (near_pages.ts) with a drawing surface, and the page a press waits
 * on or carries a drawing on wherever it stands (`heldKeys`); a generated page's refuses a frame,
 * saying why. */
export function installDrawTool(inst: Installation, gestures: Gestures) {
    for (const [page, svg] of inst.pages.entries()) {
        if (!inst.near.has(svg) && !inst.held.has(drawKey(inst, page))) continue;
        const tool = inst.context.tool;
        const layer = inst.take(svg, `draw/${page}`, 'g'),
            surface = inst.take(layer, 'surface', 'rect');
        setAttributes(layer, { 'data-publishing-draw': tool ?? '' });
        setAttributes(surface, {
            width: svg.viewBox.baseVal.width,
            height: svg.viewBox.baseVal.height,
            fill: 'transparent',
        });
        setStyle(surface, { 'touch-action': 'none' });
        if (inst.context.graph.pages[page]?.flow != null && tool === 'frame') {
            refuseDrawing(inst, page, surface);
            continue;
        }
        setStyle(surface, { cursor: 'crosshair' });
        // Line previews the line it draws, from where the drag began; the others their box.
        const ghost = inst.take(layer, 'ghost', tool === 'line' ? 'line' : 'rect');
        setAttributes(ghost, {
            fill: '#315cc722',
            stroke: '#315cc7',
            'stroke-width': tool === 'line' ? '.03' : '.02',
            'pointer-events': 'none',
        });
        bindDrawing(inst, gestures, { page, svg, surface, ghost });
    }
}

/** A generated page takes no frame: a press names the page and where to draw one instead. */
function refuseDrawing(inst: Installation, page: number, surface: SVGRectElement) {
    setStyle(surface, { cursor: 'not-allowed' });
    setAttributes(surface, { 'data-publishing-draw-refused': '' });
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

/** Keep each pointer position on the page, in the same steps as a move or resize. */
function gridPoint(
    svg: SVGSVGElement,
    event: { clientX: number; clientY: number },
    toPage: DOMMatrix,
) {
    const q = pointOn(svg, event, toPage);
    const { width, height } = svg.viewBox.baseVal;
    const within = (value: number, extent: number) =>
        Math.round(Math.max(0, Math.min(value, extent)) * STEPS);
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
            if (s.targets) showTargets(inst, s.page, {}, 1);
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
    s.surface.addEventListener('pointermove', (event) => move(inst, gestures, s, drawing, event), {
        signal,
    });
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
    // What the drawing reads of the page's layout it reads now, before anything is drawn. A read in
    // flight refuses no press: the drawing goes on, and what it places waits the read. A
    // publication on its way to the page is waited for: the page pressed takes the press, the
    // drawing standing where it was made on it (`drawnOn`).
    const places = placesOf(gestures);
    places.press(inst, s.svg, event);
    const drawnOn = places.toPage(inst, s.svg);
    if (!inst.kept()) {
        const made = inst.standIn ? {} : { drawnOn };
        return waitPress(gestures, inst, s.surface, drawKey(inst, s.page), event, made);
    }
    begin(inst, gestures, s, drawing, event.pointerId, () => gridPoint(s.svg, event, drawnOn));
    // Carried, a page drawn anew while it runs takes it up where its pointer is, its start where
    // it was made on the page (waiting_press.ts `carryStarted`).
    const made = { resize: false, drawnOn };
    const carried = carrier(inst, gestures, s, drawing);
    if (drawing.start)
        carryStarted(gestures, inst, s.surface, drawKey(inst, s.page), event, carried, made);
}

/** The drawing a press carries (waiting_press.ts `carryPress`). */
const carrier = (inst: Installation, gestures: Gestures, s: Surface, drawing: Drawing) => ({
    live: () => !!drawing.start,
    move: (e: PointerEvent) => move(inst, gestures, s, drawing, e),
    end: (e: PointerEvent) => finish(inst, gestures, s, drawing, e),
    cancel: () => drawing.reset(),
});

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
        lineTies(inst, s, drawing.start, null, pixelOf(inst, gestures, s));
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
    const toPage = press.drawnOn ?? placesOf(gestures).toPage(inst, s.svg);
    const at = (x: number, y: number) => gridPoint(s.svg, { clientX: x, clientY: y }, toPage);
    if (press.down) {
        // Its pointer is followed on the page and around it (waiting_press.ts `carryPress`).
        const carry = () =>
            carryPress(
                gestures,
                s.surface.ownerDocument,
                press,
                carrier(inst, gestures, s, drawing),
            );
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

function move(
    inst: Installation,
    gestures: Gestures,
    s: Surface,
    drawing: Drawing,
    event: PointerEvent,
) {
    const start = drawing.start;
    if (!start) return hover(inst, gestures, s, event);
    if (start.pointer !== event.pointerId) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    // Work landing meanwhile ends no drawing: it goes on, and what it places is written by the key
    // of its page at the session's revision.
    try {
        const end = gridPoint(s.svg, event, placesOf(gestures).toPage(inst, s.svg));
        const bounds = boxOf(start, end);
        drawing.bounds = bounds;
        drawing.end = end;
        if (s.ghost.localName === 'line') {
            const ties = lineTies(inst, s, start, end, pixelOf(inst, gestures, s));
            const [a, b] = [ties?.from?.at ?? inches(start), ties?.to?.at ?? inches(end)];
            setAttributes(s.ghost, { x1: a.x, y1: a.y, x2: b.x, y2: b.y });
        } else
            ['x', 'y', 'width', 'height'].forEach((field, i) =>
                s.ghost.setAttribute(field, String(bounds[i]! / STEPS)),
            );
    } catch (error) {
        drawing.reset();
        inst.report(shown(error));
    }
}

/** A pixel in the inches of the page drawn on. */
const pixelOf = (inst: Installation, gestures: Gestures, s: Surface) =>
    Math.abs(placesOf(gestures).toPage(inst, s.svg).a);

/** Shows what a line pressed here would start at. */
function hover(inst: Installation, gestures: Gestures, s: Surface, event: PointerEvent) {
    if (inst.context.tool !== 'line' || gestures.drawing || !inst.kept()) return;
    const toPage = s.svg.getScreenCTM()?.inverse();
    if (toPage) lineTies(inst, s, gridPoint(s.svg, event, toPage), null, Math.abs(toPage.a));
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
    const ties = end && lineTies(inst, s, start, end, pixelOf(inst, gestures, s), false);
    if (ties && (ties.from || ties.to)) {
        const at = (target: LineTarget | null, { x, y }: Point): string | [number, number] =>
            target?.end ?? [x, y];
        const ends = { from: at(ties.from, start), to: at(ties.to, end) };
        return place(inst, gestures, s.page, boxOf(start, end), drawn, ends);
    }
    if (tool === 'line' && end)
        return place(inst, gestures, s.page, lineProposal(inst, start, end), drawn);
    const image = tool === 'image';
    const proposed = image && (!bounds || bounds[2]! < LEAST) ? [start.x, start.y, 0, 0] : bounds;
    if (!proposed || (!image && (proposed[2]! < LEAST || proposed[3]! < LEAST))) {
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
    if (Math.max(Math.abs(dx), Math.abs(dy)) < LEAST) {
        inst.report(say('canvas.draw-line-too-short'));
        return [];
    }
    if (dx >= LEAST && dy >= LEAST) return [start.x, start.y, dx, dy];
    const box = boxOf(start, end);
    return [box[0]!, box[1]!, Math.max(box[2]!, LEAST), Math.max(box[3]!, LEAST), dx, dy];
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
    ends?: DrawnEnds,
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
        ends,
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
