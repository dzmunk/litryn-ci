// The command Properties' object fields run (LANGUAGE §5): one field of the object a field showed,
// planned once what is in flight has landed, on the graph at the session's revision
// (edits/object_fields.ts for a text frame, edits/leaf_fields.ts for a picture or a drawn shape),
// as one checked source edit and one Undo step, refused with a reason the field shows under itself.
// A reading or a selection that came meanwhile never refuses it: the value is for that object.
import { Refusal, say } from '../messages/say';
import { frameChange, type ObjectProperty, refusalOf } from '../edits/object_fields';
import { graphicOf, type LeafProperty, leafChange, leafRefusal } from '../edits/leaf_fields';
import { imageOf } from '../edits/geometry';
import type { PublishingState } from '../protocol';
import { pressedGraph } from './pressed';
import { change } from './property_commands';
import type { CommandContext } from './registry';

type Property = (ObjectProperty | LeafProperty) & { document: string };

/** A picture's or a shape's field (a place or size rewrites its whole call), else a frame's; a
 * picture's change told first, so a picture with no id a new group wraps stays selected. */
async function write(context: CommandContext, property: Property, graph: PublishingState) {
    const { session } = context.services;
    const live = session.current!;
    if (!imageOf(graph, property.key) && !graphicOf(graph, property.key)) {
        const planned = frameChange(graph, property as ObjectProperty);
        if (typeof planned === 'string') throw new Refusal(planned);
        return session.changePublishing(planned, live.document, live.revision);
    }
    const planned = leafChange(graph, property as LeafProperty) ?? say('publishing.choose-object');
    if (typeof planned === 'string') throw new Refusal(planned);
    const image = planned.kind === 'image-edit';
    if (image) context.events.emit('object-change', planned);
    await session
        .changePublishing(planned, live.document, live.revision)
        .catch((error: unknown) => {
            if (image) context.events.emit('object-change', null);
            throw error;
        });
}

/** Writes `arg`'s field on its object; `seen` is the graph the field was pressed on. */
export function setObject(context: CommandContext, arg: unknown, seen: PublishingState | null) {
    const property = arg as Property;
    let reason: string | undefined;
    return change(
        context,
        async () => {
            const graph = await pressedGraph(context, property.document, [property.key], seen);
            const leaf = imageOf(graph, property.key) || graphicOf(graph, property.key);
            reason = leaf
                ? leafRefusal(graph, property as LeafProperty)
                : refusalOf(property as ObjectProperty);
            await write(context, property, graph);
        },
        () => reason,
    );
}
