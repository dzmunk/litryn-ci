// An object handle's gestures: a press selects the object and starts a drag (the corner handle a
// resize), the drag shows its exact displacement, and the release commits it once. A press while
// the publication is not current waits for the next one (installation.ts `Press`). Enter or a
// double click edits a frame's text; Delete and Ctrl+D delete and duplicate; the arrows nudge,
// Alt+arrows resize, Shift takes an eighth of an inch.
import {
    fittingGroup,
    localSteps,
    moveWorld,
    objectKey,
    ordinalShape,
    treeShape,
    type Matrix,
} from '../../edits/geometry';
import { objectChange, type CanvasObject } from '../../edits/object_change';
import { refusal, say, shown } from '../../messages/say';
import type { Press } from './installation';
import type { Handles } from './object_handles';
import { pagePoint } from './svg';

type ObjectHandle = {
    object: CanvasObject;
    page: SVGSVGElement;
    layer: SVGGElement;
    rect: SVGRectElement;
    handle: SVGRectElement;
    world: Matrix | null;
    draw(dx?: number, dy?: number, resize?: boolean): void;
};

export function bindObject(h: Handles, o: ObjectHandle) {
    const { inst } = h;
    const signal = inst.signal;
    o.layer.addEventListener('pointerdown', (event) => press(h, o, event), {
        capture: true,
        signal,
    });
    h.gestures.starts.set(objectKey(o.object), (waited) => {
        if (h.gestures.drag) inst.report(say('canvas.finish-gesture'));
        else
            begin(
                h,
                o,
                waited.pointer,
                { clientX: waited.x, clientY: waited.y },
                waited.resize,
                waited.down,
                waited.keyboard,
            );
    });
    o.layer.addEventListener('pointermove', (event) => move(h, o, event), { signal });
    o.layer.addEventListener('pointerup', (event) => finish(h, o, event), { signal });
    for (const type of ['pointercancel', 'lostpointercapture'])
        o.layer.addEventListener(type, (event) => lost(h, o, type, event as PointerEvent), {
            signal,
        });
    if ('story' in o.object)
        o.layer.addEventListener(
            'dblclick',
            (event) => {
                if (!event.isTrusted) return;
                event.preventDefault();
                event.stopImmediatePropagation();
                inst.ports.edit?.(o.object, inst.context);
            },
            { signal },
        );
    o.layer.addEventListener('keydown', (event) => keyed(h, o, event), { signal });
}

function press(h: Handles, o: ObjectHandle, event: PointerEvent) {
    if (!event.isTrusted || event.button !== 0) return;
    // A text frame's outlet takes its own press: it draws the next frame, not a move.
    if ((event.target as Element).closest?.('[data-publishing-outlet]')) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    if (!h.inst.current()) wait(h, o, event, event.target === o.handle);
    else if (h.gestures.drag) h.inst.report(say('canvas.finish-gesture'));
    else begin(h, o, event.pointerId, event, event.target === o.handle);
}

// Selects this object and starts its gesture from the press at `at`; the object takes the
// keyboard unless the person moved it elsewhere while the press waited.
function begin(
    h: Handles,
    o: ObjectHandle,
    pointer: number,
    at: { clientX: number; clientY: number },
    resize: boolean,
    down = true,
    keyboard = true,
) {
    h.choose(o.object);
    if (keyboard) o.layer.focus({ preventScroll: true });
    if (!down) return;
    try {
        const p = pagePoint(o.page, at);
        h.gestures.drag = { pointer, frame: o.object, resize, x: p.x, y: p.y, dx: 0, dy: 0 };
        o.layer.setPointerCapture(pointer);
        // A pointer released while the press waited takes no gesture.
        if (!o.layer.hasPointerCapture(pointer)) h.gestures.drag = null;
    } catch (error) {
        h.gestures.drag = null;
        h.inst.report(shown(error));
    }
}

function wait(h: Handles, o: ObjectHandle, event: PointerEvent, resize: boolean) {
    const { gestures } = h;
    const context = h.inst.context;
    gestures.release();
    const cursors: [string, string] = [o.rect.style.cursor, o.handle.style.cursor];
    o.rect.style.cursor = o.handle.style.cursor = 'progress';
    o.layer.setAttribute('aria-busy', 'true');
    // A control the person focuses outside the page while the press waits keeps the keyboard
    // (the press, taken, only selects); the page's frame taking focus is the press's own.
    const host = o.layer.ownerDocument?.defaultView?.frameElement ?? null;
    const outside = host?.ownerDocument ?? o.layer.ownerDocument;
    const moved = (event: Event) => {
        if (event.target !== host) waiting.keyboard = false;
    };
    outside?.addEventListener('focusin', moved, true);
    const waiting: Press = {
        key: objectKey(o.object),
        shape: treeShape(context.graph),
        ordinals: ordinalShape(context.graph),
        document: context.document,
        context,
        layer: o.layer,
        pointer: event.pointerId,
        x: event.clientX,
        y: event.clientY,
        resize,
        down: true,
        keyboard: true,
        timer: setTimeout(() => {
            if (gestures.waiting === waiting) gestures.release(say('editor.still-updating'));
        }, 10000),
        restore() {
            outside?.removeEventListener('focusin', moved, true);
            [o.rect.style.cursor, o.handle.style.cursor] = cursors;
            o.layer.removeAttribute('aria-busy');
            if (o.layer.hasPointerCapture(waiting.pointer))
                o.layer.releasePointerCapture(waiting.pointer);
        },
    };
    gestures.waiting = waiting;
    // Its release comes here while the press waits on this handle.
    try {
        o.layer.setPointerCapture(event.pointerId);
    } catch {
        // Without capture, a release elsewhere is found when the press is taken.
    }
}

