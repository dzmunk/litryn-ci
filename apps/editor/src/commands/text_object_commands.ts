// Objects written in text (EDITOR_APP "Objects in text"): their options read for a publication
// when first wanted, and again at each paint after; the commands on one load with the first one
// chosen (text_object_choice.ts).
import { generatedList } from '../core/text_objects';
import { say, shown } from '../messages/say';
import type { EditorState, Outcome, TextObject } from '../state/slices';
import { pressObjects } from './object_actions';
import { refused } from './property_commands';
import type { CommandContext, CommandSpec } from './registry';
import { loadPart } from '../state/code_parts';

const choice = () => loadPart(() => import('./text_object_choice'));

/** Reads the objects of the current publication when wanted (no argument); a page's paint reads
 * them again once wanted (`painted`, false when its pages paint none). */
async function readInText(context: CommandContext, arg?: unknown): Promise<Outcome> {
    try {
        // A generated list has no drawing. Ask for the publication when Layers or a
        // selection needs its commands, even on a page with no painted objects.
        const { workspace, selection } = context.state();
        const wanted = workspace.leftTab === 'layers' || selection.subject.kind === 'in-text';
        await context.services.queries.textObjects(
            !wanted && typeof arg === 'boolean' ? arg : undefined,
        );
        return { kind: 'ok' };
    } catch (error) {
        return refused(shown(error));
    }
}

/** Shows the selected object's command in Source, or the call that made one a call made; false
 * when no object in text is selected. */
export function revealInText(context: CommandContext): boolean {
    const subject = context.state().selection.subject;
    if (subject.kind === 'made') void choice().then((m) => m.revealMade(context, subject.key));
    else if (subject.kind === 'in-text')
        void choice().then((m) => m.revealInText(context, subject.key));
    else return false;
    return true;
}

/** The object in text the selection holds, as read for the publication shown; null when none is
 * selected or it is not read yet. */
function chosenObject(state: EditorState): TextObject | null {
    const subject = state.selection.subject;
    const read = state.model.textObjects;
    if (subject.kind !== 'in-text' || read?.key.publication !== subject.publication) return null;
    return read.objects.find((o) => `${o.story} ${o.figure}` === subject.key) ?? null;
}

/** Float: an object in text stands free of its line where it is, or a free one goes back into its
 * line, as Anchor sets it (one Undo step). */
async function float(context: CommandContext): Promise<Outcome> {
    const state = context.state();
    const o = chosenObject(state);
    if (!o || o.command === 'figure' || generatedList(o))
        return refused(say('layers.choose-in-text'));
    const value = o.free ? 'inline' : 'free';
    const key = `${o.story} ${o.figure}`;
    return (await choice()).setInText(context, {
        key,
        document: state.model.textObjects!.key.document,
        name: 'anchor',
        value,
    });
}

export const textObjectSpecs: readonly CommandSpec[] = [
    {
        id: 'object.read-in-text',
        label: 'Read Objects in Text',
        scope: 'application',
        shows: false,
        run: readInText,
    },
    {
        id: 'object.select-in-text',
        label: 'Select Object in Text',
        scope: 'application',
        shows: false,
        run: async (context, arg) => (await choice()).selectInText(context, arg),
    },
    {
        id: 'object.leave-in-text',
        label: 'Leave Object in Text',
        scope: 'application',
        // Keys typed on the page after Escape wait for the caret it gives back.
        shows: true,
        turn: 'waits',
        run: async (context, arg) => (await choice()).leaveInText(context, arg),
    },
    {
        id: 'object.line-in-group',
        label: 'Hold Line in a Group',
        scope: 'application',
        shows: false,
        run: async (context, arg) => (await choice()).lineInText(context, arg),
    },
    {
        id: 'object.set-in-text',
        label: 'Set Object Option',
        scope: 'application',
        shows: false,
        run: async (context, arg) => (await choice()).setInText(context, arg),
    },
    {
        id: 'object.type-label',
        label: 'Type Label',
        scope: 'application',
        shows: false,
        run: async (context, arg) => (await choice()).typeLabel(context, String(arg)),
    },
    {
        id: 'object.delete',
        label: 'Delete',
        menuTest: 'object-menu.delete',
        scope: 'application',
        shows: false,
        hidden: (state) => {
            const { subject } = state.selection;
            return (
                subject.kind !== 'in-text' &&
                (subject.kind !== 'object' || subject.decoration !== undefined)
            );
        },
        run: async (context, arg) => {
            const subject = context.state().selection.subject;
            if (arg === undefined && subject.kind === 'object')
                return pressObjects(context, 'delete');
            const key =
                typeof arg === 'string' ? arg : subject.kind === 'in-text' ? subject.key : null;
            const live = context.services.session.current;
            if (
                !key ||
                !live?.artifact ||
                (arg === undefined &&
                    subject.kind === 'in-text' &&
                    subject.publication !== live.artifact.publication)
            )
                return refused(say('editor.still-updating'));
            return (await choice()).deleteInText(
                context,
                key,
                live.document,
                live.revision,
                live.artifact.publication,
            );
        },
    },
    {
        id: 'object.float-in-text',
        label: 'Float',
        scope: 'application',
        shows: false,
        hidden: (state) => {
            const o = chosenObject(state);
            return !o || o.command === 'figure' || generatedList(o);
        },
        enabled: (state) => !!chosenObject(state) || say('layers.choose-in-text'),
        checked: (state) => chosenObject(state)?.free,
        run: float,
    },
];
