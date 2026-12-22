// An object handle's gestures: a press selects the object and starts a drag (the corner handle a
// resize), the drag shows its exact displacement, and the release commits it once. A read in
// flight changes neither the publication nor the source, so a press starts through it. While the
// publication is not current a press waits for the next one with the drag made meanwhile
// (installation.ts `ObjectPress`), on the new page too. Enter or a double click edits a frame's text; Delete removes it; the arrows nudge,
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
import type { BoxDrag } from '../../edits/box_resize';
import { sentDisplacement } from './free_drag';
import { objectChange, type CanvasObject } from '../../edits/object_change';
import { refusal, say, shown } from '../../messages/say';
import type { previewPlacement } from './placement_preview';
import type { ObjectPress } from './installation';
import type { turnHandle } from './turn_handle';
import type { Handles } from './object_handles';
import { pageObjectMenu } from './object_menu_keys';
import { pagePoint } from './svg';
import { captured, carryPress, followPress, pressLife } from './waiting_press';

type At = { clientX: number; clientY: number; shiftKey?: boolean; altKey?: boolean };
type Grip = Pick<ObjectPress, 'resize' | 'turn' | 'edge'>;

type ObjectHandle = {
    object: CanvasObject;
    page: SVGSVGElement;
    layer: SVGGElement;
    rect: SVGRectElement;
    handle: SVGRectElement;
    world: Matrix | null;
    turn: ReturnType<typeof turnHandle>;
    preview: ReturnType<typeof previewPlacement>;
    draw(dx?: number, dy?: number, resize?: boolean, drag?: BoxDrag): void;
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
    pageObjectMenu(h, o.object, o.layer);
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
    delete h.gestures.nudge;
    // A text frame's outlet takes its own press: it draws the next frame, not a move.
    if ((event.target as Element).closest?.('[data-publishing-outlet]')) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    const add = h.inst.ports.toggleChosen;
    if (add && (event.shiftKey || event.ctrlKey || event.metaKey)) return add(o.object);
    const edge = event.target && h.sides?.grips.get(event.target);
    const grip = {
        resize: !!edge || event.target === o.handle,
        turn: event.target === o.turn?.grip,
        ...(edge ? { edge } : {}),
    };
    if (!h.inst.kept()) wait(h, o, event, grip);
    else if (h.gestures.drag) h.inst.report(say('canvas.finish-gesture'));
    else begin(h, o, event.pointerId, event, grip);
}

// Selects this object and starts its gesture from the press at `at`; the object takes the
// keyboard unless the person moved it elsewhere while the press waited.
function begin(
    h: Handles,
    o: ObjectHandle,
    pointer: number,
    at: At,
    grip: Grip,
    keyboard = true,
    carry?: () => void,
) {
    h.choose(o.object);
    if (keyboard) o.layer.focus({ preventScroll: true });
    try {
        grab(h, o, pointer, at, grip);
        // A press taken still down is carried, whether or not its handle could take the pointer;
        // any other pointer the handle cannot capture was released.
        const held = captured(o.layer, pointer);
        if (carry) carry();
        else if (!held) h.gestures.drag = null;
    } catch (error) {
        h.gestures.drag = null;
        h.inst.report(shown(error));
    }
}

function grab(h: Handles, o: ObjectHandle, pointer: number, at: At, grip: Grip) {
    const p = pagePoint(o.page, at);
    const edge = grip.edge ?? (grip.resize ? h.sides?.grips.get(o.handle) : undefined);
    if ((grip.edge && !h.sides) || (grip.turn && !o.turn)) throw refusal('canvas.select-again');
    h.gestures.drag = {
        pointer,
        frame: o.object,
        resize: grip.resize,
        ...(edge ? { box: { grip: edge, centred: false, proportional: false, dx: 0, dy: 0 } } : {}),
        ...(grip.turn ? { angle: 0 } : {}),
        x: p.x,
        y: p.y,
        dx: 0,
        dy: 0,
    };
}

// A press that waited, taken by this installation's object, with the way the pointer went
// meanwhile: still down, the drag goes on from there; released, it is committed.
function taken(h: Handles, o: ObjectHandle, press: ObjectPress) {
    const at = { clientX: press.x, clientY: press.y };
    const to = press.to && {
        clientX: press.to.x,
        clientY: press.to.y,
        shiftKey: !!press.to.shift,
        altKey: !!press.to.alt,
    };
    if (press.down) {
        const carry = () =>
            carryPress(h.gestures, o.layer.ownerDocument, press, {
                live: () => h.gestures.drag?.frame === o.object,
                move: (e) => move(h, o, e),
                end: (e) => finish(h, o, e),
                cancel: (e) => lost(h, o, 'pointercancel', e),
            });
        begin(h, o, press.pointer, at, press, press.keyboard, carry);
        if (to && h.gestures.drag) follow(h, o, to);
        return;
    }
    h.choose(o.object);
    if (press.keyboard) o.layer.focus({ preventScroll: true });
    if (!to) return;
    try {
        grab(h, o, press.pointer, at, press);
        follow(h, o, to);
        commit(h, o);
    } catch (error) {
        h.gestures.drag = null;
        h.inst.report(shown(error));
    }
}

