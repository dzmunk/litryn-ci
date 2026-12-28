// The handles over objects written in text that do not stand free (in their line, above, at the
// top or bottom, or in a margin; EDITOR_APP "Objects in text"), the Select tool's and the Text
// tool's: a box over each one's paint, shown as quiet_handle.ts says, which a click selects and a
// drag carries to another place in the text, as Word moves a picture in line. While it is dragged
// the object's paint follows the pointer and the drop caret shows the text position under it (the
// page's `dropAt`, which leaves the caret and the selection as they are); the release sends that
// position, a collapsed edit target of the shown publication, and the session moves the object's
// call there, its anchor kept, one Undo step. One a call made or another file of the book writes
// (`data-made`) is chosen alone, as a figure is: nothing on the page moves it.
import { say } from '../../messages/say';
import { dragPaint, paintMatrices } from './drag_paint';
import { objectKeys } from './in_text_keys';
import type { Carrier, Gestures, Installation } from './installation';
import { paintedObjects } from './near_pages';
import { followChosen, paintHits, quietOutline, storyPaint, textOwns, thin } from './quiet_handle';
import { paintedBox, setAttributes, setStyle } from './svg';
import { captured } from './pointer';
import { pressHandle, takeUp } from './waiting_press';
import { placesOf } from './page_places';

type Drag = { pointer: number; x: number; y: number; target: string[] | null; moved: boolean };

/** A handle over each object in text painted on the pages drawn over (near_pages.ts) that stands
 * in its text; with `reach`, the Text tool's, pressed on the object's paint alone until it is
 * chosen. `gestures` holds the handle to focus again and the drag under way. */
export function installInTextHandles(inst: Installation, gestures: Gestures, reach = false) {
    const layers = new Map<string, SVGGElement>();
    for (const [page, shape] of paintedObjects(inst, 'g[data-object]:not([data-free])')) {
        const key = shape.getAttribute('data-object') ?? '';
        const named = /^(.+) ([0-9]+)$/.exec(key);
        const box = paintedBox(page, shape);
        // A figure's click in the Text tool shows its anchor and alignment (structure.ts).
        if (reach && shape.hasAttribute('data-figure')) continue;
        if (!named || !box) continue;
        layers.set(key, handle(inst, gestures, page, named[1]!, shape, box, reach));
    }
    followChosen(inst, layers, gestures);
}

type Box = { x: number; y: number; width: number; height: number };
type Held = {
    page: SVGSVGElement;
    layer: SVGGElement;
    key: string;
    owns: (event: PointerEvent) => boolean;
    /** What its paint is. */
    shape: SVGGElement;
};

function handle(
    inst: Installation,
    gestures: Gestures,
    page: SVGSVGElement,
    story: string,
    shape: SVGGElement,
    box: Box,
    reach: boolean,
) {
    const key = shape.getAttribute('data-object')!;
    const layer = inst.take(page, `in-text/${key}`, 'g');
    const made = shape.hasAttribute('data-made');
    const fixed = made || shape.hasAttribute('data-figure');
    const figure = Number(key.slice(story.length + 1));
    setAttributes(layer, {
        'data-publishing-in-text': key,
        role: 'button',
        tabindex: '0',
        'aria-label': made
            ? 'Object a command or another file makes. Select it to see which.'
            : fixed
              ? 'Figure'
              : 'Object in text. Drag to move it to another place in the text.',
        color: '#2254a2',
    });
    setStyle(layer, { 'touch-action': 'none' });
    objectKeys(inst, layer, key);
    const hits = reach ? paintHits(inst, layer, [shape]) : null;
    setAttributes(layer, { 'data-reach': !reach ? null : hits ? 'paint' : 'box' });
    const rect = inst.take(layer, 'box', 'rect');
    setAttributes(rect, {
        ...box,
        fill: 'transparent',
        stroke: 'currentColor',
        'data-outline': '',
    });
    thin(rect);
    const index = inst.pages.indexOf(page);
    const owns = textOwns(inst, index, layer, storyPaint(inst, index, story));
    quietOutline(layer, inst.signal, reach ? owns : undefined, fixed ? 'pointer' : 'move');
    layer.addEventListener(
        'click',
        (event) => {
            // Select owns this press. The text tool's figure click would move focus to Source.
            event.stopPropagation();
            if (fixed && inst.kept()) inst.ports.selectInText?.(key);
        },
        { signal: inst.signal },
    );
    if (fixed) return figurePress(inst, layer, owns);
    const send = (target: string[]) =>
        inst.ports.change({ kind: 'text-object-move', story, figure, target }, inst.context);
    const held = { page, layer, key, owns, shape };
    follow(inst, gestures, held, carry(inst, page, shape, rect, box), send);
    return layer;
}

// A figure's press focuses its handle; its click chooses it.
function figurePress(inst: Installation, layer: SVGGElement, owns: (at: PointerEvent) => boolean) {
    layer.addEventListener(
        'pointerdown',
        (event) => {
            if (!event.isTrusted || event.button !== 0) return;
            if (owns(event)) return inst.ports.leaveInText?.();
            event.preventDefault();
            event.stopImmediatePropagation();
            if (inst.kept()) layer.focus({ preventScroll: true });
        },
        { capture: true, signal: inst.signal },
    );
    return layer;
}

