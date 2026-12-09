// The select tool's handles over objects standing free in text (`anchor: free`, EDITOR_APP
// "Objects in text"): native paint names each one by its story and its index among the story's
// figures, and a drag of its box moves it (its `x` and `y`), of its corner, where its options
// size it, resizes it (its width and height, a line's run), by exact sixty-fourths of an inch. The
// session finds the object again in the current publication and writes only those values. A
// resize never turns the box over: its far corner stays a sixty-fourth of an inch past its near
// one, where a level line's zero extent stays zero.
import { say, shown } from '../../messages/say';
import type { Installation } from './installation';
import { focusStroke, pagePoint, setAttributes } from './svg';

type Box = { x: number; y: number; width: number; height: number };
type Drag = { pointer: number; x: number; y: number; dx: number; dy: number; resize: boolean };
type Handle = {
    inst: Installation;
    page: SVGSVGElement;
    story: string;
    figure: number;
    layer: SVGGElement;
    box: Box;
    corner: SVGRectElement | null;
    draw(dx?: number, dy?: number, resize?: boolean): void;
    drag: Drag | null;
};

/** A handle over each free object painted on the installation's pages. */
export function installFreeHandles(inst: Installation) {
    for (const page of inst.pages)
        for (const shape of page.querySelectorAll<SVGGElement>('g[data-object][data-free]')) {
            const named = /^(.+) ([0-9]+)$/.exec(shape.getAttribute('data-object') ?? '');
            const sized = shape.getAttribute('data-free') === 'size';
            const box = paintedBox(page, shape);
            if (named && box) bind(freeHandle(inst, page, named[1]!, Number(named[2]), box, sized));
        }
}

// The shape's painted extent in the page's inches.
function paintedBox(page: SVGSVGElement, shape: SVGGElement): Box | null {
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

// Its box and corner, drawn moved or resized by (dx, dy) sixty-fourths while a drag runs.
function freeHandle(
    inst: Installation,
    page: SVGSVGElement,
    story: string,
    figure: number,
    box: Box,
    sized: boolean,
): Handle {
    const layer = inst.svg('g'),
        rect = inst.svg('rect'),
        corner = sized ? inst.svg('rect') : null;
    layer.dataset.publishingFree = `${story} ${figure}`;
    setAttributes(layer, {
        role: 'button',
        tabindex: '0',
        'aria-label': sized
            ? 'Object in text. Drag to move; drag its corner to resize.'
            : 'Object in text. Drag to move.',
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
    layer.append(rect);
    if (corner) {
        setAttributes(corner, {
            width: '.1',
            height: '.1',
            fill: '#fff',
            'stroke-width': '.015625',
        });
        corner.dataset.publishingResize = `${story} ${figure}`;
        corner.style.cursor = 'nwse-resize';
        layer.append(corner);
    }
    page.append(layer);
    inst.add(layer);
    const draw = (dx = 0, dy = 0, resize = false) => {
        const x = box.x + (resize ? 0 : dx / 64),
            y = box.y + (resize ? 0 : dy / 64),
            width = Math.max(box.width + (resize ? dx / 64 : 0), 0),
            height = Math.max(box.height + (resize ? dy / 64 : 0), 0);
        setAttributes(rect, { x, y, width, height });
        if (corner) setAttributes(corner, { x: x + width - 0.05, y: y + height - 0.05 });
    };
    draw();
    return { inst, page, story, figure, layer, box, corner, draw, drag: null };
}

function bind(h: Handle) {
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
    if (!h.inst.current()) {
        h.inst.report(say('editor.still-updating'));
        return;
    }
    try {
        const p = pagePoint(h.page, event);
        const resize = h.corner !== null && event.target === h.corner;
        h.drag = { pointer: event.pointerId, x: p.x, y: p.y, dx: 0, dy: 0, resize };
        h.layer.setPointerCapture(event.pointerId);
        h.layer.focus({ preventScroll: true });
    } catch (error) {
        h.drag = null;
        h.inst.report(shown(error));
    }
}

// The most a resize may take from an extent, in sixty-fourths (zero or less): all of it but a
// sixty-fourth, none of a zero extent.
const least = (extent: number) => Math.min(0, 1 - Math.round(extent * 64));

function move(h: Handle, event: PointerEvent) {
    const drag = h.drag;
    if (!drag || drag.pointer !== event.pointerId) return;
    event.preventDefault();
    const p = pagePoint(h.page, event);
    drag.dx = Math.round((p.x - drag.x) * 64);
    drag.dy = Math.round((p.y - drag.y) * 64);
    if (drag.resize) {
        drag.dx = Math.max(drag.dx, least(h.box.width));
        drag.dy = Math.max(drag.dy, least(h.box.height));
    }
    h.draw(drag.dx, drag.dy, drag.resize);
}

// A release puts the box back where the shape stands, and sends the drag's whole displacement,
// once: the next publication draws the shape and its box where they move to.
function finish(h: Handle, event: PointerEvent) {
    const drag = h.drag;
    if (!drag || drag.pointer !== event.pointerId) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    h.drag = null;
    h.draw();
    if (h.layer.hasPointerCapture(event.pointerId)) h.layer.releasePointerCapture(event.pointerId);
    const { dx, dy, resize } = drag;
    if (!dx && !dy) return;
    const { inst, story, figure } = h;
    if (!inst.kept()) {
        inst.report(say('canvas.select-again'));
        return;
    }
    inst.report('');
    void inst.ports.change({ kind: 'free-move', story, figure, dx, dy, resize }, inst.context);
}
