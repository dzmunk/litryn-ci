// A press made while the publication is on its way to the page waits for it (installation.ts
// `Press`): the next installation's part of the same key takes it, still down or with the drag the
// pointer made and released meanwhile. The press owns its lifetime, never an installation: it is
// heard on every page drawn while it lasts, and ends when it is released, cancelled or given up
// (Escape, another tool, its wait's ten seconds) or its document is replaced.
import { ordinalKey, ordinalsOf, treeShape } from '../../edits/geometry';
import { say } from '../../messages/say';
import type {
    CanvasContext,
    Carrier,
    Gestures,
    Installation,
    ObjectPress,
    Press,
} from './installation';

/** The tool a press is made with: a press waits only for an installation of the same tool. */
export const toolOf = (context: Pick<CanvasContext, 'tool' | 'guidesOnly'>) =>
    context.guidesOnly ? 'guides' : context.tool || 'select';

/** Whether the page's text takes a press with `tool`: Select's beside its handles, the Text tool's. */
export const takesText = (tool: string) => tool === 'select' || tool === 'guides';

/** Whether another tool, `now`, ends the press `waiting`. A press in text goes on from Select to the
 * Text tool, which the press itself brings (`leaveInText`). */
export function superseded(waiting: Press, now: string) {
    if (waiting.kind === 'object') return toolOf(waiting.context) !== now;
    return waiting.tool !== now && !(takesText(waiting.tool) && takesText(now));
}

/** A new press's own lifetime, first heard on `page`. */
export const pressLife = (page: Document) => ({
    ended: new AbortController(),
    page,
    heard: new Set<Document>(),
    carrier: null,
});

const POINTER = ['pointerdown', 'pointermove', 'pointerup', 'pointercancel', 'lostpointercapture'];

/** Hears `press`'s pointer on `page` and around its frame from now on, besides wherever it was
 * heard before: each installation drawn while the press lasts follows it onto its page, so a release
 * there is heard whether or not the press is taken yet. While it waits, the way its pointer goes is
 * noted on it: a move with the button down is where the drag has gone, a release or a move with no
 * button says it came up, and a cancel leaves nothing to commit; Escape gives it up without a word.
 * Carried, each is told to its carrier (`carryPress`). */
export function followPress(gestures: Gestures, press: Press, page: Document) {
    press.page = page;
    const frame = () => press.page.defaultView?.frameElement as HTMLElement | null | undefined;
    const host = frame()?.ownerDocument;
    for (const root of [page, ...(host ? [host] : [])]) {
        if (press.heard.has(root)) continue;
        press.heard.add(root);
        const signal = press.ended.signal;
        // A page's own events are in its coordinates; those around it are mapped through the frame
        // the press is now on.
        const offset = () => {
            const f = frame();
            if (root !== host || !f) return { x: 0, y: 0 };
            const r = f.getBoundingClientRect();
            return { x: r.left + f.clientLeft, y: r.top + f.clientTop };
        };
        root.addEventListener(
            'keydown',
            (event) => {
                if ((event as KeyboardEvent).key !== 'Escape' || gestures.waiting !== press) return;
                gestures.release('', true);
                // A click that waits is done with the pointer: Escape on the object's handle, the
                // one it gave the keyboard or the one drawn again since, goes on to that handle, as
                // after the click taken (an object in text gives the text its caret back after it).
                if (press.kind === 'object' && !press.down && onHandle(press, event.target)) return;
                event.preventDefault();
                event.stopImmediatePropagation();
            },
            { capture: true, signal },
        );
        for (const type of POINTER)
            root.addEventListener(
                type,
                (event) => heard(gestures, press, event as PointerEvent, offset()),
                { capture: true, signal },
            );
    }
}

