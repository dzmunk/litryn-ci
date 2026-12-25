// What the person does in Source behind an Undo, a Redo or a command at the caret not answered yet
// (EDITOR_APP "One keyboard owner"): the pane still shows the text before it, so each key waits and
// goes on from the place it leaves (core/session_given.ts).
import { Transaction } from '@codemirror/state';
import { EditorView, runScopeHandlers } from '@codemirror/view';
import { say } from '../messages/say';
import { atCaret, type Projection } from './source_projection';

/** Notes the key pressed, while its command runs. */
export const notesKeys = (p: Projection) =>
    EditorView.domEventObservers({
        keydown(event) {
            p.key = event;
            queueMicrotask(() => (p.key = null));
        },
    });

/** The text an edit puts in the place of the selection; null for any other edit. */
function overSelection({ startState, changes }: Transaction) {
    const { from, to } = startState.selection.main,
        texts: (string | null)[] = [];
    changes.iterChanges((a, b, _from, _to, text) =>
        texts.push(a === from && b === to ? text.toString() : null),
    );
    return texts.length === 1 ? texts[0]! : null;
}

/** Whether what the person did waits behind what they gave before: a key, whose command runs then,
 * or text typed or pasted, which goes over the selection as it is then. A press of the pointer
 * moves the caret at once, and is where what is typed next goes; a command's own edit is made. */
export function waitsBehind(p: Projection, transaction: Transaction) {
    const { view, key, deps } = p;
    if (!view || p.going || p.composing || transaction.annotation(atCaret) !== undefined)
        return false;
    if (!key && !transaction.docChanged) return false;
    const text = key ? null : overSelection(transaction),
        userEvent = transaction.annotation(Transaction.userEvent);
    const goOn = () => {
        p.going = true;
        try {
            if (key) runScopeHandlers(view, key, 'editor');
            else
                view.dispatch(view.state.replaceSelection(text!), {
                    userEvent,
                    scrollIntoView: true,
                });
        } finally {
            p.going = false;
        }
    };
    const kept = key !== null || text !== null;
    if (!deps.session.behindGiven(kept ? goOn : () => {})) return false;
    if (!kept) deps.message(say('session.typing-backlog'));
    return true;
}
