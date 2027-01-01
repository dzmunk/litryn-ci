// Keys on the focused object or group: Enter edits a frame's text, Delete removes it, the arrows
// move it and Alt with them sizes it, Shift by an eighth of an inch (arrow_keys.ts). Escape inside a
// group chooses the group (group_handles.ts).
import { objectKey } from '../../edits/geometry';
import { type CanvasChoice, holdsText } from '../../edits/object_change';
import { keptSteps, moveMatrix } from '../../edits/on_page';
import { containerOf } from '../../edits/group_choice';
import { arrowHandle, arrowOf, dropArrows, pressArrow } from './arrow_keys';
import type { Arrow, ArrowHandle } from './installation';
import type { ObjectHandle } from './object_gestures';
import type { Handles } from './object_handles';
import { pageSize } from './svg';

/** The keys of `o`, for its installation's life. */
export function handleKeys(h: Handles, o: ObjectHandle) {
    const key = objectKey(o.object);
    const arrows = arrowHandle(h.inst, h.gestures, {
        key,
        layer: o.layer,
        // Chosen on the canvas and, while the session has a context, in it.
        chosen: () =>
            h.gestures.selected === key && (h.inst.ports.context()?.selected ?? key) === key,
        make: (arrow) => (h.choose(o.object), arrowChange(h, o.object, arrow)),
    });
    o.layer.addEventListener('keydown', (event) => objectKeydown(h, o, arrows, event), {
        signal: h.inst.signal,
    });
}

function objectKeydown(h: Handles, o: ObjectHandle, arrows: ArrowHandle, event: KeyboardEvent) {
    const { inst, gestures } = h;
    const object = o.object;
    if (!event.isTrusted) return;
    // Neither a read nor a publication on its way takes Enter into its text away: the
    // entry waits for the page, and refuses if the handle's source has changed.
    if (event.key === 'Enter' && holdsText(object)) {
        event.preventDefault();
        event.stopImmediatePropagation();
        inst.ports.edit?.(object, inst.context);
        return;
    }
    if (event.key === 'Escape') {
        dropArrows(gestures);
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
    const arrow = arrowOf(event);
    if (arrow) {
        if (!pressArrow(inst, gestures, arrows, arrow)) return;
        event.preventDefault();
        event.stopImmediatePropagation();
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

/** An arrow's change of `object`: its size, or its place, moved no farther than keeps a quarter inch
 * of it on its page. */
function arrowChange(h: Handles, object: CanvasChoice, { dx, dy, resize }: Arrow) {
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
