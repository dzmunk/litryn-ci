// The select tool's handles over objects written in text that do not stand free (in their line,
// above, at the top or bottom, or in a margin; EDITOR_APP "Objects in text"): a box over each one's
// paint, which a click selects and a drag carries to another place in the text, as Word moves a
// picture in line. While it is dragged the box follows the pointer and the drop caret shows the
// text position under it (the page's `dropAt`, which leaves the caret and the selection as they
// are); the release sends that position, a collapsed edit target of the shown publication, and the
// session moves the object's call there, its anchor kept, one Undo step.
import type { Events, FreePreview } from '../../state/events';
import { say } from '../../messages/say';
import { objectKeys } from './free_handles';
import type { EditorState } from '../../state/slices';
import type { Installation } from './installation';
import { focusStroke, pagePoint, paintedBox, setAttributes, svgFactory } from './svg';

type Drag = { pointer: number; x: number; y: number; target: string[] | null; moved: boolean };

/** A handle over each object in text painted on the installation's pages that stands in its
 * text. */
export function installInTextHandles(inst: Installation) {
    for (const page of inst.pages)
        for (const shape of page.querySelectorAll<SVGGElement>('g[data-object]:not([data-free])')) {
            const named = /^(.+) ([0-9]+)$/.exec(shape.getAttribute('data-object') ?? '');
            const box = paintedBox(page, shape);
            if (named && box)
                handle(
                    inst,
                    page,
                    named[1]!,
                    Number(named[2]),
                    box,
                    shape.hasAttribute('data-figure'),
                );
        }
}

type Box = { x: number; y: number; width: number; height: number };

function handle(
    inst: Installation,
    page: SVGSVGElement,
    story: string,
    figure: number,
    box: Box,
    fixed: boolean,
) {
    const layer = inst.svg('g'),
        rect = inst.svg('rect');
    const key = `${story} ${figure}`;
    layer.dataset.publishingInText = key;
    setAttributes(layer, {
        role: 'button',
        tabindex: '0',
        'aria-label': fixed
            ? 'Figure'
            : 'Object in text. Drag to move it to another place in the text.',
        stroke: '#2254a2',
    });
    layer.style.touchAction = 'none';
    setAttributes(rect, {
        ...box,
        fill: 'transparent',
        'stroke-width': '0.015625',
        'stroke-dasharray': '.06 .03',
    });
    rect.style.cursor = fixed ? 'pointer' : 'move';
    objectKeys(inst, layer, key);
    focusStroke(layer, rect);
    layer.append(rect);
    page.append(layer);
    inst.add(layer);
    layer.addEventListener(
        'click',
        (event) => {
            // Select owns this press. The text tool's figure click would move focus to Source.
            event.stopPropagation();
            if (inst.kept()) inst.ports.selectInText?.(key);
        },
        { signal: inst.signal },
    );
    if (fixed) {
        layer.addEventListener(
            'pointerdown',
            (event) => {
                if (!event.isTrusted || event.button !== 0) return;
                event.preventDefault();
                event.stopImmediatePropagation();
                if (inst.kept()) layer.focus({ preventScroll: true });
            },
            { capture: true, signal: inst.signal },
        );
        return;
    }
    const place = (dx = 0, dy = 0) => setAttributes(rect, { x: box.x + dx, y: box.y + dy });
    follow(inst, page, layer, place, (target) =>
        inst.ports.change({ kind: 'text-object-move', story, figure, target }, inst.context),
    );
}

// The page's drop caret: what answers a point with the text position under it, drawing the caret
// there (a point of null clears it).
function dropCaret(inst: Installation) {
    const p = inst.context.root.defaultView?.litrynPreview;
    return p?.dropAt ? { at: p.dropAt, token: p.publication } : null;
}

