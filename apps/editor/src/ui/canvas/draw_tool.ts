// The drawing tools (Frame, Image, Rectangle, Ellipse, Line): a drag on a page proposes the new
// object's box on the 1/64-inch grid, and the session creates it. A paginate's generated page holds
// only its text and decorations (LANGUAGE §4): a press there says so and where to draw instead.
import { say, shown } from '../../messages/say';
import type { Installation } from './installation';
import { pagePoint, setAttributes } from './svg';

type Surface = { page: number; svg: SVGSVGElement; surface: SVGRectElement; ghost: SVGRectElement };
type Drawing = {
    start: { pointer: number; x: number; y: number } | null;
    bounds: number[] | null;
    reset(): void;
};

/** Covers every page with a drawing surface; a generated page's refuses, saying why. */
export function installDrawTool(inst: Installation) {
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
        if (inst.context.graph.pages[page]?.flow != null) {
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
        bindDrawing(inst, { page, svg, surface, ghost });
    }
}

/** A generated page takes no drawn object: a press names the page and where to draw instead. */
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
function gridPoint(svg: SVGSVGElement, event: PointerEvent) {
    const q = pagePoint(svg, event);
    const { width, height } = svg.viewBox.baseVal;
    const within = (value: number, extent: number) =>
        Math.max(0, Math.min(Math.round(value * 64), Math.floor(extent * 64)));
    return { x: within(q.x, width), y: within(q.y, height) };
}

function bindDrawing(inst: Installation, s: Surface) {
    const drawing: Drawing = {
        start: null,
        bounds: null,
        reset() {
            drawing.start = null;
            drawing.bounds = null;
            s.ghost.setAttribute('width', '0');
            s.ghost.setAttribute('height', '0');
        },
    };
    const signal = inst.signal;
    s.surface.addEventListener('pointerdown', (event) => press(inst, s, drawing, event), {
        capture: true,
        signal,
    });
    s.surface.addEventListener('pointermove', (event) => move(inst, s, drawing, event), { signal });
    s.surface.addEventListener('pointerup', (event) => finish(inst, s, drawing, event), { signal });
    for (const type of ['pointercancel', 'lostpointercapture'])
        s.surface.addEventListener(type, drawing.reset, { signal });
    inst.context.root.addEventListener(
        'keydown',
        (event) => {
            if (event.key === 'Escape') drawing.reset();
        },
        { signal },
    );
}

function press(inst: Installation, s: Surface, drawing: Drawing, event: PointerEvent) {
    if (!event.isTrusted || event.button !== 0) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    if (!inst.current()) {
        inst.report(say('editor.still-updating'));
        return;
    }
    try {
        drawing.start = { pointer: event.pointerId, ...gridPoint(s.svg, event) };
        s.surface.setPointerCapture(event.pointerId);
    } catch (error) {
        drawing.reset();
        inst.report(shown(error));
    }
}

function move(inst: Installation, s: Surface, drawing: Drawing, event: PointerEvent) {
    const start = drawing.start;
    if (!start || start.pointer !== event.pointerId) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    // A short query the press began (focus left the text) leaves no context for a moment: the
    // drag goes on, and only a real change of publication cancels it, as when it finishes.
    if (inst.ports.context() && !inst.current()) {
        drawing.reset();
        inst.report(say('editor.changed-meanwhile'));
        return;
    }
    try {
        const p = gridPoint(s.svg, event);
        const bounds = [
            Math.min(start.x, p.x),
            Math.min(start.y, p.y),
            Math.abs(p.x - start.x),
            Math.abs(p.y - start.y),
        ];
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
function finish(inst: Installation, s: Surface, drawing: Drawing, event: PointerEvent) {
    const { start, bounds } = drawing;
    if (!start || start.pointer !== event.pointerId) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    const image = inst.context.tool === 'image';
    const proposed = image && (!bounds || bounds[2]! < 4) ? [start.x, start.y, 0, 0] : bounds;
    drawing.reset();
    if (s.surface.hasPointerCapture(event.pointerId))
        s.surface.releasePointerCapture(event.pointerId);
    if (!proposed || (!image && (proposed[2]! < 4 || proposed[3]! < 4))) {
        inst.report(say('canvas.draw-too-small'));
        return;
    }
    void place(inst, s.page, proposed);
}

// The press itself can start a short query (focus left the text). A finished gesture waits for
// it, and is only cancelled by real change.
async function place(inst: Installation, page: number, proposed: number[]) {
    for (let wait = 0; wait < 100 && !inst.ports.context(); wait++)
        await new Promise((done) => setTimeout(done, 20));
    if (inst.current()) inst.ports.create?.(page, proposed, inst.context);
    else inst.report(say('editor.changed-meanwhile'));
}
