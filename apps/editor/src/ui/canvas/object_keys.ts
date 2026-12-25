// Keys on the focused object or group: Enter edits a frame's text, Delete removes it, arrows nudge
// and Alt+arrows resize. Shift takes an eighth of an inch. Escape inside a group chooses the group
// (group_handles.ts). An arrow moves an object no farther than keeps a quarter inch of it on its
// page (on_page.ts); one pressed while the page is drawn anew is taken by the next installation's
// handle.
import { objectKey, ordinalShape, STEPS } from '../../edits/geometry';
import type { CanvasChoice } from '../../edits/object_change';
import { keptSteps, moveMatrix } from '../../edits/on_page';
import { say } from '../../messages/say';
import { containerOf } from '../../edits/group_choice';
import type { ObjectHandle } from './object_gestures';
import type { Handles } from './object_handles';
import { pageSize } from './svg';

export function objectKeydown(h: Handles, o: ObjectHandle, event: KeyboardEvent) {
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
        // Chosen from the Text tool and still, it gives the text its caret back.
        if (h.reach && !gestures.drag) return inst.ports.leaveInText?.();
        const up = gestures.drag
            ? undefined
            : h.byNode.get(containerOf(inst.context.graph, object));
        if (up) {
            event.stopImmediatePropagation();
            h.choose(up);
            h.groups.get(objectKey(up))?.focus({ preventScroll: true });
            return;
        }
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
    // The selection's background read keeps the same publication, as for a nudge.
    // A drag or a stale handle cannot initiate an object command.
    if (gestures.drag || !inst.kept()) {
        if (event.ctrlKey || event.metaKey) event.stopPropagation();
        return;
    }
    if (event.key === 'Delete' || event.key === 'Backspace') {
        event.preventDefault();
        event.stopImmediatePropagation();
        if (event.repeat) return;
        // What is deleted is the selection it then is.
        void Promise.resolve(h.choose(object)).then((chosen) => {
            if (chosen !== false) inst.ports.action?.('delete', object, inst.context);
        });
        return;
    }
}

function nudge(h: Handles, o: ObjectHandle, event: KeyboardEvent, direction: number) {
    const { inst, gestures } = h;
    const step = event.shiftKey ? STEPS / 8 : STEPS / 64;
    const dx = direction === 0 ? -step : direction === 1 ? step : 0;
    const dy = direction === 2 ? -step : direction === 3 ? step : 0;
    if (inst.kept()) {
        event.preventDefault();
        event.stopImmediatePropagation();
        h.choose(o.object);
        arrow(h, o.object, dx, dy, event.altKey);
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

// Never send a change from the retired handle. Only a fresh, still focused handle
// of the same selection and source can take this key, after installation restores focus.
export function takeNudge(h: Handles, objects: CanvasChoice[]) {
    const { gestures, inst } = h;
    const key = gestures.nudge;
    if (!key) return;
    queueMicrotask(() => {
        // A second installation may already be replacing this one (for example,
        // new in-text handles). Leave the key for that installation.
        if (gestures.nudge !== key || inst.signal.aborted || !inst.kept()) return;
        delete gestures.nudge;
        const { context } = inst;
        if (
            context.graph.outcome !== 0 ||
            key.document !== context.document ||
            key.revision !== context.revision ||
            key.publication !== context.key ||
            key.owners !== ordinalShape(context.graph) ||
            key.target !== context.selected ||
            key.target !== gestures.selected ||
            gestures.waiting ||
            gestures.drag
        )
            return;
        const layer = h.groups.get(key.target);
        const host = context.root.defaultView?.frameElement;
        if (
            !layer ||
            context.root.activeElement !== layer ||
            !host ||
            host.ownerDocument.activeElement !== host
        )
            return;
        const object = objects.find((o) => objectKey(o) === key.target);
        if (object) arrow(h, object, key.dx, key.dy, key.resize);
    });
}

/** An arrow's change of `object`: its size, or its place, moved no farther than keeps a quarter inch
 * of it on its page. */
function arrow(h: Handles, object: CanvasChoice, dx: number, dy: number, resize: boolean) {
    const extent = h.extents.get(objectKey(object));
    const page = h.inst.pages[object.page];
    const { graph } = h.inst.context;
    const steps =
        resize || !extent || !page
            ? { dx, dy, given: 'nudged' as const }
            : keptSteps(
                  extent,
                  pageSize(graph, object.page, page),
                  moveMatrix(graph, object),
                  dx,
                  dy,
              );
    if (steps.dx || steps.dy) h.publish(object, steps.dx, steps.dy, resize, steps.given);
}
