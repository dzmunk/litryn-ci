// The source projection's CodeMirror state: the extensions that turn the person's edits into the
// session's source intentions and keep the worker's changes (`remote`) out of them. History is the
// session's, never the widget's (EDITOR_APP "Typing and Undo").
import { defaultKeymap, indentWithTab } from '@codemirror/commands';
import { bracketMatching, syntaxHighlighting } from '@codemirror/language';
import { search, searchKeymap } from '@codemirror/search';
import { EditorState, type Text, Transaction } from '@codemirror/state';
import {
    drawSelection,
    EditorView,
    highlightActiveLine,
    highlightActiveLineGutter,
    keymap,
    lineNumbers,
    type ViewUpdate,
} from '@codemirror/view';
import { say } from '../messages/say';
import { sourceAtoms } from './source_atoms';
import { notesKeys, waitsBehind } from './source_held';
import { problemTips, sourceProblems } from './source_problems';
import {
    atCaret,
    placesOf,
    remote,
    upright,
    writtenObject,
    type Projection,
} from './source_projection';
import { litrynSyntax } from './source_syntax';

/** What waits behind something given goes on later. Only the queue's depth backs input off; its
 * bytes and the source's length have no ceiling (DEVELOPMENT "No artificial limits"). Nothing
 * changes the source while a change to it is answered. */
function admitted(p: Projection, transaction: Transaction) {
    if (transaction.annotation(remote)) return transaction;
    if (p.showing) return [transaction, { annotations: remote.of(true) }];
    if (waitsBehind(p, transaction)) return [];
    if (!transaction.docChanged) return transaction;
    const { pending, unanswered, disconnected } = p.deps.session;
    if (pending.length < 256 && (!unanswered || disconnected)) return transaction;
    p.deps.message(say('session.typing-backlog'));
    return [];
}

/** The selection a change leaves (`upright`). */
function selecting(transaction: Transaction) {
    const selection = upright(transaction.newSelection);
    return selection === transaction.newSelection
        ? transaction
        : [transaction, { selection, sequential: true }];
}

/** The caret's line and column, as the status bar shows them. */
export function position(p: Projection) {
    if (!p.view) return;
    const pos = p.view.state.selection.main.head,
        line = p.view.state.doc.lineAt(pos);
    p.deps.showPosition(`Ln ${line.number}, Col ${pos - line.from + 1}`);
}

/** A caret, selection or focus move starts another typing run; focus takes the keyboard. */
function moved(p: Projection, update: ViewUpdate) {
    const { deps } = p,
        persons = update.transactions.filter((t) => !t.annotation(remote));
    // A move the host's acknowledgement makes (its selection) is not the user's.
    const own = update.selectionSet && !update.docChanged && persons.length > 0;
    if (update.focusChanged || own) p.typing = ++deps.session.typingRuns;
    if (own) deps.session.sourceMoves++;
    // With something shown ahead, `holdKeyboard` alone gives it: what follows may read the source.
    if (update.focusChanged && p.view?.hasFocus && !p.ahead) deps.focused();
    // The person's own caret move or edit in Source, never a reveal (Show in Source).
    if (
        p.view?.hasFocus &&
        persons.some((t) => ['select', 'input', 'delete'].some((e) => t.isUserEvent(e)))
    )
        queueMicrotask(() => deps.caretMoved());
    position(p);
    if (!p.showing && (update.selectionSet || update.focusChanged))
        queueMicrotask(() => void deps.input.refreshFormats());
}

/** An unassociated or cancelled widget composition is presentation only. Revert only this exact
 * still-current transaction, never a newer draft. */
function refuseComposition(p: Projection, transaction: Transaction) {
    queueMicrotask(() => {
        if (p.view?.state === transaction.state)
            p.view.dispatch({
                changes: transaction.changes.invert(transaction.startState.doc),
                selection: transaction.startState.selection,
                annotations: remote.of(true),
            });
    });
    p.deps.message(say('input.compose-again'));
}

