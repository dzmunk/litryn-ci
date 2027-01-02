// The Text tool's own reach to objects (EDITOR_APP "One tool for text and objects"): a press on
// a shape or picture painted above the text there chooses it, as Word, Canva and Figma do; a
// press in a text frame's area over a shape painted beneath it stays the text's, so a click
// between lines never takes the caret away; Alt with the press reaches the shape behind. Escape
// in a frame's text chooses that frame; Enter or a double click on it goes back into its text
// (object_gestures.ts).
import type { CanvasObject } from '../../edits/object_change';
import { objectKey, toLocal, worldOf } from '../../edits/geometry';
import { paintedImage } from './painted';
import type { SignedInches } from '../../protocol';
import type { Gestures, Installation } from './installation';

const REACHED = '[data-publishing-free], [data-publishing-in-text], [data-publishing-object]';
type Placed = { node: number | null; lengths: (SignedInches | null)[] };
/** The pages shown and the graph read of them. */
type Shown = Pick<Installation, 'context' | 'pages' | 'ports'>;
const inches = (q: SignedInches | null) =>
    q ? ((q.negative ? -1 : 1) * Number(q.numerator)) / Number(q.denominator) : 0;

/** Whether page point (x, y) is inside `o`'s written box, under its matrix. */
export function inside(inst: Shown, o: Placed, x: number, y: number) {
    const [bx, by, bw, bh] = o.lengths.slice(0, 4).map(inches);
    const at = toLocal(worldOf(inst.context.graph, o.node), x, y);
    const [left, right] = [bx!, bx! + bw!].sort((a, b) => a - b);
    const [top, bottom] = [by!, by! + bh!].sort((a, b) => a - b);
    return at.x >= left! && at.x <= right! && at.y >= top! && at.y <= bottom!;
}

/** Whether a graphic's painted `element` covers client point (x, y): its fill where it paints
 * one, its stroke where it paints one, within a few pixels of it. The page's paint takes no
 * pointer, so its geometry answers, not a hit test. */
function covers(element: Element, x: number, y: number) {
    const view = element.ownerDocument.defaultView!;
    if (!(element instanceof view.SVGGeometryElement)) return false;
    const toLocal = element.getScreenCTM()?.inverse();
    if (!toLocal) return false;
    const style = view.getComputedStyle(element);
    const local = (dx: number, dy: number) => new DOMPoint(x + dx, y + dy).matrixTransform(toLocal);
    if (style.fill !== 'none' && element.isPointInFill(local(0, 0))) return true;
    if (style.stroke === 'none') return false;
    const near = [
        [0, 0],
        [-3, 0],
        [3, 0],
        [0, -3],
        [0, 3],
    ] as const;
    return near.some(([dx, dy]) => element.isPointInStroke(local(dx, dy)));
}

/** Whether no clip round `element`, up to its page, hides client point (x, y): a group's
 * `clip:` is painted as a clip path on its layer. */
