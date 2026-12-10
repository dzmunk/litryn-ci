// Objects written in text (EDITOR_APP "Objects in text"): their options read for a publication
// when first wanted, and again at each paint after; the commands on one load with the first one
// chosen (text_object_choice.ts).
import { shown } from '../messages/say';
import type { Outcome } from '../state/slices';
import { refused } from './property_commands';
import type { CommandContext, CommandSpec } from './registry';
import { loadPart } from '../state/code_parts';

const choice = () => loadPart(() => import('./text_object_choice'));

/** Reads the objects of the current publication when wanted (no argument); a page's paint reads
 * them again once wanted (`painted`, false when its pages paint none). */
async function readInText(context: CommandContext, arg?: unknown): Promise<Outcome> {
    try {
        await context.services.queries.textObjects(typeof arg === 'boolean' ? arg : undefined);
        return { kind: 'ok' };
    } catch (error) {
        return refused(shown(error));
    }
}

/** Shows the selected object's command in Source; false when no object in text is selected. */
export function revealInText(context: CommandContext): boolean {
    const subject = context.state().selection.subject;
    if (subject.kind !== 'in-text') return false;
    void choice().then((m) => m.revealInText(context, subject.key));
    return true;
}

export const textObjectSpecs: readonly CommandSpec[] = [
    {
        id: 'object.read-in-text',
        label: 'Read Objects in Text',
        scope: 'application',
        run: readInText,
    },
    {
        id: 'object.select-in-text',
        label: 'Select Object in Text',
        scope: 'application',
        run: async (context, arg) => (await choice()).selectInText(context, arg),
    },
    {
        id: 'object.set-in-text',
        label: 'Set Object Option',
        scope: 'application',
        run: async (context, arg) => (await choice()).setInText(context, arg),
    },
];
