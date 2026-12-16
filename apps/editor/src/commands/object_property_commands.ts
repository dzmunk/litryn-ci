// The command Properties' object fields run (LANGUAGE §5): one field of the selected object, planned
// against the publication the selection was read on (edits/object_fields.ts for a text frame,
// edits/leaf_fields.ts for a picture or a drawn shape), as one checked source edit and one Undo
// step, refused with a reason the field shows under itself.
import { refusal, say } from '../messages/say';
import { selectedTransform, transformEdit, type Transform } from '../edits/object_transform';
import { loadPart } from '../state/code_parts';
import { appearanceNode, transformTarget, wrapFrame, wrapNode } from '../edits/object_change';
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

interface Appearance {
    subject: ObjectSubject;
    at: ModelKey;
    field: 'style' | 'mask' | 'alt';
    value: string | null;
}

type TreeMode = 'group' | 'appearance' | 'wrap' | 'transform';

/** Recheck the exact selection after admission. Even an identical ordinal may now
 * name another object. A leaf mask can wrap the leaf, a group mask edits the group. */
function treeTarget(context: CommandContext, mode: TreeMode, property: GroupProperty | Appearance) {
    const { subject, at, field, value } = property;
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
        subject.publication !== at.publication
    )
        throw refusal('editor.not-current');
    const { key, decoration } = subject;
    if (mode === 'wrap') {
        if (
            field === 'wrap-ignore'
                ? decoration !== undefined ||
                  !wrapFrame(read.graph, key) ||
                  (value !== true && value !== null)
                : !['wrap', 'wrap-gap', 'wrap-side'].includes(field) ||
                  !wrapNode(read.graph, key, decoration)
        )
            throw refusal('editor.not-current');
    } else {
        const index = key ? appearanceNode(read.graph, key) : null;
        if (
            index === null ||
            decoration !== undefined ||
            (mode === 'group') !== !!subject.group ||
            !!subject.group !== (read.graph.nodes[index]?.kind === 'group') ||
            (mode === 'transform' &&
                (!['rotation', 'scale', 'opacity', 'blend', 'feather', 'shadow', 'glow'].includes(
                    field,
                ) ||
                    !transformTarget(read.graph, index))) ||
            (mode === 'appearance' &&
                ((field === 'alt'
                    ? read.graph.nodes[index]?.kind !== 'image'
                    : field !== 'style' && field !== 'mask') ||
                    (value !== null && typeof value !== 'string')))
        )
            throw refusal('editor.not-current');
    }
    return [decoration === undefined ? key : '#' + decoration];
}

function setTree(mode: TreeMode) {
    return (context: CommandContext, arg: unknown) => {
        const property = arg as GroupProperty | Appearance;
        const { at, field, value } = property;
        return change(context, async () => {
            const { session } = context.services;
            const ids = treeTarget(context, mode, property);
            const part = 'part' in property ? property.part : undefined;
            if (mode === 'transform') {
                const intent = {
                    kind: 'page-tree',
                    action: 'transform',
                    ids,
                    field,
                    value,
                    ...(part ? { part } : {}),
                } as const;
                context.events.emit('object-change', intent);
                try {
                    await session.changePublishing(intent, at.document, at.revision);
                } catch (error) {
                    context.events.emit('object-change', null);
                    throw error;
                }
                return;
            }
            await session.changePublishing(
                mode === 'appearance' && field === 'mask'
                    ? value === null
                        ? { kind: 'page-tree', action: 'mask', ids, value: null }
                        : { kind: 'page-tree', action: 'mask', ids, name: String(value) }
                    : { kind: 'page-tree', action: 'set', ids, field, part, value },
                at.document,
                at.revision,
            );
        });
    };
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

function transformCommand(verb: Transform, label: string, spec: { menuTest: string }): CommandSpec {
    return {
        id: spec.menuTest,
        ...spec,
        scope: 'application',
        label,
        shows: false,
        enabled(state) {
            const held = selectedTransform(state);
            if (!held)
                return state.selection.subject.kind === 'object'
                    ? say('layers.select-one')
                    : say('commands.select-object');
            return held.node.effects.matrix ? say('refusals.tree-effect') : true;
        },
        async run(context) {
            const held = selectedTransform(context.state());
            if (!held || held.node.effects.matrix) throw refusal('editor.not-current');
            const { at, subject, values } = held;
            const result = await setTree(subject.group ? 'group' : 'transform')(context, {
                subject,
                at,
                ...transformEdit(values, verb),
            });
            if (result.kind === 'refused') context.notify(result.reason);
            return result;
        },
    };
}

export const objectPropertySpecs: readonly CommandSpec[] = [
    transformCommand('left', 'Rotate Left 90°', { menuTest: 'object-menu.rotate-left' }),
    transformCommand('right', 'Rotate Right 90°', { menuTest: 'object-menu.rotate-right' }),
    transformCommand('flip-x', 'Flip Horizontal', { menuTest: 'object-menu.flip-x' }),
    transformCommand('flip-y', 'Flip Vertical', { menuTest: 'object-menu.flip-y' }),
    {
        id: 'group.set',
        label: 'Set Group Property',
        scope: 'application',
        shows: false,
        run: setTree('group'),
    },
    {
        id: 'object.transform',
        label: 'Transform Object',
        scope: 'application',
        shows: false,
        run: setTree('transform'),
    },
    {
        id: 'object.wrap',
        label: 'Set Text Wrap',
        scope: 'application',
        shows: false,
        run: setTree('wrap'),
    },
    {
        id: 'object.appearance',
        label: 'Set Object Style, Mask or Alternative Text',
        scope: 'application',
        shows: false,
        run: setTree('appearance'),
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
