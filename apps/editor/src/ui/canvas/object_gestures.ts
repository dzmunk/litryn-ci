// An object handle's gestures: a press selects the object and starts a drag (the corner handle a
// resize), the drag shows its exact displacement, and the release commits it once. A read in
// flight changes neither the publication nor the source, so a press starts through it, and a drag
// is carried: an installation drawn anew while it runs, as a reading landing mid-drag draws one,
// takes it up where its pointer is (waiting_press.ts `carryStarted`). While the publication is not
// current a press waits for the next one with the drag made meanwhile (installation.ts
// `ObjectPress`), on the new page too. A double click edits a frame's text, or
// goes into a group (group_handles.ts). A move stops where a quarter inch of the object is still on
// its page (on_page.ts), unless it is dropped on another page it can go to (page_drop.ts). What a
// drag reads of the page's layout it reads at the press, before the press draws anything
// (page_places.ts, drag_paint.ts): no move reads layout, and none moves the keyboard.
import { handleKeys } from './object_keys';
import { localSteps, objectKey, type Matrix } from '../../edits/geometry';
import type { BoxDrag } from '../../edits/box_resize';
import { sentDisplacement } from './free_drag';
import { holdsText, objectChange, type CanvasChoice } from '../../edits/object_change';
import { staysOnPage } from '../../edits/page_carry';
import { isGroup } from '../../edits/group_choice';
import { refusal, say, shown } from '../../messages/say';
import type { previewPlacement } from './placement_preview';
import type { ObjectPress } from './installation';
import type { turnHandle } from './turn_handle';
import type { Handles } from './object_handles';
import { pageObjectMenu } from './object_menu_keys';
import { pageSize } from './svg';
import { captured } from './pointer';
import { carryPress, carryStarted, waitPress } from './waiting_press';
import { keptOn, keptPoint, moveMatrix, type Extent } from '../../edits/on_page';
import { otherPageUnder } from './page_drop';
import { placesOf } from './page_places';
import { followPart } from './line_drag';
import { linePart } from './line_ends';

type At = { clientX: number; clientY: number; shiftKey?: boolean; altKey?: boolean };
type Grip = Pick<ObjectPress, 'resize' | 'turn' | 'edge' | 'part'>;

export type ObjectHandle = {
    object: CanvasChoice;
    page: SVGSVGElement;
    layer: SVGGElement;
    rect: SVGRectElement;
    /** The corner that resizes it; a group has none. */
    handle?: SVGRectElement;
    world: Matrix | null;
    turn: ReturnType<typeof turnHandle>;
    preview: ReturnType<typeof previewPlacement>;
    draw(dx?: number, dy?: number, resize?: boolean, drag?: BoxDrag): void;
    /** From the Text tool: whether a press is the text's (quiet_handle.ts `textOwns`). */
    owns?: (event: PointerEvent) => boolean;
    /** What a double click on it does, besides editing a frame's text. */
    open?: (event: MouseEvent) => void;
    /** Reads what its drag paints with (drag_paint.ts), at a press before it draws anything. */
    ready?: () => unknown;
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
        o.layer.addEventListener(type, (event) => lost(h, o, event as PointerEvent), {
            signal,
        });
    const object = o.object;
    const open = holdsText(object) ? () => inst.ports.edit?.(object, inst.context) : o.open;
    if (open)
        o.layer.addEventListener(
            'dblclick',
            (event) => {
                if (!event.isTrusted) return;
                event.preventDefault();
                event.stopImmediatePropagation();
                open(event);
            },
            { signal },
        );
    handleKeys(h, o);
}

function press(h: Handles, o: ObjectHandle, event: PointerEvent) {
    if (!event.isTrusted || event.button !== 0) return;
    if (o.owns?.(event)) return h.inst.ports.leaveInText?.();
    delete h.gestures.nudge;
    // A text frame's outlet takes its own press: it draws the next frame, not a move.
    if ((event.target as Element).closest?.('[data-publishing-outlet]')) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    const add = h.inst.ports.toggleChosen;
    if (add && (event.shiftKey || event.ctrlKey || event.metaKey)) return add(o.object);
    const grip = gripOf(h, o, event.target);
    placesOf(h.gestures).press(h.inst, o.page, event);
    o.ready?.();
    if (!h.inst.kept()) wait(h, o, event, grip);
    else if (h.gestures.drag) h.inst.report(say('canvas.finish-gesture'));
    else {
        begin(h, o, event.pointerId, event, grip);
        const key = objectKey(o.object);
        if (dragging(h, o))
            carryStarted(h.gestures, h.inst, o.layer, key, event, carrier(h, o), grip);
    }
}

