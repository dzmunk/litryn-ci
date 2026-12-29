// How a shape's or picture's handle shows, on the page and in text alike (EDITOR_APP "Selection
// and geometry"): as in Word, Figma and Canva, nothing while it is neither chosen, pointed at nor
// focused; one thin outline and the move cursor while pointed at or focused; the outline and its
// small grips while chosen. A line shows no box: a thin stroke along it while pointed at, its end
// grips while chosen. A text frame's edge always shows, the one sign of an empty frame: it is
// never quiet. With the Text tool the handle takes a press on the object's paint (`paintHits`).
import { paintedSource } from '../../edits/geometry';
import type { CanvasObject } from '../../edits/object_change';
import type { PageLine } from '../../native_bridge';
import { inside } from './smart_press';
import type { Gestures, Installation } from './installation';
import { setAttributes, setStyle } from './svg';

/** A pixel wide at any zoom, solid. */
export function thin(element: SVGElement) {
    setAttributes(element, {
        'stroke-width': '1',
        'vector-effect': 'non-scaling-stroke',
        'stroke-dasharray': null,
    });
}

/** Whether the pointer last showed each quiet handle pointed at, and over the text that owns a
 * press there: a handle drawn again stands where it stood, under the pointer it was under. */
const pointing = new WeakMap<Element, { pointed: boolean; text: boolean }>();

/** Shows quiet `layer` as it stands: chosen (`aria-pressed`), focused, or pointed at. */
export function outlineShown(layer: SVGGElement) {
    if (!layer.hasAttribute('data-publishing-quiet')) return;
    const pointed = !!pointing.get(layer)?.pointed;
    const chosen = layer.getAttribute('aria-pressed') === 'true';
    const focused = layer.ownerDocument.activeElement === layer;
    const line = layer.querySelector('[data-line-outline]');
    const box = layer.querySelector('[data-outline]');
    const reach = layer.getAttribute('data-reach');
    if (line)
        setAttributes(line, { 'stroke-opacity': pointed || (focused && !chosen) ? '1' : '0' });
    if (box)
        setAttributes(box, {
            'stroke-opacity': !line && (pointed || chosen || focused) ? '1' : '0',
        });
    for (const grip of layer.querySelectorAll('[data-grip], [data-publishing-resize]'))
        setAttributes(grip, { visibility: chosen ? 'visible' : 'hidden' });
    // Reached from the Text tool, a chosen object is pressed anywhere in its box; one not chosen
    // only on its paint, so a click on text inside an unfilled shape places the caret.
    if (reach !== null && box && !line)
        setAttributes(box, { 'pointer-events': chosen || reach === 'box' ? 'all' : 'none' });
}

/** What says of each quiet handle the Text tool drew that the text owns a press (`textOwns`). */
const owners = new WeakMap<Element, (at: PointerEvent) => boolean>();

/** Whether a press at `at`, on `layer`, is the text's under it. */
export const textOwnsAt = (layer: Element, at: Partial<PointerEvent>) =>
    !!owners.get(layer)?.(at as PointerEvent);

/** Makes `layer` quiet, its cursor `cursor`: shown by `outlineShown` as the pointer and the focus
 * come and go. With `owns`, a point where the text owns the press shows nothing and the text's
 * cursor. */
export function quietOutline(
    layer: SVGGElement,
    signal: AbortSignal,
    owns?: (at: PointerEvent) => boolean,
    cursor = 'move',
) {
    const show = (state: { pointed: boolean; text: boolean }) => {
        pointing.set(layer, state);
        setStyle(layer, { cursor: owns && state.text ? 'text' : cursor });
        outlineShown(layer);
    };
    const point = (event: Event) => {
        // Focus is no pointer: only where the pointer is may the text own a press.
        const pointed = event.type.startsWith('pointer') && event.type !== 'pointerleave';
        const text = pointed && !!owns?.(event as PointerEvent);
        show({
            pointed: (event.type === 'pointerenter' || event.type === 'pointermove') && !text,
            text,
        });
    };
    if (owns) owners.set(layer, owns);
    else owners.delete(layer);
    setAttributes(layer, { 'data-publishing-quiet': '' });
    setStyle(layer, { 'outline-style': 'none' });
    show(pointing.get(layer) ?? { pointed: false, text: false });
    for (const type of ['pointerenter', 'pointerleave', 'focus', 'blur'])
        layer.addEventListener(type, point, { signal });
    if (owns) layer.addEventListener('pointermove', point, { signal });
    wideHits(layer, signal);
    // Drawn under a pointer that has not moved since, it shows as pointed at once drawn; drawn
    // again where the pointer no longer is, as not.
    const doc = layer.ownerDocument;
    restingPointer(doc);
    doc.defaultView?.requestAnimationFrame(() => {
        if (signal.aborted) return;
        const at = resting.get(doc);
        const under = at && doc.elementFromPoint(at.clientX, at.clientY);
        if (under && layer.contains(under))
            point({ ...at, type: 'pointermove', target: under } as unknown as PointerEvent);
        else if (pointing.get(layer)?.pointed || pointing.get(layer)?.text)
            point({ type: 'pointerleave' } as unknown as PointerEvent);
    });
}