function wait(h: Handles, o: ObjectHandle, event: PointerEvent, grip: Grip) {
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
    const waiting: ObjectPress = {
        kind: 'object',
        key: objectKey(o.object),
        shape: treeShape(context.graph),
        ordinals: ordinalShape(context.graph),
        document: context.document,
        context,
        layer: o.layer,
        pointer: event.pointerId,
        x: event.clientX,
        y: event.clientY,
        ...grip,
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
        ...pressLife(o.layer.ownerDocument),
    };
    gestures.waiting = waiting;
    followPress(gestures, waiting, o.layer.ownerDocument);
    try {
        o.layer.setPointerCapture(event.pointerId);
    } catch {
        // Without capture, the watch still hears the pointer on the page and around it.
    }
}

function move(h: Handles, o: ObjectHandle, event: PointerEvent) {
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
        if (drag.angle !== undefined && o.turn) {
            drag.angle = o.turn.preview(drag, at, !!to.shiftKey);
            return;
        }
        const { dx, dy } = localSteps(o.world, drag, at);
        if (drag.box) {
            drag.box = {
                grip: drag.box.grip,
                dx,
                dy,
                centred: !!to.altKey,
                proportional: !!to.shiftKey,
            };
            Object.assign(drag, sentDisplacement(drag.box));
            o.draw(drag.dx, drag.dy, true, drag.box);
            o.preview?.show(drag.box);
            return;
        }
        // A move is committed in its parent's coordinates, shown in its own: an image's fitting
        // group's parent's when that group is what moves.
        const mover =
            'digest' in o.object ? (fittingGroup(graph, o.object) ?? o.object.node) : o.object.node;
        const moved = drag.resize ? { dx, dy } : localSteps(moveWorld(graph, mover), drag, at);
        const change = objectChange(o.object, graph, moved.dx, moved.dy, drag.resize);
        o.preview?.show(change);
        drag.dx = moved.dx;
        drag.dy = moved.dy;
        o.draw(dx, dy, drag.resize);
    } catch (error) {
        h.gestures.drag = null;
        o.draw();
        o.preview?.end();
        h.inst.report(shown(error));
    }
}

function finish(h: Handles, o: ObjectHandle, event: PointerEvent) {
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
    if (pointer !== undefined && o.layer.hasPointerCapture(pointer))
        o.layer.releasePointerCapture(pointer);
    if (drag.angle && o.turn) {
        try {
            o.turn.commit(drag.angle);
        } catch (error) {
            h.inst.report(shown(error));
        }
    } else if (drag.dx || drag.dy) {
        const sent = h.publish(o.object, drag.dx, drag.dy, drag.resize, drag.box);
        o.preview?.end(sent);
        const restore = () => {
            if (!h.inst.signal.aborted && !h.gestures.drag) o.draw();
        };
        // Keep a painted preview with its grips through adoption. A frame's
        // outline alone is temporary and drops when its pointer is released.
        if (sent && h.sides && !('story' in o.object)) void sent.then(restore, restore);
        else restore();
        return;
    }
    o.draw();
    o.preview?.end();
}

function lost(h: Handles, o: ObjectHandle, type: string, event: PointerEvent) {
    const { gestures } = h;
    if (gestures.drag?.frame !== o.object || gestures.drag.pointer !== event.pointerId) return;
    gestures.drag = null;
    o.draw();
    o.preview?.end();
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
        delete gestures.nudge;
        event.preventDefault();
        gestures.drag = null;
        o.draw();
        o.preview?.end();
        return;
    }
    // A nudge follows the same publication-bound path as a drag. A formatting read
    // started by the click can still be running when the person presses the arrow.
    const direction = ['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown'].indexOf(event.key);
    if (direction >= 0 && !event.ctrlKey && !event.metaKey) {
        if (!gestures.drag && !gestures.waiting) nudge(h, o, event, direction);
        return;
    }
    // The Object shortcuts reach the selected rows through the page's keymap.
    // A drag or a stale handle cannot initiate an object command.
    if (gestures.drag || !inst.current()) {
        if (event.ctrlKey || event.metaKey) event.stopPropagation();
        return;
    }
    if (event.key === 'Delete' || event.key === 'Backspace') {
        event.preventDefault();
        event.stopImmediatePropagation();
        if (event.repeat) return;
        h.choose(object);
        inst.ports.action?.('delete', object, inst.context);
        return;
    }
}

function nudge(h: Handles, o: ObjectHandle, event: KeyboardEvent, direction: number) {
    const { inst, gestures } = h;
    const step = event.shiftKey ? 8 : 1;
    const dx = direction === 0 ? -step : direction === 1 ? step : 0;
    const dy = direction === 2 ? -step : direction === 3 ? step : 0;
    if (inst.kept()) {
        event.preventDefault();
        event.stopImmediatePropagation();
        h.choose(o.object);
        h.publish(o.object, dx, dy, event.altKey);
        return;
    }
    const publication = inst.ports.held?.();
    const target = objectKey(o.object);
    const { context } = inst;
    if (
        !publication ||
        publication === context.key ||
        gestures.selected !== target ||
        context.root.activeElement !== o.layer
    )
        return;
    event.preventDefault();
    event.stopImmediatePropagation();
    if (gestures.nudge) return inst.report(say('editor.still-updating'));
    gestures.nudge = {
        target,
        publication,
        document: context.document,
        revision: context.revision,
        owners: ordinalShape(context.graph),
        dx,
        dy,
        resize: event.altKey,
    };
}
