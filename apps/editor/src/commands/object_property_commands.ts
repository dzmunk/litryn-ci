// The command Properties' object fields run (LANGUAGE §5): one field of the selected object, planned
// against the publication the selection was read on (edits/object_fields.ts for a text frame,
// edits/leaf_fields.ts for a picture or a drawn shape), as one checked source edit and one Undo
// step, refused with a reason the field shows under itself.
import { refusal, say } from '../messages/say';
import { loadPart } from '../state/code_parts';
import { change, refused } from './property_commands';
import type { CommandContext, CommandSpec } from './registry';

import type { ShadePart, TreeField, TreeValue } from '../protocol';
import type { ModelKey, ObjectSubject } from '../state/slices';

export interface GroupProperty {
    subject: ObjectSubject;
    at: ModelKey;
    field: TreeField;
    value: TreeValue;
    part?: ShadePart;
}

/** A group's ordinal belongs to the graph shown when the field was committed. Recheck
 * after admission, which may have waited for typing or another choice. */
function setGroup(context: CommandContext, arg: unknown) {
    const { subject, at, field, value, part } = arg as GroupProperty;
    return change(context, async () => {
        const { session } = context.services;
        const live = session.current;
        const state = context.state();
        const read = state.model.publishing;
        if (
            !live ||
            live.document !== at.document ||
            live.revision !== at.revision ||
            (live.artifact?.publication ?? '') !== at.publication ||
            read?.key !== at ||
            read.graph.outcome !== 0 ||
            state.selection.subject !== subject ||
            !subject.group ||
            subject.publication !== at.publication ||
            read.graph.nodes[Number(subject.key.slice(1))]?.kind !== 'group'
        )
            throw refusal('editor.not-current');
        await session.changePublishing(
            { kind: 'page-tree', action: 'set', ids: [subject.key], field, part, value },
            at.document,
            at.revision,
        );
    });
}

// A field can be the first object edit after opening a document. Keep its selection and
// source while the code for the field loads, including when a download has to be retried.
async function setObject(context: CommandContext, arg: unknown) {
    const { session } = context.services;
    const { document, revision, artifact } = session.current ?? {};
    const subject = context.state().selection.subject;
    const fields = await loadPart(() => import('./object_fields'));
    if (
        session.current?.document !== document ||
        session.current?.revision !== revision ||
        session.current?.artifact?.publication !== artifact?.publication ||
        context.state().selection.subject !== subject
    )
        return refused(say('editor.not-current'));
    return fields.setObject(context, arg);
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
        id: 'group.set',
        label: 'Set Group Property',
        scope: 'application',
        shows: false,
        run: setGroup,
    },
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