/** The person's edit: part of the composition in progress, or a queued source intention. */
function edited(p: Projection, transaction: Transaction) {
    if (!transaction.docChanged || transaction.annotation(remote)) return;
    if (p.composing) {
        p.draft = p.draft ? p.draft.compose(transaction.changes) : transaction.changes;
        return;
    }
    if (transaction.isUserEvent('input.type.compose')) {
        refuseComposition(p, transaction);
        return;
    }
    const { session } = p.deps;
    const event = transaction.annotation(Transaction.userEvent) || '';
    const group = ['input.type', 'delete.backward', 'delete.forward'].includes(event)
        ? `${p.typing}:${event}`
        : '';
    // Typed text and typed deletions name their typing run: their Undo steps are the session's.
    // An edit a command makes elsewhere than Source's caret, the person working on the page, has no
    // place here.
    const placed = p.view?.hasFocus || p.going || transaction.annotation(atCaret);
    session.queueSource(
        transaction.changes,
        group,
        group ? p.typing : 0,
        placed ? placesOf(transaction.startState, transaction.state) : undefined,
        transaction.annotation(writtenObject),
    );
}

/** A key typed in Source, or a move of its caret, for the editor's typing rest. */
function rested(p: Projection, update: ViewUpdate) {
    const by = (event: string) => update.transactions.some((t) => t.isUserEvent(event));
    if (by('input.type')) p.deps.rest.typed('insert');
    else if (by('delete')) p.deps.rest.typed('delete');
    else if (by('select')) p.deps.rest.typed('move');
}

function observed(p: Projection, update: ViewUpdate) {
    for (const { pressed } of p.held)
        if (pressed) pressed.selection = upright(pressed.selection.map(update.changes));
    if (p.showing && p.ahead) p.ahead.changes = p.ahead.changes.compose(update.changes);
    moved(p, update);
    if (p.showing) return;
    rested(p, update);
    for (const transaction of update.transactions) edited(p, transaction);
    if (update.transactions.some((t) => t.isUserEvent('input.type')))
        p.deps.views.typed(update.state);
}

/** The browser's own Undo and Redo are the session's. */
const sessionUndo = (p: Projection) =>
    EditorView.domEventHandlers({
        beforeinput(event) {
            if (event.inputType !== 'historyUndo' && event.inputType !== 'historyRedo')
                return false;
            event.preventDefault();
            p.deps.stepHistory(event.inputType === 'historyRedo');
            return true;
        },
    });

/** A press leaves a field of the shell before it moves the caret, so that what was typed there is
 * written where it was shown for (commands/paragraph_write.ts). */
const leavesFields = EditorView.domEventHandlers({
    mousedown(_, view) {
        const field = view.root.activeElement;
        if (field instanceof HTMLInputElement && !view.dom.contains(field)) field.blur();
        return false;
    },
});

export function makeState(p: Projection, text: Text) {
    const { views } = p.deps;
    return EditorState.create({
        doc: text,
        extensions: [
            EditorState.transactionFilter.of((transaction) => admitted(p, transaction)),
            EditorState.transactionFilter.of(selecting),
            sourceProblems,
            problemTips(p.deps.session),
            sourceAtoms,
            ...views.extensions,
            lineNumbers(),
            highlightActiveLine(),
            highlightActiveLineGutter(),
            drawSelection(),
            bracketMatching(),
            search({ top: true, literal: true, createPanel: views.findBar }),
            litrynSyntax,
            syntaxHighlighting(views.highlight),
            EditorView.contentAttributes.of({
                'aria-label': 'Litryn source editor',
                spellcheck: 'false',
            }),
            // Ctrl+Enter is Insert › Page Break, as in Word, in Source as on the page; Ctrl+F is
            // Edit › Find, which opens Source's find bar or the page's for where the keyboard is.
            keymap.of([
                ...defaultKeymap.filter((binding) => binding.key !== 'Mod-Enter'),
                indentWithTab,
                ...searchKeymap.filter((binding) => binding.key !== 'Mod-f'),
            ]),
            EditorView.updateListener.of((update) => observed(p, update)),
            notesKeys(p),
            sessionUndo(p),
            leavesFields,
        ],
    });
}
