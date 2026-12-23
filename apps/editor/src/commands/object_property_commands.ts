// The commands Properties' object fields run (LANGUAGE §5): one field of an object (object_fields.ts),
// a page-tree property, a transform, Fit Frame, Add Frames and a story's thread order, each one
// checked source edit and one Undo step, refused with a reason the field shows under itself. What
// each runs loads with the first (object_property_runs.ts).
import { say } from '../messages/say';
import { selectedTransform, type Transform } from '../edits/object_transform';
import { loadPart } from '../state/code_parts';
import { seenGraph } from './pressed';
import { refused } from './property_commands';
import type { CommandContext, CommandSpec } from './registry';
import type { TreeMode } from './object_property_runs';

export type { GroupProperty } from './object_property_runs';

const runs = () => loadPart(() => import('./object_property_runs'));
const setTree = (mode: TreeMode) => async (context: CommandContext, arg: unknown) =>
    (await runs()).setTree(mode)(context, arg);

// A field's value is the person's, for the object its field showed: written on that object once
// what is in flight has landed, as the session's revision has it, whatever was read or chosen
// meanwhile (object_fields.ts). The graph read when it was pressed tells whether a key that holds
// for one tree shape only still names that object. Its code loads with the first use, a download
// retried as needed.
async function setObject(context: CommandContext, arg: unknown) {
    const seen = seenGraph(context, (arg as { document: string }).document);
    const fields = await loadPart(() => import('./object_fields'));
    return fields.setObject(context, arg, seen);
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
        // On the object the menu showed, worked out on it as the graph at the revision has it.
        async run(context) {
            const { selection, model } = context.state();
            const { subject } = selection;
            const at = model.publishing?.key;
            if (subject.kind !== 'object' || !subject.key || !at)
                return refused(say('commands.select-object'));
            const result = await setTree(subject.group ? 'group' : 'transform')(context, {
                subject,
                at,
                turn: verb,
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
