// What a connected component is given (docs/EDITOR_APP.md, "Components from the kit"):
// the store to read and watch, the commands to run and present, and the events. A component
// never calls core.
import type { Registry } from '../../commands/registry';
import type { Events } from '../../state/events';
import type { EditorState, ModelState } from '../../state/slices';
import type { Store } from '../../state/store';
import { keepGiven } from '../kit/field';

export interface UiContext {
    store: Store<EditorState>;
    commands: Pick<Registry, 'run' | 'present' | 'title' | 'spec'>;
    events: Events;
}

/** The reading of the model a panel's controls show. */
export type Read = keyof ModelState;

/** What a panel's controls show, for the kit to keep what one is given until it is read back (kit
 * `keepGiven`): the document, page, object or style chosen, and the `part` of it the panel chose
 * itself, at the revision of the reading `read`. */
export function showing(ui: UiContext, read: Read, part = () => 0) {
    return () => {
        const { session, selection, workspace, model } = ui.store.get();
        const chosen = { ...selection.subject, publication: '' };
        const subject = [session.document, selection.page, chosen, workspace.editingStyle, part()];
        const held = model[read];
        return {
            subject: JSON.stringify(subject),
            revision: session.revision,
            read: held && ('key' in held ? held.key : held).revision,
        };
    };
}

/** Runs a command from a control that has no place to show a refusal: the notice line says it. */
export const runCommand = (ui: UiContext, id: string, arg?: unknown) =>
    ui.commands.run(id, arg, true);

/** A control that was given a value, and how it shows the value before one refused. */
export type Given = { control: Element; back?(): void };

/** Runs a toolbar's command for what `given` was given, which stands until it is read back (kit
 * `keepGiven`): `now` is what the toolbar shows (`showing`). */
export async function runGiven(
    ui: UiContext,
    now: ReturnType<typeof showing>,
    given: Given,
    id: string,
    arg: object,
) {
    const answered = keepGiven(given.control, now);
    const outcome = await runCommand(ui, id, arg);
    answered(outcome.kind === 'refused' ? given.back : undefined);
    return outcome;
}
