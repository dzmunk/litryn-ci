// An object handle's gestures: a press selects the object and starts a drag (the corner handle a
// resize), the drag shows its exact displacement, and the release commits it once. A read in
// flight changes neither the publication nor the source, so a press starts through it. While the
// publication is not current a press waits for the next one with the drag made meanwhile
// (installation.ts `Press`), on the new page too. Enter or a double click edits a frame's text; Delete and Ctrl+D delete and duplicate; the arrows nudge,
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
import { carryPress, elsewhere, watchEscape } from './waiting_press';

type At = { clientX: number; clientY: number };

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
        else taken(h, o, waited);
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
    event.preventDefault();
    event.stopImmediatePropagation();
    if (!h.inst.kept()) wait(h, o, event, event.target === o.handle);
    else if (h.gestures.drag) h.inst.report(say('canvas.finish-gesture'));
    else begin(h, o, event.pointerId, event, event.target === o.handle);
}

// Selects this object and starts its gesture from the press at `at`; the object takes the
// keyboard unless the person moved it elsewhere while the press waited.
function begin(
    h: Handles,
    o: ObjectHandle,
    pointer: number,
    at: At,
    resize: boolean,
    keyboard = true,
    carry?: () => void,
) {
    h.choose(o.object);
    if (keyboard) o.layer.focus({ preventScroll: true });
    try {
        grab(h, o, pointer, at, resize);
        if (carry) return void carry();
        o.layer.setPointerCapture(pointer);
        // A pointer released while the press waited takes no gesture.
        if (!o.layer.hasPointerCapture(pointer)) h.gestures.drag = null;
    } catch (error) {
        h.gestures.drag = null;
        h.inst.report(shown(error));
    }
}

function grab(h: Handles, o: ObjectHandle, pointer: number, at: At, resize: boolean) {
    const p = pagePoint(o.page, at);
    h.gestures.drag = { pointer, frame: o.object, resize, x: p.x, y: p.y, dx: 0, dy: 0 };
}

// A press that waited, taken by this installation's object, with the way the pointer went
// meanwhile: still down, the drag goes on from there; released, it is committed.
function taken(h: Handles, o: ObjectHandle, press: Press) {
    const at = { clientX: press.x, clientY: press.y };
    const to = press.to && { clientX: press.to.x, clientY: press.to.y };
    if (press.down) {
        const carry = () =>
            carryPress(
                h.inst,
                o.layer.ownerDocument,
                press,
                () => h.gestures.drag?.frame === o.object,
                (e) => move(h, o, e),
                (e) => finish(h, o, e),
                (e) => lost(h, o, 'pointercancel', e),
            );
        begin(
            h,
            o,
            press.pointer,
            at,
            press.resize,
            press.keyboard,
            elsewhere(press, o.layer) ? carry : undefined,
        );
        if (to && h.gestures.drag) follow(h, o, to);
        return;
    }
    h.choose(o.object);
    if (press.keyboard) o.layer.focus({ preventScroll: true });
    if (!to) return;
    try {
        grab(h, o, press.pointer, at, press.resize);
        follow(h, o, to);
        commit(h, o);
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
    const escape = watchEscape(gestures, o.layer);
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
            escape();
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

const waitsFor = (h: Handles, o: ObjectHandle, event: PointerEvent) => {
    const waiting = h.gestures.waiting;
    return waiting?.layer === o.layer && waiting.pointer === event.pointerId ? waiting : null;
};

function move(h: Handles, o: ObjectHandle, event: PointerEvent) {
    const waiting = waitsFor(h, o, event);
    if (waiting?.down) waiting.to = { x: event.clientX, y: event.clientY };
    const held = h.gestures.drag;
    if (!held || held.frame !== o.object || held.pointer !== event.pointerId) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    follow(h, o, event);
}

// Takes the drag under way to `to`, drawn there; one it cannot take ends, and says why.
function follow(h: Handles, o: ObjectHandle, to: At) {
    const drag = h.gestures.drag!;
    const graph = h.inst.context.graph;
    try {
        if (!h.inst.kept()) throw refusal('editor.changed-meanwhile');
        // The pointer maps back through the object's matrix: an exact delta in the coordinates
        // its source values use.
        const at = pagePoint(o.page, to);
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
    const waiting = waitsFor(h, o, event);
    if (waiting) {
        waiting.down = false;
        waiting.to = { x: event.clientX, y: event.clientY };
    }
    const drag = h.gestures.drag;
    if (!drag || drag.frame !== o.object || drag.pointer !== event.pointerId) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    commit(h, o, event.pointerId);
}

// Ends the drag under way and sends where it went, once; one that went nowhere sends nothing.
function commit(h: Handles, o: ObjectHandle, pointer?: number) {
    const drag = h.gestures.drag;
    if (!drag) return;
    h.gestures.drag = null;
    o.draw();
    if (pointer !== undefined && o.layer.hasPointerCapture(pointer))
        o.layer.releasePointerCapture(pointer);
    if (drag.dx || drag.dy) h.publish(o.object, drag.dx, drag.dy, drag.resize);
}

function lost(h: Handles, o: ObjectHandle, type: string, event: PointerEvent) {
    const { gestures } = h;
    const waiting = waitsFor(h, o, event);
    if (waiting && type === 'pointercancel') {
        waiting.down = false;
        delete waiting.to;
    }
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
