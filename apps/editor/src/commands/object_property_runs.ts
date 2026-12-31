// What Properties' object fields and the object commands run (object_property_commands.ts), loaded
// with the first one: a page-tree property, an object's own field, Fit Frame, Add Frames and a
// story's thread order, each one checked source edit and one Undo step.
import { refusal, say } from '../messages/say';
import { appearanceNode, transformTarget, wrapFrame, wrapNode } from '../edits/object_change';
import { transformEdit, transformHeld, type Transform } from '../edits/object_transform';
import type {
    PublishingChange,
    PublishingState,
    ShadePart,
    TreeField,
    TreeValue,
    WrapEdge,
} from '../protocol';
import type { ModelKey, ObjectSubject } from '../state/slices';
import { pressedGraph, seenGraph } from './pressed';
import { change } from './property_commands';
import type { CommandContext } from './registry';

export interface GroupProperty {
    subject: ObjectSubject;
    at: ModelKey;
    field: TreeField;
    value: TreeValue;
    part?: ShadePart;
    edge?: WrapEdge;
}

interface Appearance {
    subject: ObjectSubject;
    at: ModelKey;
    field: 'style' | 'mask' | 'alt';
    value: string | null;
}

/** An Object menu turn or flip: worked out on the object as the graph at the revision has it. */
interface Turn {
    subject: ObjectSubject;
    at: ModelKey;
    turn: Transform;
}

export type TreeMode = 'group' | 'appearance' | 'wrap' | 'transform';

const TRANSFORMS = ['rotation', 'scale', 'opacity', 'blend', 'feather', 'shadow', 'glow'];

/** Whether the object `subject` names takes `field` in `graph`, the graph at the session's
 * revision: a group field a group, a transform a leaf it can turn, a style or mask a leaf (a leaf
 * mask can wrap the leaf, a group mask edits the group), alternative text a picture, a wrap the
 * object or the decoration that has one. */
function takes(
    graph: PublishingState,
    mode: TreeMode,
    subject: ObjectSubject,
    field: string,
    value: unknown,
) {
    const { key, decoration } = subject;
    if (mode === 'wrap')
        return field === 'wrap-ignore'
            ? decoration === undefined &&
                  !!wrapFrame(graph, key) &&
                  (value === true || value === null)
            : ['wrap', 'wrap-gap', 'wrap-side'].includes(field) &&
                  !!wrapNode(graph, key, decoration);
    const index = key ? appearanceNode(graph, key) : null;
    if (index === null || decoration !== undefined) return false;
    const group = graph.nodes[index]?.kind === 'group';
    if ((mode === 'group') !== !!subject.group || !!subject.group !== group) return false;
    if (mode === 'transform') return TRANSFORMS.includes(field) && !!transformTarget(graph, index);
    if (mode === 'appearance')
        return (
            (field === 'alt'
                ? graph.nodes[index]?.kind === 'image'
                : field === 'style' || field === 'mask') &&
            (value === null || typeof value === 'string')
        );
    return true;
}

/** The field and value of a turn or flip of the object as `graph` has it; one whose transform is
 * a matrix takes none. */
function turned(graph: PublishingState, subject: ObjectSubject, turn: Transform) {
    const held = transformHeld(graph, subject);
    if (!held) throw refusal('canvas.select-again');
    if (held.node.effects.matrix) throw refusal('refusals.tree-effect');
    return transformEdit(held.values, turn);
}

/** A page-tree field of the object a field or menu showed, by the one rule (pressed.ts): planned
 * once what is in flight has landed, on the graph at the session's revision, and written on that
 * object; refused only when its key may name another, or it no longer takes the field. */
export function setTree(mode: TreeMode) {
    return (context: CommandContext, arg: unknown) => {
        const property = arg as GroupProperty | Appearance | Turn;
        const { subject, at } = property;
        const ids = [subject.decoration === undefined ? subject.key : '#' + subject.decoration];
        const seen = seenGraph(context, at.document, subject.publication);
        return change(context, async () => {
            const { session } = context.services;
            const graph = await pressedGraph(context, at.document, ids, seen);
            const { field, value } =
                'turn' in property ? turned(graph, subject, property.turn) : property;
            if (!takes(graph, mode, subject, field, value)) throw refusal('canvas.select-again');
            const live = session.current!;
            const part = 'part' in property ? property.part : undefined;
            const edge = 'edge' in property ? property.edge : undefined;
            const intent: PublishingChange =
                mode === 'transform'
                    ? {
                          kind: 'page-tree',
                          action: 'transform',
                          ids,
                          field,
                          value,
                          ...(part ? { part } : {}),
                      }
                    : mode === 'appearance' && field === 'mask'
                      ? value === null
                          ? { kind: 'page-tree', action: 'mask', ids, value: null }
                          : { kind: 'page-tree', action: 'mask', ids, name: String(value) }
                      : {
                            kind: 'page-tree',
                            action: 'set',
                            ids,
                            field,
                            part,
                            value,
                            ...(edge ? { edge } : {}),
                        };
            // A turn or a mask can put the object in a group of its own: the choice follows it.
            context.events.emit('object-change', intent);
            try {
                await session.changePublishing(intent, live.document, live.revision);
            } catch (error) {
                context.events.emit('object-change', null);
                throw error;
            }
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