/** Where the pointer rests over each page, for a handle drawn under it: Firefox tells such a
 * handle nothing until the pointer moves again. */
const tracked = new WeakSet<Document>();
const resting = new WeakMap<Document, { clientX: number; clientY: number; altKey: boolean }>();
function restingPointer(doc: Document) {
    if (tracked.has(doc)) return;
    tracked.add(doc);
    const keep = ({ clientX, clientY, altKey }: PointerEvent) =>
        void resting.set(doc, { clientX, clientY, altKey });
    for (const type of ['pointermove', 'pointerdown'] as const)
        doc.addEventListener(type, keep, { capture: true, passive: true });
    // Out of the page, the pointer rests nowhere on it.
    doc.addEventListener('pointerout', (event) => event.relatedTarget || resting.delete(doc), {
        capture: true,
        passive: true,
    });
}

const GEOMETRY: Record<string, readonly string[]> = {
    path: ['d'],
    rect: ['x', 'y', 'width', 'height', 'rx', 'ry'],
    circle: ['cx', 'cy', 'r'],
    ellipse: ['cx', 'cy', 'rx', 'ry'],
    line: ['x1', 'y1', 'x2', 'y2'],
    polyline: ['points'],
    polygon: ['points'],
};

/** One element a hit is drawn as: its name and its attributes. */
type Drawn = { name: string; attributes: Record<string, string | null> };

/** Where the paint of `roots` and all they hold takes a press, drawn into `layer`, which is on its
 * page, as its elements `key` 0, 1 and on, asked for now: the fill where it paints one, else the
 * stroke and four pixels either side of it at any zoom where no text is inked (`textOwns`), and
 * what shows of a picture; each within the clips that cut it. Null where it paints what has no
 * outline to follow (text), pressed anywhere in its box. */
export function paintHits(
    inst: Installation,
    layer: SVGGElement,
    roots: Iterable<Element> | null,
    key = 'paint/',
) {
    const view = layer.ownerDocument.defaultView!;
    const toLayer = layer.getScreenCTM()?.inverse();
    if (!toLayer || !roots) return null;
    const hits: Drawn[][] = [];
    for (const root of roots)
        for (const painted of [root, ...root.querySelectorAll('*')]) {
            if (painted.closest('clipPath, mask, defs, pattern, marker')) continue;
            // A picture is pressed where it shows: its own viewport, which clips it.
            if (painted !== root && painted.parentElement?.closest('svg[data-image]')) continue;
            if (painted instanceof view.SVGGElement) continue;
            const picture = painted.matches('svg[data-image]');
            const names = picture ? GEOMETRY.rect : GEOMETRY[painted.localName];
            const ctm = (
                (picture ? painted.parentElement : painted) as SVGGraphicsElement | null
            )?.getScreenCTM?.();
            if (!names || !ctm) return null;
            const style = view.getComputedStyle(painted);
            const filled = picture || style.fill !== 'none';
            // An unfilled outline is pressed four pixels either side; a fill is pressed itself.
            for (const wide of filled ? [false] : [false, true]) {
                const attributes: Drawn['attributes'] = {};
                for (const name of names) attributes[name] = painted.getAttribute(name);
                Object.assign(attributes, {
                    fill: !wide && filled ? 'transparent' : 'none',
                    stroke: !picture && (wide || style.stroke !== 'none') ? 'transparent' : 'none',
                    'data-hit': wide ? 'wide' : '',
                });
                // A wide one's width is the zoom's (`wideHits`), where the page has one.
                if (!wide || !Math.hypot(ctm.a, ctm.b))
                    attributes['stroke-width'] = painted.getAttribute('stroke-width') ?? '0';
                const name = picture ? 'rect' : painted.localName;
                hits.push(clipped(toLayer, painted, ctm, { name, attributes }));
            }
        }
    if (!hits.length) return null;
    return hits.map((drawn, i) => drawHit(inst, layer, `${key}${i}`, drawn));
}

const matrix = (m: DOMMatrix) => `matrix(${m.a} ${m.b} ${m.c} ${m.d} ${m.e} ${m.f})`;