/** What a press on `on`, a part of the handle, does: a grip or the corner resizes the object and
 * the turn grip turns it; any other moves it. */
function gripOf(h: Handles, o: ObjectHandle, on: EventTarget | null): Grip {
    const edge = on && h.sides?.grips.get(on);
    const part = linePart(on);
    return {
        resize: !!edge || on === o.handle,
        turn: on === o.turn?.grip,
        ...(edge ? { edge } : {}),
        ...(part ? { part } : {}),
    };
}

/** Whether `o` is what the drag under way moves. */
const dragging = (h: Handles, o: ObjectHandle) => h.gestures.drag?.frame === o.object;

/** The drag on `o` a press carries (waiting_press.ts `carryPress`). */
const carrier = (h: Handles, o: ObjectHandle) => ({
    live: () => dragging(h, o),
    move: (e: PointerEvent) => move(h, o, e),
    end: (e: PointerEvent) => finish(h, o, e),
    cancel: (e: PointerEvent) => lost(h, o, e),
});

// Selects this object and starts its gesture from the press at `at`; the object takes the
// keyboard, if it has it not, unless the person moved it elsewhere while the press waited.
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
    if (keyboard && o.layer.ownerDocument.activeElement !== o.layer)
        o.layer.focus({ preventScroll: true });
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
    const p = placesOf(h.gestures).point(h.inst, o.page, at);
    const edge = grip.edge ?? (grip.resize && o.handle ? h.sides?.grips.get(o.handle) : undefined);
    if ((grip.edge && !h.sides) || (grip.turn && !o.turn) || (grip.part && !h.ends))
        throw refusal('canvas.select-again');
    h.gestures.drag = {
        pointer,
        frame: o.object,
        resize: grip.resize,
        ...(edge ? { box: { grip: edge, centred: false, proportional: false, dx: 0, dy: 0 } } : {}),
        ...(grip.turn ? { angle: 0 } : {}),
        ...(grip.part ? { part: grip.part } : {}),
        x: p.x,
        y: p.y,
        dx: 0,
        dy: 0,
    };
}

