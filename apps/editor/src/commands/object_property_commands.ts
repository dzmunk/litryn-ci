// The command Properties' object fields run (LANGUAGE §5): one field of the selected object, planned
// against the publication the selection was read on (edits/object_fields.ts for a text frame,
// edits/leaf_fields.ts for a picture or a drawn shape), as one checked source edit and one Undo
// step, refused with a reason the field shows under itself.
import { Refusal, refusal, say } from '../messages/say';
import { frameChange, type ObjectProperty, refusalOf } from '../edits/object_fields';
import {
    graphicOf,
    imageOf,
    type LeafProperty,
    leafChange,
    leafRefusal,
} from '../edits/leaf_fields';
import { change, currentGraph, refused } from './property_commands';
import type { CommandContext, CommandSpec } from './registry';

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
            if (image) context.events.emit('image-change', planned);
            await session
                .changePublishing(planned, live.document, live.revision)
                .catch((error: unknown) => {
                    if (image) context.events.emit('image-change', null);
                    throw error;
                });
        },
        () => reason,
    );
}

function setObject(context: CommandContext, arg: unknown) {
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
    const reason = refusalOf((property as ObjectProperty).field);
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

/** What Fit Frame or Add Frames did: nothing to change, the height fitted, or frames added. */
function fitted(action: 'fit' | 'extend', fit: { outcome: string; added: number } | undefined) {
    if (fit?.outcome === 'unchanged')
        return say(action === 'fit' ? 'publishing.fit-unchanged' : 'publishing.extend-unchanged');
    if (action === 'fit') return say('publishing.fit-done');
    return fit?.added === 1
        ? say('publishing.extend-done-one')
        : say('publishing.extend-done', { count: fit?.added ?? 0 });
}

/** Fit Frame (the thread's last frame takes the height its text needs) or Add Frames (pages with
 * linked frames for its overset text), measured once: one Undo step, nothing reruns it. */
const fitFrame = (action: 'fit' | 'extend') => (context: CommandContext, arg: unknown) => {
    const { key, document } = arg as { key: string; document: string };
    const { session } = context.services;
    return change(context, async () => {
        const live = session.current;
        if (live?.document !== document) throw refusal('editor.other-document');
        await session.changePublishing(
            { kind: 'frame-fit', frame: key, action },
            live.document,
            live.revision,
        );
        context.notify(fitted(action, session.current?.fit), 'confirmation');
    });
};

/** A story's frames in a new reading order: one edit of its frames' `next:`. */
function threadStory(context: CommandContext, arg: unknown) {
    const { story, order, document } = arg as { story: string; order: string[]; document: string };
    const { session } = context.services;
    return change(context, async () => {
        const live = session.current;
        if (live?.document !== document) throw refusal('editor.other-document');
        await session.changePublishing(
            { kind: 'frame-thread', story, order },
            live.document,
            live.revision,
        );
    });
}

export const objectPropertySpecs: readonly CommandSpec[] = [
    {
        id: 'object.set',
        label: 'Set Object Property',
        scope: 'application',
        shows: false,
        run: setObject,
    },
    {
        id: 'frame.fit',
        label: 'Fit Frame to Text',
        scope: 'application',
        shows: false,
        run: fitFrame('fit'),
    },
    {
        id: 'story.extend',
        label: 'Add Frames for Its Text',
        scope: 'application',
        shows: false,
        run: fitFrame('extend'),
    },
    {
        id: 'story.thread',
        label: 'Reorder Thread',
        scope: 'application',
        shows: false,
        run: threadStory,
    },
];
