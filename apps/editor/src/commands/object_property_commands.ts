// The command Properties' object fields run (LANGUAGE §5): one field of the selected object, planned
// against the publication the selection was read on (edits/object_fields.ts for a text frame,
// edits/leaf_fields.ts for a picture or a drawn shape), as one checked source edit and one Undo
// step, refused with a reason the field shows under itself. What each runs loads with the first
// (object_property_runs.ts).
import { refusal, say } from '../messages/say';
import { selectedTransform, transformEdit, type Transform } from '../edits/object_transform';
import { loadPart } from '../state/code_parts';
import { refused } from './property_commands';
import type { CommandContext, CommandSpec } from './registry';
import type { TreeMode } from './object_property_runs';

export type { GroupProperty } from './object_property_runs';

const runs = () => loadPart(() => import('./object_property_runs'));
const setTree = (mode: TreeMode) => async (context: CommandContext, arg: unknown) =>
    (await runs()).setTree(mode)(context, arg);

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
        run: async (context, arg) => (await runs()).fitFrame('fit')(context, arg),
    },
    {
        id: 'story.extend',
        label: 'Add Frames for Its Text',
        scope: 'application',
        shows: false,
        run: async (context, arg) => (await runs()).fitFrame('extend')(context, arg),
    },
    {
        id: 'story.thread',
        label: 'Reorder Thread',
        scope: 'application',
        shows: false,
        run: async (context, arg) => (await runs()).threadStory(context, arg),
    },
];