/** `hit`, painted by `painted` whose paint stands at `ctm`, placed in the layer `toLayer` maps to:
 * within a group cut by each clip that cuts `painted` on its page, in the clip's own space; the
 * outermost first. */
function clipped(toLayer: DOMMatrix, painted: Element, ctm: DOMMatrix, hit: Drawn) {
    const drawn = [hit];
    let inner = ctm;
    for (let at = painted.parentElement; at && !at.matches('svg.page'); at = at.parentElement) {
        const clip = at.getAttribute('clip-path');
        const space = clip ? (at as Element as SVGGraphicsElement).getScreenCTM?.() : null;
        if (!clip || !space) continue;
        drawn[0]!.attributes.transform = matrix(space.inverse().multiply(inner));
        drawn.unshift({ name: 'g', attributes: { 'clip-path': clip } });
        inner = space;
    }
    drawn[0]!.attributes.transform = matrix(toLayer.multiply(inner));
    return drawn;
}

/** Asks for a hit's elements, each inside the one before, the first `layer`'s element `key`. */
function drawHit(inst: Installation, layer: SVGGElement, key: string, drawn: Drawn[]) {
    let parent: Element = layer;
    const elements = drawn.map(({ name, attributes }, i) => {
        const element = inst.take(parent, i ? 'in' : key, name as 'path');
        setAttributes(element, attributes);
        return (parent = element);
    });
    return elements[0]!;
}

/** Sizes `layer`'s wide hits, the strokes that take a press four pixels either side of a line,
 * for the page's zoom now and at each change of the view. Browsers do not all hit-test a
 * non-scaling stroke, so the width is the zoom's own. */
function wideHits(layer: SVGGElement, signal: AbortSignal) {
    const size = () => {
        for (const hit of layer.querySelectorAll<SVGGraphicsElement>('[data-hit="wide"]')) {
            const m = hit.getScreenCTM();
            const scale = m ? Math.hypot(m.a, m.b) : 0;
            if (scale) setAttributes(hit, { 'stroke-width': String(8 / scale) });
        }
    };
    size();
    const view = layer.ownerDocument.defaultView;
    for (const type of ['resize', 'litryn-view']) view?.addEventListener(type, size, { signal });
}

/** A line's parts in place of a box (`rect`, never pressed then), asked for just after it: its
 * run, pressed four pixels either side of it, and the thin stroke along it that shows it pointed
 * at. Their `d` is the drawer's. */
export function lineParts(inst: Installation, layer: SVGGElement, rect: SVGRectElement) {
    // Under the grips, which take a press on the line's ends before its run does.
    const hit = inst.take(layer, 'line-hit', 'path'),
        along = inst.take(layer, 'line-along', 'path');
    setAttributes(rect, { 'pointer-events': 'none' });
    setAttributes(hit, { fill: 'none', stroke: 'transparent', 'data-hit': 'wide' });
    thin(along);
    setAttributes(along, {
        fill: 'none',
        stroke: 'currentColor',
        'pointer-events': 'none',
        'data-line-outline': '',
    });
    return [hit, along];
}

/** Whether a text frame painted above `paint` on page `index` holds client point (x, y): there a
 * press is the text's, as the Text tool's smart_press.ts decides. */
function framesAbove(inst: Installation, index: number, paint: number, x: number, y: number) {
    const toPage = inst.pages[index]?.getScreenCTM()?.inverse();
    if (!toPage) return false;
    const at = new DOMPoint(x, y).matrixTransform(toPage);
    return inst.context.graph.frames.some(
        (f) => f.page === index && f.paint > paint && inside(inst, f, at.x, at.y),
    );
}

/** The paint of story `story`'s own frames on page `index`: its objects in text are painted with
 * them. Null where none stands there. */
export function storyPaint(inst: Installation, index: number, story: string) {
    const { graph } = inst.context;
    const owner = graph.stories.findIndex((s) => s.id === story);
    const own = graph.frames.filter((f) => f.page === index && f.story === owner);
    return own.length ? Math.max(...own.map((f) => f.paint)) : null;
}

/** Whether the page's text is inked at client point (x, y) on page `index`: on a run of glyphs
 * along one baseline (`litrynPageLines`, page inches), from its tallest glyph's height above the
 * baseline to a third of it below. The runs are read once per installation and page, once the
 * page holds the paint of its publication (it may come a moment after the handles). */