/** Whether `target` is on a handle of the object `press` was made on, on any page drawn since. */
function onHandle(press: ObjectPress, target: EventTarget | null) {
    const key = CSS.escape(press.key.replace(/^in-text\//, ''));
    const handles = ['in-text', 'free', 'object'].map(
        (kind) => `[data-publishing-${kind}="${key}"]`,
    );
    return !!(target as Element | null)?.closest?.(handles.join(','));
}

function heard(gestures: Gestures, press: Press, e: PointerEvent, o: { x: number; y: number }) {
    const { carrier } = press,
        type = e.type;
    if (!carrier && gestures.waiting !== press) return;
    if (carrier && !carrier.live()) return endPress(gestures, press);
    // Another press of its pointer, or of any but a second finger, ends a carried press where its
    // pointer went, its release unheard; the new press goes on. A second finger pressed while it is
    // down, never the primary pointer, goes to what it pressed.
    if (type === 'pointerdown')
        return carrier && (e.pointerId === press.pointer || e.isPrimary !== false)
            ? cameUp(gestures, press, carrier)
            : undefined;
    if (e.pointerId !== press.pointer) return;
    // The handle losing the pointer ends nothing.
    if (type === 'lostpointercapture') return carrier ? e.stopImmediatePropagation() : undefined;
    if (!press.down) return;
    const at = seen(e, e.clientX - o.x, e.clientY - o.y, type, e.pointerId, e.buttons);
    if (type === 'pointercancel') {
        press.down = false;
        delete press.to;
        if (!carrier) return;
        endPress(gestures, press);
        return carrier.cancel(at);
    }
    if (type === 'pointermove' && !(e.buttons & 1)) {
        press.down = false;
        return carrier ? cameUp(gestures, press, carrier) : cameUpWaiting(press);
    }
    press.to = {
        x: at.clientX,
        y: at.clientY,
        ...(e.altKey ? { alt: true } : {}),
        ...(e.shiftKey ? { shift: true } : {}),
    };
    if (type === 'pointerup') press.down = false;
    if (!carrier) return cameUpWaiting(press);
    carrier.move(at);
    if (type !== 'pointerup') return;
    endPress(gestures, press);
    carrier.end(at);
}

/** Ends a carried press where its pointer last went. */
function cameUp(gestures: Gestures, press: Press, carrier: Carrier) {
    const last = press.to ?? { x: press.x, y: press.y };
    endPress(gestures, press);
    carrier.end(seen(null, last.x, last.y, 'pointerup', press.pointer, 0));
}

/** A press in text that came up while it waits keeps where, as a place in the text. */
function cameUpWaiting(press: Press) {
    if (press.kind !== 'text' || press.down) return;
    const to = press.to ?? { x: press.x, y: press.y };
    press.released(press.page, to.x, to.y);
}

/** Ends `press`: nothing hears its pointer any more. */
export function endPress(gestures: Gestures, press: Press) {
    press.ended.abort();
    press.carrier = null;
    if (gestures.carried === press) gestures.carried = null;
}

/** Holds `event`'s press on `layer` for the next installation's start of `key`: `edge` is the grip
 * it was made on, with `keyboard` the handle it is taken by takes the keyboard, and `drawnOn` is a
 * drawing's page as it stood. */
export function waitPress(
    gestures: Gestures,
    inst: Installation,
    layer: SVGGraphicsElement,
    key: string,
    event: PointerEvent,
    {
        edge,
        keyboard = false,
        drawnOn,
    }: Pick<ObjectPress, 'edge' | 'drawnOn'> & { keyboard?: boolean } = {},
) {
    const { context } = inst;
    gestures.release();
    layer.setAttribute('aria-busy', 'true');
    const waiting: ObjectPress = {
        kind: 'object',
        key,
        shape: treeShape(context.graph),
        ordinals: ordinalsOf(context.graph, key),
        document: context.document,
        context,
        layer,
        pointer: event.pointerId,
        x: event.clientX,
        y: event.clientY,
        resize: false,
        ...(edge ? { edge } : {}),
        ...(drawnOn ? { drawnOn } : {}),
        down: true,
        keyboard,
        timer: setTimeout(() => {
            if (gestures.waiting === waiting) gestures.release(say('editor.still-updating'));
        }, 10000),
        restore() {
            layer.removeAttribute('aria-busy');
            if (layer.hasPointerCapture(waiting.pointer))
                layer.releasePointerCapture(waiting.pointer);
        },
        ...pressLife(layer.ownerDocument),
    };
    gestures.waiting = waiting;
    followPress(gestures, waiting, layer.ownerDocument);
    try {
        layer.setPointerCapture(event.pointerId);
    } catch {
        // Without capture, the watch still hears the pointer on the page and around it.
    }
}

/** Whether `element` now holds `pointer`. For a press made on another handle, a browser may refuse
 * it (Firefox does, on a new page frame and on a handle drawn anew in the same page) or take it back
 * (Chrome does, on a new page frame), which is no sign that the button came up. */
export function captured(element: Element, pointer: number) {
    try {
        element.setPointerCapture(pointer);
    } catch {
        return false;
    }
    return element.hasPointerCapture(pointer);
}

/** Carries a press taken still down, which its new handle may not hold (`captured`) and whose
 * release may have gone with the old page or handle: the next event of its pointer, on any page it
 * was followed onto or around it, says where the gesture is, before the handle hears it. A move with
 * the button down goes on with it (`move`); its release ends it there (`move`, then `end`); a move
 * with no button, or another press, ends it where the pointer last went; a cancel `cancel`s it. A
 * new installation adopts it (`waitAgain`). */
export function carryPress(gestures: Gestures, page: Document, press: Press, carrier: Carrier) {
    press.carrier = carrier;
    gestures.carried = press;
    followPress(gestures, press, page);
}

/** Carries the gesture `carrier` runs, begun on the current installation by `event`'s press on
 * `layer`, the canvas's press `key` (`carryPress`): an installation drawn anew while it runs, as a
 * read landing mid-drag draws one, takes it up from where its pointer is (`waitAgain`, then the new
 * installation's start of `key`), so no reading ends a drag. `made` is what was pressed, as a
 * waiting press holds it. */
export function carryStarted(
    gestures: Gestures,
    inst: Installation,
    layer: SVGGraphicsElement,
    key: string,
    event: PointerEvent,
    carrier: Carrier,
    made: Pick<ObjectPress, 'resize' | 'turn' | 'edge' | 'drawnOn'> = { resize: false },
) {
    const { context } = inst;
    const press: ObjectPress = {
        kind: 'object',
        key,
        shape: treeShape(context.graph),
        ordinals: ordinalsOf(context.graph, key),
        document: context.document,
        context,
        layer,
        pointer: event.pointerId,
        x: event.clientX,
        y: event.clientY,
        ...made,
        down: true,
        keyboard: true,
        timer: setTimeout(() => {}, 0),
        restore() {},
        ...pressLife(layer.ownerDocument),
    };
    carryPress(gestures, layer.ownerDocument, press, carrier);
}

/** A press on the handle `layer` of an object in text, the canvas's press `key`: the handle takes
 * the keyboard at once (the text's caret goes with it). On the current installation `begin` starts
 * its drag, carried (`carryStarted`, then `takeUp`); while a publication is on its way it waits for
 * the next installation's start of `key`. `edge` is the grip pressed. */
export function pressHandle(
    gestures: Gestures,
    inst: Installation,
    layer: SVGGraphicsElement,
    key: string,
    event: PointerEvent,
    begin: () => Carrier | null,
    edge?: ObjectPress['edge'],
) {
    event.preventDefault();
    event.stopImmediatePropagation();
    layer.focus({ preventScroll: true });
    if (!inst.kept()) return waitPress(gestures, inst, layer, key, event, { edge, keyboard: true });
    const carrier = begin();
    if (carrier)
        carryStarted(gestures, inst, layer, key, event, carrier, {
            resize: false,
            ...(edge ? { edge } : {}),
        });
}

/** The press `press` taken by a handle whose drag `carrier` has begun again from where it was
 * pressed: still down, it is carried on from where its pointer went; released, it ends there. */
export function takeUp(gestures: Gestures, layer: Element, press: ObjectPress, carrier: Carrier) {
    if (press.down) carryPress(gestures, layer.ownerDocument, press, carrier);
    if (press.to) carrier.move(pointerAt(press, press.to));
    if (!press.down) carrier.end(pointerAt(press, press.to ?? press));
}

/** A pointer event of `press`'s pointer at `to`, the keys held there, for a gesture taken up. */
const pointerAt = (press: Press, to: { x: number; y: number; alt?: boolean; shift?: boolean }) =>
    ({
        ...seen(null, to.x, to.y, 'pointermove', press.pointer, press.down ? 1 : 0),
        altKey: !!to.alt,
        shiftKey: !!to.shift,
    }) as PointerEvent;

/** The carried press of an installation that ends waits again, still down, for the next one's part
 * of its key, which takes it up from where its pointer last went; true if there was one. A press made
 * since, waiting, has replaced it. */
export function waitAgain(gestures: Gestures) {
    const press = gestures.carried;
    // A press in text is carried on whichever page is shown, by no installation.
    if (press?.kind !== 'object') return false;
    if (gestures.waiting) {
        endPress(gestures, press);
        return false;
    }
    gestures.carried = null;
    press.carrier = null;
    press.restore = () => {};
    press.timer = setTimeout(() => {
        if (gestures.waiting === press) gestures.release(say('editor.still-updating'));
    }, 10000);
    gestures.waiting = press;
    return true;
}

/** Gives the waiting `press` to the part of its key that `context`'s installation drew (its
 * `gestures.starts`): taken still down, that part carries it on; otherwise it ends here. An object
 * found by a shape the graph no longer has, or none drawn, is refused with `report`. A drawing
 * whose page cannot be proved the one it was made on is taken by the page the person sees under
 * it now, where the pointer is on that page; with none there it is said. */
export function takePress(
    gestures: Gestures,
    press: ObjectPress,
    context: CanvasContext,
    report: (message: string) => void,
) {
    gestures.waiting = null;
    clearTimeout(press.timer);
    press.restore();
    if (press.document === context.document) {
        const reshaped =
            (press.key.startsWith('#') && treeShape(context.graph) !== press.shape) ||
            (ordinalKey(press.key) && ordinalsOf(context.graph, press.key) !== press.ordinals);
        const start = reshaped ? undefined : gestures.starts.get(press.key);
        const drawing = press.key.startsWith('draw/');
        const under = !start && drawing ? pageUnder(gestures, press, context) : undefined;
        if (start) start(adopted(press, context));
        else if (under) {
            delete press.drawnOn;
            under(adopted(press, context));
        } else report(say(drawing ? 'canvas.draw-again' : 'canvas.select-again'));
    }
    if (!press.carrier) endPress(gestures, press);
}

/** `press` as the installation of `context` takes it: its gesture then (ObjectPress `context`). */
const adopted = (press: ObjectPress, context: CanvasContext) =>
    Object.assign(press, {
        context,
        shape: treeShape(context.graph),
        ordinals: ordinalsOf(context.graph, press.key),
    });

/** The drawing surface of the page under `press` on `context`'s pages, if one takes it. */
function pageUnder(gestures: Gestures, press: ObjectPress, context: CanvasContext) {
    const page = context.root.elementFromPoint(press.x, press.y)?.closest('svg.page');
    const at = [...context.root.querySelectorAll('svg.page')].indexOf(page as SVGSVGElement);
    const key = at < 0 ? undefined : context.graph.pages[at]?.id;
    return key ? gestures.starts.get(`draw/${key}`) : undefined;
}

/** A pointer event as the page sees it: at `x`, `y` in its coordinates. */
const seen = (
    e: PointerEvent | null,
    x: number,
    y: number,
    type: string,
    pointerId: number,
    buttons: number,
) =>
    ({
        type,
        pointerId,
        buttons,
        clientX: x,
        clientY: y,
        altKey: e?.altKey ?? false,
        shiftKey: e?.shiftKey ?? false,
        isTrusted: e?.isTrusted ?? true,
        target: e?.target ?? null,
        preventDefault: () => e?.preventDefault(),
        stopImmediatePropagation: () => e?.stopImmediatePropagation(),
    }) as unknown as PointerEvent;