// What moves the box and the object's own paint by the pointer's travel (dx, dy); the paint stays
// where a release that `kept` it left it until the page is drawn anew, and goes back at once
// where nothing is sent.
function carry(
    inst: Installation,
    page: SVGSVGElement,
    shape: SVGGElement,
    rect: SVGRectElement,
    box: Box,
) {
    let paint: ReturnType<typeof dragPaint> | null = null;
    inst.signal.addEventListener('abort', () => paint?.(), { once: true });
    return (dx = 0, dy = 0, kept = false) => {
        if (kept) return;
        setAttributes(rect, { x: box.x + dx, y: box.y + dy });
        if (!dx && !dy) return paint?.();
        paint ??= dragPaint(page, shape, box, true);
        paint({ ...box, x: box.x + dx, y: box.y + dy });
    };
}

// The page's drop caret: what answers a point with the text position under it, drawing the caret
// there (a point of null clears it).
function dropCaret(inst: Installation) {
    const p = inst.context.root.defaultView?.litrynPreview;
    return p?.dropAt ? { at: p.dropAt, token: p.publication } : null;
}

// A drag of the handle's layer: `place` moves its box by the pointer's travel, and a release on
// text gives `send` the position the drop caret showed. The drag is the canvas's carried press
// (waiting_press.ts `pressHandle`), so a page drawn anew while it runs takes it up where its pointer
// is; a press made while a publication is on its way waits for it, as a free object's does.
function follow(
    inst: Installation,
    gestures: Gestures,
    held: Held,
    place: (dx?: number, dy?: number, kept?: boolean) => void,
    send: (target: string[]) => unknown,
) {
    const { layer, key, owns, page, shape } = held;
    const name = `in-text/${key}`;
    const d = inTextDrag(inst, gestures, held, place, send);
    gestures.starts.set(name, (press) => {
        d.begin(press.pointer, { clientX: press.x, clientY: press.y }, press.keyboard);
        takeUp(gestures, layer, press, d.carrier);
    });
    layer.addEventListener(
        'pointerdown',
        (event) => {
            if (owns(event)) return inst.ports.leaveInText?.();
            if (!event.isTrusted || event.button !== 0) return;
            // What its drag reads of the page's layout it reads now, before anything is drawn.
            placesOf(gestures).press(inst, page, event);
            paintMatrices(page, shape, true);
            const started = () => (d.begin(event.pointerId, event, false), d.carrier);
            pressHandle(gestures, inst, layer, name, event, started);
        },
        { capture: true, signal: inst.signal },
    );
}

// The drag itself: `begin` starts it from a press, the press choosing the object, and `carrier`
// moves it with the pointer, ends it at the release and gives it up on a cancel.
function inTextDrag(
    inst: Installation,
    gestures: Gestures,
    { page, layer, key }: Held,
    place: (dx?: number, dy?: number, kept?: boolean) => void,
    send: (target: string[]) => unknown,
) {
    let drag: Drag | null = null;
    const end = (kept = false) => {
        if (drag) gestures.drawing = false;
        drag = null;
        place(0, 0, kept);
        const p = dropCaret(inst);
        p?.at(p.token, null, null);
    };
    const carrier: Carrier = {
        live: () => !!drag,
        move(event) {
            if (!drag || drag.pointer !== event.pointerId) return;
            event.preventDefault();
            const p = placesOf(gestures).point(inst, page, event);
            const dx = p.x - drag.x,
                dy = p.y - drag.y;
            // A drag starts once the pointer leaves the object's own box by a sixteenth of an inch.
            if (!drag.moved && Math.hypot(dx, dy) < 1 / 16) return;
            drag.moved = true;
            place(dx, dy);
            const at = dropCaret(inst);
            drag.target = at ? at.at(at.token, event.clientX, event.clientY) : null;
        },
        end(event) {
            const d = drag;
            if (!d || d.pointer !== event.pointerId) return;
            event.preventDefault();
            end(d.moved && !!d.target && inst.kept());
            if (layer.hasPointerCapture(event.pointerId))
                layer.releasePointerCapture(event.pointerId);
            if (d.moved) release(inst, d.target, send);
        },
        cancel: () => end(),
    };
    const begin = (pointer: number, at: { clientX: number; clientY: number }, keyboard = true) => {
        const p = placesOf(gestures).point(inst, page, at);
        drag = { pointer, x: p.x, y: p.y, target: null, moved: false };
        gestures.drawing = true;
        captured(layer, pointer);
        if (keyboard) layer.focus({ preventScroll: true });
        // The press chooses it, as a press on a free object does.
        inst.ports.selectInText?.(key);
    };
    inst.signal.addEventListener('abort', () => void (drag = null), { once: true });
    return { begin, carrier };
}

function release(inst: Installation, target: string[] | null, send: (target: string[]) => unknown) {
    if (!target) return inst.report(say('canvas.in-text-no-drop'));
    if (!inst.kept()) return inst.report(say('canvas.select-again'));
    inst.report('');
    void send(target);
}