function unclipped(element: Element, page: SVGSVGElement, x: number, y: number) {
    const view = page.ownerDocument.defaultView!;
    for (let e: Element | null = element; e && e !== page; e = e.parentElement) {
        const id = /url\(["']?#([^"')]+)/.exec(e.getAttribute('clip-path') ?? '')?.[1];
        if (!id || !(e instanceof view.SVGGraphicsElement)) continue;
        const clip = page.ownerDocument.getElementById(id);
        const toLocal = e.getScreenCTM()?.inverse();
        if (!clip || !toLocal) continue;
        const p = new DOMPoint(x, y).matrixTransform(toLocal);
        const shapes = [...clip.children].filter((c) => c instanceof view.SVGGeometryElement);
        if (!shapes.some((c) => (c as SVGGeometryElement).isPointInFill(p))) return false;
    }
    return true;
}

/** Whether what shows of an image, its painted window under its matrix, holds client (x, y). */
function showsAt(
    inst: Shown,
    page: SVGSVGElement,
    image: CanvasObject,
    source: number,
    x: number,
    y: number,
) {
    const visible = paintedImage(page, source)?.visible;
    const toPage = page.getScreenCTM()?.inverse();
    if (!visible || !toPage) return false;
    const [left, top, right, bottom] = visible.map((q) => Number(q) / 4294967296);
    const p = new DOMPoint(x, y).matrixTransform(toPage);
    const at = toLocal(worldOf(inst.context.graph, image.node), p.x, p.y);
    return at.x >= left! && at.x <= right! && at.y >= top! && at.y <= bottom!;
}

/** The page objects on page `index` whose paint covers client point (x, y), topmost first. An
 * object written in text is chosen through its text; a hidden or locked layer's not at all. */
function paintedAt(inst: Shown, index: number, x: number, y: number) {
    const { graph } = inst.context;
    const page = inst.pages[index]!;
    const found: CanvasObject[] = [];
    for (const layer of graph.layers) {
        if (layer.page !== index || layer.object === null || layer.source === null) continue;
        const object =
            layer.kind === 'graphic'
                ? graph.graphics[layer.object]
                : layer.kind === 'image'
                  ? graph.images[layer.object]
                  : undefined;
        if (!object || object.page !== index) continue;
        const key = objectKey(object);
        if (inst.context.inText?.has(key) || inst.ports.layerBlocked?.(key)) continue;
        const painted = [
            ...page.querySelectorAll(
                layer.kind === 'image'
                    ? `svg[data-image^="1 ${layer.source} "]`
                    : `[data-graphic^="1 ${layer.source} "]`,
            ),
        ].filter((e) => unclipped(e, page, x, y));
        const hit =
            layer.kind === 'image'
                ? painted.length > 0 && showsAt(inst, page, object, layer.source, x, y)
                : painted.some((e) => covers(e, x, y));
        if (hit) found.push(object);
    }
    return found.sort((a, b) => b.paint - a.paint);
}

/** What a press at client point (x, y) chooses: the object, or null for the text's own route. */
export function objectAt(inst: Shown, x: number, y: number, behind: boolean) {
    const svg = inst.context.root.elementFromPoint(x, y)?.closest('svg.page');
    const index = svg ? inst.pages.indexOf(svg as SVGSVGElement) : -1;
    if (index < 0) return null;
    const object = paintedAt(inst, index, x, y)[0];
    if (!object || behind) return object ?? null;
    const toPage = inst.pages[index]!.getScreenCTM()?.inverse();
    if (!toPage) return null;
    const at = new DOMPoint(x, y).matrixTransform(toPage);
    // A text frame painted above it here: the press is the text's.
    const over = inst.context.graph.frames.some(
        (frame) =>
            frame.page === index && frame.paint > object.paint && inside(inst, frame, at.x, at.y),
    );
    return over ? null : object;
}

/** The authored frame holding the caret, as the page reports it, or null. */
function caretFrame(inst: Installation) {
    const { graph, root } = inst.context;
    const preview = root.defaultView?.litrynPreview;
    const state = preview?.selectionState();
    if (!state?.story) return null;
    const page = state.focusPage;
    return (
        graph.frames.find(
            (frame) =>
                !frame.generated &&
                graph.stories[frame.story]?.id === state.story &&
                (page === null || frame.page === page),
        ) ?? null
    );
}

/** What chooses an object from the Text tool: whether it did, a promise of it while typed text
 * lands; `gestures` keeps the choice and the keyboard for the Select tool's handles. */
function chooser(inst: Installation, gestures: Gestures) {
    return (object: CanvasObject) => {
        if (!inst.ports.pick) return false;
        // The Select tool's handles are drawn as the choice is taken: they show it chosen.
        const before = [gestures.selected, gestures.focusFrame] as const;
        const key = (gestures.selected = gestures.focusFrame = objectKey(object));
        const back = () => {
            if (gestures.selected === key) [gestures.selected, gestures.focusFrame] = before;
        };
        const picked = inst.ports.pick(object);
        // Chosen once what was typed is read: the press is taken now, and given back if refused.
        if (picked instanceof Promise) void picked.then((done) => done || back());
        else if (!picked) back();
        return picked;
    };
}

/** Listens on the Text tool's pages: a press on an object chooses it, Escape chooses the frame
 * of the caret. */
export function installSmartPress(inst: Installation, gestures: Gestures) {
    const choose = chooser(inst, gestures);
    inst.context.root.addEventListener(
        'pointerdown',
        (event) => {
            if (!event.isTrusted || event.button !== 0 || event.pointerType === 'touch') return;
            if (event.shiftKey || event.ctrlKey || event.metaKey) return;
            // An object whose handle the Text tool draws takes the press itself (frame_tools.ts).
            if ((event.target as Element).closest?.(REACHED) || !inst.kept()) return;
            const object = objectAt(inst, event.clientX, event.clientY, event.altKey);
            if (!object || !choose(object)) return;
            event.preventDefault();
            event.stopImmediatePropagation();
        },
        { capture: true, signal: inst.signal },
    );
    installEscape(inst, gestures);
}

/** Escape in a frame's text chooses the frame, also on pages whose objects are not read yet. */
export function installEscape(inst: Installation, gestures: Gestures) {
    const choose = chooser(inst, gestures);
    inst.context.root.addEventListener(
        'keydown',
        (event) => {
            if (!event.isTrusted || event.key !== 'Escape' || event.isComposing) return;
            if (event.keyCode === 229 || event.altKey || event.ctrlKey || event.metaKey) return;
            const frame = caretFrame(inst);
            // The page drops its caret on Escape as before; the frame is chosen besides. Where that
            // waits for typed text, the key is taken: the text lands, and the choice takes its caret.
            if (frame && choose(frame) instanceof Promise) event.preventDefault();
        },
        { capture: true, signal: inst.signal },
    );
}

/** The page, and its index, a press fell on by its own paint: null for one on a layer the canvas
 * `drew` over it (an object's handle, an object in text, a guide). With the Text or Select tool,
 * also while a publication is on its way to the page, the object in text chosen is then chosen no
 * more, so the caret the press places takes the text back. On a page of a paginate's text it always
 * places one: Select gives way to the Text tool with nothing chosen too. */
export function pressedText(event: Event, drew: readonly Element[]) {
    const at = event.target as Element | null;
    if (!event.isTrusted || (event as PointerEvent).button !== 0 || !at) return null;
    if (drew.some((layer) => layer.contains(at))) return null;
    const page = at.closest?.('svg.page') ?? null;
    const pages = page ? [...page.ownerDocument.querySelectorAll('svg.page')] : [];
    return { page, index: pages.indexOf(page!) };
}