function move(h: Handles, o: ObjectHandle, event: PointerEvent) {
    const drag = h.gestures.drag;
    if (!drag || drag.frame !== o.object || drag.pointer !== event.pointerId) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    const graph = h.inst.context.graph;
    try {
        if (!h.inst.kept()) throw refusal('editor.changed-meanwhile');
        // The pointer maps back through the object's matrix: an exact delta in the coordinates
        // its source values use.
        const at = pagePoint(o.page, event);
        const { dx, dy } = localSteps(o.world, drag, at);
        // A move is committed in its parent's coordinates, shown in its own: an image's fitting
        // group's parent's when that group is what moves.
        const mover =
            'digest' in o.object ? (fittingGroup(graph, o.object) ?? o.object.node) : o.object.node;
        const moved = drag.resize ? { dx, dy } : localSteps(moveWorld(graph, mover), drag, at);
        objectChange(o.object, graph, moved.dx, moved.dy, drag.resize);
        drag.dx = moved.dx;
        drag.dy = moved.dy;
        o.draw(dx, dy, drag.resize);
    } catch (error) {
        h.gestures.drag = null;
        o.draw();
        h.inst.report(shown(error));
    }
}

function finish(h: Handles, o: ObjectHandle, event: PointerEvent) {
    const { gestures } = h;
    if (gestures.waiting?.layer === o.layer && gestures.waiting.pointer === event.pointerId)
        gestures.waiting.down = false;
    const drag = gestures.drag;
    if (!drag || drag.frame !== o.object || drag.pointer !== event.pointerId) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    gestures.drag = null;
    o.draw();
    if (o.layer.hasPointerCapture(event.pointerId)) o.layer.releasePointerCapture(event.pointerId);
    if (drag.dx || drag.dy) h.publish(o.object, drag.dx, drag.dy, drag.resize);
}

function lost(h: Handles, o: ObjectHandle, type: string, event: PointerEvent) {
    const { gestures } = h;
    const waiting = gestures.waiting;
    if (type === 'pointercancel' && waiting?.layer === o.layer)
        if (waiting.pointer === event.pointerId) waiting.down = false;
    if (gestures.drag?.frame !== o.object || gestures.drag.pointer !== event.pointerId) return;
    gestures.drag = null;
    o.draw();
    h.inst.report(say('canvas.drag-interrupted'));
}

function keyed(h: Handles, o: ObjectHandle, event: KeyboardEvent) {
    const { inst, gestures } = h;
    const object = o.object;
    if (!event.isTrusted) return;
    // Neither a read nor a publication on its way takes Enter into the frame's text away: the
    // entry waits for the page, and refuses if the handle's source has changed.
    if (event.key === 'Enter' && 'story' in object) {
        event.preventDefault();
        event.stopImmediatePropagation();
        inst.ports.edit?.(object, inst.context);
        return;
    }
    if (event.key === 'Escape') {
        event.preventDefault();
        gestures.drag = null;
        o.draw();
        return;
    }
    const action =
        event.key === 'Delete' || event.key === 'Backspace'
            ? 'delete'
            : (event.ctrlKey || event.metaKey) && event.key.toLowerCase() === 'd'
              ? 'duplicate'
              : null;
    if (action && !gestures.drag && inst.current()) {
        event.preventDefault();
        event.stopImmediatePropagation();
        h.choose(object);
        inst.ports.action?.(action, object, inst.context);
        return;
    }
    nudge(h, o, event);
}

function nudge(h: Handles, o: ObjectHandle, event: KeyboardEvent) {
    const direction = ['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown'].indexOf(event.key);
    if (direction < 0 || event.ctrlKey || event.metaKey) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    if (h.gestures.drag) return;
    h.choose(o.object);
    const step = event.shiftKey ? 8 : 1;
    const dx = direction === 0 ? -step : direction === 1 ? step : 0,
        dy = direction === 2 ? -step : direction === 3 ? step : 0;
    h.publish(o.object, dx, dy, event.altKey);
}