const inkRuns = new WeakMap<Installation, Map<number, PageLine[]>>();
function textInked(inst: Installation, index: number, x: number, y: number) {
    const view = inst.context.root.defaultView;
    const publication = view?.litrynPreview?.publication;
    const toPage = inst.pages[index]?.getScreenCTM()?.inverse();
    if (!view || !publication || !toPage) return false;
    let pages = inkRuns.get(inst);
    if (!pages) inkRuns.set(inst, (pages = new Map()));
    const lines = pages.get(index) ?? view.litrynPageLines?.(publication, index);
    if (lines) pages.set(index, lines);
    const at = new DOMPoint(x, y).matrixTransform(toPage);
    return (lines ?? []).some(
        ([start, end, baseline, tall]) =>
            at.x >= start && at.x <= end && at.y >= baseline - tall && at.y <= baseline + tall / 3,
    );
}

/** From the Text tool, whether a press or the pointer at `event` is the text's: the reaching
 * handle `layer` not chosen, of an object painted at `paint` on page `index`, without Alt, under
 * a text frame painted above it, or in the pixels about its outline where text is inked: text wins
 * wherever it stands under the pointer, the object only on its own paint. */
export function textOwns(
    inst: Installation,
    index: number,
    layer: SVGGElement,
    paint: number | null,
) {
    return (event: PointerEvent) => {
        if (
            layer.dataset.reach === undefined ||
            event.altKey ||
            layer.getAttribute('aria-pressed') === 'true'
        )
            return false;
        const { clientX: x, clientY: y } = event;
        if (paint !== null && framesAbove(inst, index, paint, x, y)) return true;
        // Entering the handle, the event names the handle itself: what is under the pointer
        // there says which of its parts it is on.
        const target =
            event.target === layer ? layer.ownerDocument.elementFromPoint(x, y) : event.target;
        const wide = (target as Element | null)?.closest?.('[data-hit="wide"]');
        return !!wide && layer.contains(wide) && textInked(inst, index, x, y);
    };
}

/** What the page paints of a shape or a picture, or null where it names none (a frame). */
export function paintOf(inst: Installation, object: CanvasObject) {
    const { graph } = inst.context;
    const shape = 'shape' in object;
    if (!shape && !('digest' in object)) return null;
    const source = shape
        ? paintedSource(graph, 'graphic', graph.graphics.indexOf(object))
        : paintedSource(graph, 'image', graph.images.indexOf(object));
    const mark = shape ? `[data-graphic^="1 ${source} "]` : `svg[data-image^="1 ${source} "]`;
    return source === null ? null : inst.pages[object.page]!.querySelectorAll(mark);
}

/** With `reach` (the Text tool's), the paint of a page shape or picture with quiet handle `layer`,
 * on its page, as the place that takes a press: asked for before the handle's box. */
export function reachPaint(
    inst: Installation,
    object: CanvasObject,
    layer: SVGGElement,
    reach: boolean,
) {
    const line = 'shape' in object && object.shape === 'line';
    const hits = reach && !line && paintHits(inst, layer, paintOf(inst, object));
    setAttributes(layer, { 'data-reach': !reach ? null : hits || line ? 'paint' : 'box' });
}

/** A page shape's or picture's quiet handle `layer`, on its page, its box `rect` just drawn: a
 * line's parts in place of its box. The line's paths and what says a press is the text's. */
export function pageReach(
    inst: Installation,
    object: CanvasObject,
    layer: SVGGElement,
    rect: SVGRectElement,
    reach: boolean,
) {
    const line = 'shape' in object && object.shape === 'line';
    const lines = line ? lineParts(inst, layer, rect) : [];
    setAttributes(rect, { 'data-outline': '' });
    const owns = textOwns(inst, object.page, layer, object.paint);
    quietOutline(layer, inst.signal, reach ? owns : undefined);
    return { lines, owns };
}

/** Follows the object in text chosen, for the installation's life: its handle among `layers`
 * drawn chosen, the others not. The handle focused before a change (`gestures.focusFree`) takes
 * the keyboard again once the page is drawn anew. */
export function followChosen(
    inst: Installation,
    layers: Map<string, SVGGElement>,
    gestures?: Gestures,
) {
    const mark = (key: string) => {
        for (const [k, layer] of layers) {
            setAttributes(layer, { 'aria-pressed': String(k === key) });
            outlineShown(layer);
        }
    };
    if (inst.ports.chosenInText) inst.ports.chosenInText(inst.signal, mark);
    else mark('');
    const layer = gestures?.focusFree && layers.get(gestures.focusFree);
    const host = inst.context.root.defaultView?.frameElement;
    if (!layer || !host || host.ownerDocument.activeElement !== host) return;
    layer.focus({ preventScroll: true });
    delete gestures!.focusFree;
}
