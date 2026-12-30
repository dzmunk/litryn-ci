// A command that asks first (Link…, Table…, Date…, Reference…): the turn its answer takes at the place
// it was given, and the question asked again where the answer is refused.
import { say, shown } from '../messages/say';
import type { AskValue } from '../state/events';
import type { CommandContext } from './registry';
import type { Place } from './text_place';

/** The command that opened a dialog has finished. Give its answer a turn of its own,
 * including the return to the page's caret. A key after confirmation then waits even
 * when the new publication is current before its selection has been revealed. Says what
 * refused it, or null. */
export function dialogTurn(context: CommandContext, place: Place) {
    const { session, input, source } = context.services;
    const owner = session.current?.document;
    const revision = session.current?.revision;
    const text = source.text();
    return (run: () => Promise<unknown>): Promise<string | null> => {
        const apply = async () => {
            const current = session.current;
            if (
                !current ||
                current.document !== owner ||
                current.revision !== revision ||
                source.text() !== text
            )
                return context.notify(say('editor.changed-meanwhile'));
            await run();
        };
        return input.inTurn(apply, { onPage: place.page }).then(() => null, shown);
    };
}

/** Asks for a value in the Ask dialog and makes a change at `place` with it, `run` throwing what
 * refuses it: the dialog then asks again, with what was typed. */
export function ask(
    context: CommandContext,
    place: Place,
    question: Omit<AskValue, 'choose'>,
    run: (answer: string) => Promise<unknown>,
) {
    const answered = dialogTurn(context, place);
    context.events.emit('ask-value', {
        ...question,
        choose: (answer: string) => answered(() => run(answer)),
    });
}