// A drag of the handle's layer: `place` moves its box by the pointer's travel, and a release on
// text gives `send` the position the drop caret showed.
function follow(
    inst: Installation,
    page: SVGSVGElement,
    layer: SVGGElement,
    place: (dx?: number, dy?: number) => void,
    send: (target: string[]) => unknown,
) {
    let drag: Drag | null = null;
    const end = () => {
        drag = null;
        place();
        const p = dropCaret(inst);
        p?.at(p.token, null, null);
    };
    const signal = inst.signal;
    layer.addEventListener(
        'pointerdown',
        (event) => (drag = start(inst, page, layer, event) ?? drag),
        { capture: true, signal },
    );
    layer.addEventListener(
        'pointermove',
        (event) => {
            if (!drag || drag.pointer !== event.pointerId) return;
            event.preventDefault();
            const p = pagePoint(page, event);
            const dx = p.x - drag.x,
                dy = p.y - drag.y;
            // A drag starts once the pointer leaves the object's own box by a sixteenth of an inch.
            if (!drag.moved && Math.hypot(dx, dy) < 1 / 16) return;
            drag.moved = true;
            place(dx, dy);
            const at = dropCaret(inst);
            drag.target = at ? at.at(at.token, event.clientX, event.clientY) : null;
        },
        { signal },
    );
    layer.addEventListener(
        'pointerup',
        (event) => {
            const d = drag;
            if (!d || d.pointer !== event.pointerId) return;
            event.preventDefault();
            end();
            if (layer.hasPointerCapture(event.pointerId))
                layer.releasePointerCapture(event.pointerId);
            if (d.moved) release(inst, d.target, send);
        },
        { signal },
    );
    for (const type of ['pointercancel', 'lostpointercapture'])
        layer.addEventListener(type, () => drag && end(), { signal });
}

function release(inst: Installation, target: string[] | null, send: (target: string[]) => unknown) {
    if (!target) return inst.report(say('canvas.in-text-no-drop'));
    if (!inst.kept()) return inst.report(say('canvas.select-again'));
    inst.report('');
    void send(target);
}

// A press on the handle: the drag it begins, the layer holding the pointer, or null where the
// page is still updating.
function start(inst: Installation, page: SVGSVGElement, layer: SVGGElement, event: PointerEvent) {
    if (!event.isTrusted || event.button !== 0) return null;
    event.preventDefault();
    event.stopImmediatePropagation();
    if (!inst.kept()) {
        inst.report(say('editor.still-updating'));
        return null;
    }
    const p = pagePoint(page, event);
    layer.setPointerCapture(event.pointerId);
    layer.focus({ preventScroll: true });
    return { pointer: event.pointerId, x: p.x, y: p.y, target: null, moved: false };
}

/** A selection can come from Layers or the text caret, with no focused handle. Keep the
 * visible choice independent of tool installations and leave all pointer input alone. */
export function inTextOutline() {
    let outline: SVGRectElement | null = null;
    return (root: Document | null, { selection: { subject }, publication }: EditorState) => {
        outline?.remove();
        outline = null;
        if (!root || subject.kind !== 'in-text' || subject.publication !== publication.id) return;
        const shape = root.querySelector<SVGGElement>(
            `g[data-object="${CSS.escape(subject.key)}"]`,
        );
        const page = shape?.closest<SVGSVGElement>('svg.page');
        if (!shape || !page) return;
        const box = paintedBox(page, shape);
        if (!box) return;
        outline = svgFactory(root)('rect');
        setAttributes(outline, {
            ...box,
            'data-chosen-in-text': subject.key,
            'pointer-events': 'none',
            fill: 'none',
            stroke: '#2254a2',
            'stroke-width': '0.03125',
            'aria-hidden': 'true',
        });
        page.append(outline);
    };
}

// A first press can select an object before its Properties module has loaded.
// Give the panel the current position when it mounts, even on a stationary hold.
export function freePreviews(events: Events) {
    let held: FreePreview | null = null;
    events.on('free-preview-ready', () => {
        if (held) events.emit('free-preview', held);
    });
    return (p: FreePreview) => {
        held = p.delta ? p : null;
        events.emit('free-preview', p);
    };
}
