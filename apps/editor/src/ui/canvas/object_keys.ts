// Keys on the focused object: Enter edits a frame's text, Delete removes the object,
// arrows nudge and Alt+arrows resize. Shift takes an eighth of an inch.
import { objectKey, ordinalShape } from '../../edits/geometry';
import { say } from '../../messages/say';
import type { ObjectHandle } from './object_gestures';
import type { Handles } from './object_handles';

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
