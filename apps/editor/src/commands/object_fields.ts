// The command Properties' object fields run (LANGUAGE §5): one field of the selected object, planned
// against the publication the selection was read on (edits/object_fields.ts for a text frame,
// edits/leaf_fields.ts for a picture or a drawn shape), as one checked source edit and one Undo
// step, refused with a reason the field shows under itself.
import { Refusal, refusal, say } from '../messages/say';
import { frameChange, type ObjectProperty, refusalOf } from '../edits/object_fields';
import { graphicOf, type LeafProperty, leafChange, leafRefusal } from '../edits/leaf_fields';
import { imageOf } from '../edits/geometry';
import { change, currentGraph, refused } from './property_commands';
import type { CommandContext } from './registry';

/** A picture's or a shape's field: planned on the graph at the session's revision, since a
 * place or size rewrites its whole call; a picture's change told first, so a picture with no id
 * a new group wraps stays selected. */
function setLeaf(context: CommandContext, property: LeafProperty & { document: string }) {
    const { session } = context.services;
    let reason: string | undefined;
    return change(
        context,
        async () => {
            const graph = await currentGraph(context, property.document);
            const planned = leafChange(graph, property) ?? say('publishing.choose-object');
            if (typeof planned === 'string') throw new Refusal(planned);
            reason = leafRefusal(graph, property);
            const live = session.current!;
            const image = planned.kind === 'image-edit';
            if (image) context.events.emit('object-change', planned);
            await session
                .changePublishing(planned, live.document, live.revision)
                .catch((error: unknown) => {
                    if (image) context.events.emit('object-change', null);
                    throw error;
                });
        },
        () => reason,
    );
}

export function setObject(context: CommandContext, arg: unknown) {
    const property = arg as (ObjectProperty | LeafProperty) & { document: string };
    // Planned on the graph of the document it names; the session checks the revision it lands on.
    const read = context.state().model.publishing;
    const graph = read?.key.document === property.document ? read.graph : null;
    if (graph?.outcome === 0 && (imageOf(graph, property.key) || graphicOf(graph, property.key)))
        return setLeaf(context, property as LeafProperty & { document: string });
    const planned =
        graph?.outcome === 0
            ? frameChange(graph, property as ObjectProperty)
            : say('publishing.choose-frame');
    if (typeof planned === 'string') return refused(planned);
    const { session } = context.services;
    const reason = refusalOf(property as ObjectProperty);
    return change(
        context,
        async () => {
            const live = session.current;
            if (live?.document !== property.document) throw refusal('editor.other-document');
            await session.changePublishing(planned, live.document, live.revision);
        },
        reason === undefined ? undefined : () => reason,
    );
}