// A press that waited, taken by this installation's object, with the way the pointer went
// meanwhile: still down, the drag goes on from there; released, it is committed.
function taken(h: Handles, o: ObjectHandle, press: ObjectPress) {
    if (press.adds && h.inst.ports.toggleChosen) return h.inst.ports.toggleChosen(o.object);
    if (press.on) Object.assign(press, gripOf(h, o, press.on));
    const at = { clientX: press.x, clientY: press.y };
    const to = press.to && {
        clientX: press.to.x,
        clientY: press.to.y,
        shiftKey: !!press.to.shift,
        altKey: !!press.to.alt,
    };
    if (press.down) {
        const carry = () => carryPress(h.gestures, o.layer.ownerDocument, press, carrier(h, o));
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
    const made = { ...grip, keyboard: true };
    const waiting = waitPress(h.gestures, h.inst, o.layer, objectKey(o.object), event, made);
    const parts = [o.layer, o.rect, ...(o.handle ? [o.handle] : [])];
    const cursors = parts.map((part) => part.style.cursor);
    for (const part of parts) part.style.cursor = 'progress';
    // A control the person focuses outside the page while the press waits keeps the keyboard
    // (the press, taken, only selects); the page's frame taking focus is the press's own.
    const host = o.layer.ownerDocument?.defaultView?.frameElement ?? null;
    const outside = host?.ownerDocument ?? o.layer.ownerDocument;
    const moved = (event: Event) => {
        if (event.target !== host) waiting.keyboard = false;
    };
    outside?.addEventListener('focusin', moved, true);
    const { restore } = waiting;
    waiting.restore = () => {
        outside?.removeEventListener('focusin', moved, true);
        parts.forEach((part, at) => (part.style.cursor = cursors[at]!));
        restore();
    };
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
        const at = placesOf(h.gestures).point(h.inst, o.page, to);
        if (drag.angle !== undefined && o.turn) {
            drag.angle = o.turn.preview(drag, at, !!to.shiftKey);
            return;
        }
        if (followPart(h, o, drag, at)) return;
        if (drag.box) {
            const { dx, dy } = localSteps(o.world, drag, at);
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
        // group's parent's when that group is what moves. It goes no farther than keeps a
        // quarter inch of the object on its page, unless the pointer is over another page it
        // can go to; over one it cannot, it says why. A group stays on its page.
        const extent = h.extents.get(objectKey(o.object));
        const leaf = isGroup(o.object) ? null : o.object;
        const under = drag.resize || !extent || !leaf ? -1 : otherPageUnder(h, leaf.page, to);
        const why = under < 0 ? null : staysOnPage(graph, leaf!, under);
        if (under >= 0 && !why) return carry(h, o, extent!, under, to);
        if (drag.page !== undefined) home(h, o);
        delete drag.page;
        if ((why?.message ?? '') !== (drag.stays ?? '')) h.inst.report(why?.message ?? '');
        if (why) drag.stays = why.message;
        else delete drag.stays;
        const page = pageSize(graph, o.object.page, o.page);
        const stop = drag.resize || !extent ? at : keptPoint(extent, page, drag, at);
        const { dx, dy } = localSteps(o.world, drag, stop);
        const moved = drag.resize
            ? { dx, dy }
            : localSteps(moveMatrix(graph, o.object), drag, stop);
        previewMove(h, o, moved, drag.resize);
        drag.dx = moved.dx;
        drag.dy = moved.dy;
        o.draw(dx, dy, drag.resize);
    } catch (error) {
        h.gestures.drag = null;
        if (drag.page !== undefined) home(h, o);
        o.draw();
        o.preview?.end();
        h.inst.report(shown(error));
    }
}

/** What a move by (dx, dy) writes, in its fields: nothing where it has gone nowhere, or back. */
function previewMove(
    h: Handles,
    o: ObjectHandle,
    { dx, dy }: { dx: number; dy: number },
    resize: boolean,
) {
    if (dx || dy) o.preview?.show(objectChange(o.object, h.inst.context.graph, dx, dy, resize));
    else o.preview?.end();
}

// Over another page the object can go to: its outline drawn there, the point pressed still under
// the pointer, and as much of it on that page as a move keeps (on_page.ts); its own outline hidden.
function carry(h: Handles, o: ObjectHandle, extent: Extent, page: number, to: At) {
    const drag = h.gestures.drag!;
    const { graph } = h.inst.context;
    const target = h.inst.pages[page]!;
    const p = placesOf(h.gestures).point(h.inst, target, to);
    const at = keptOn(extent, pageSize(graph, page, target), {
        x: p.x - (drag.x - extent.x),
        y: p.y - (drag.y - extent.y),
    });
    Object.assign(drag, { page, ...localSteps(null, extent, at) });
    delete drag.stays;
    o.preview?.show(objectChange(o.object, graph, drag.dx, drag.dy, false, page));
    o.draw();
    o.layer.setAttribute('visibility', 'hidden');
    h.carried(page, { ...extent, ...at });
}

// The object's own outline shown again, none drawn on another page.
function home(h: Handles, o: ObjectHandle) {
    h.carried(-1);
    o.layer.removeAttribute('visibility');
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
    if (drag.put) {
        const rest = () => void (h.inst.signal.aborted || h.gestures.drag || o.draw());
        void h.inst.ports.change(drag.put, h.inst.context).then((put) => put || rest(), rest);
    } else if (drag.angle && o.turn) {
        try {
            o.turn.commit(drag.angle);
        } catch (error) {
            h.inst.report(shown(error));
        }
    } else if (drag.dx || drag.dy || drag.page !== undefined) {
        const { dx, dy, resize, box, page } = drag;
        const sent = h.publish(o.object, dx, dy, resize, 'dragged', box, page);
        o.preview?.end(sent);
        const restore = () => {
            if (h.inst.signal.aborted) return;
            if (drag.page !== undefined) home(h, o);
            if (!h.gestures.drag) o.draw();
        };
        // Keep a painted preview with its grips through adoption, a group's paint too; and an
        // outline alone, a frame's or one carried onto another page, until the publication drawing
        // it there replaces it (EDITOR_APP "No blink while a change lands"). Refused, it comes back.
        const painted = (h.sides && !('story' in o.object)) || isGroup(o.object);
        if (!sent) return restore();
        void sent.then((landed) => {
            // A successful move clears the notice shown during the drag. When the object
            // could only move on its own page, leave the reason where the person can read it.
            if (landed && drag.stays) h.inst.report(drag.stays);
            if (!landed || h.inst.kept() || (drag.page === undefined && painted)) restore();
        }, restore);
        return;
    }
    o.draw();
    o.preview?.end();
}

function lost(h: Handles, o: ObjectHandle, event: PointerEvent) {
    const { gestures } = h;
    if (gestures.drag?.frame !== o.object || gestures.drag.pointer !== event.pointerId) return;
    const { page } = gestures.drag;
    gestures.drag = null;
    if (page !== undefined) home(h, o);
    o.draw();
    o.preview?.end();
    h.inst.report(say('canvas.drag-interrupted'));
}
