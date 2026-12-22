// What Properties' object fields and the object commands run (object_property_commands.ts), loaded
// with the first one: a page-tree property, an object's own field, Fit Frame, Add Frames and a
// story's thread order, each one checked source edit and one Undo step.
import { refusal, say } from '../messages/say';
import { appearanceNode, transformTarget, wrapFrame, wrapNode } from '../edits/object_change';
import { change } from './property_commands';
import type { CommandContext } from './registry';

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

export type TreeMode = 'group' | 'appearance' | 'wrap' | 'transform';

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

export function setTree(mode: TreeMode) {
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
export const fitFrame = (action: 'fit' | 'extend') => (context: CommandContext, arg: unknown) => {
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
export function threadStory(context: CommandContext, arg: unknown) {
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
