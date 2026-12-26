// What the person does in Source behind something they gave that is not answered yet, typing on the
// page, an Undo or any other command (EDITOR_APP "One keyboard owner"): it is answered after that,
// so each key waits and goes on from the place that leaves (core/session_given.ts). The pane shows
// it meanwhile, done at the caret shown; what reads the source or changes it does so without it.
import { ChangeSet, EditorSelection, type Text, Transaction } from '@codemirror/state';
import { EditorView, runScopeHandlers } from '@codemirror/view';
import { fault, say } from '../messages/say';
import { atCaret, type Pressed, type Projection, type Waiting } from './source_projection';

/** The keys that move the caret, and those that delete: at the start or the end of the text shown
 * they may have nothing to do yet. */
const ACTS = /^(Arrow(Left|Right|Up|Down)|Home|End|Page(Up|Down)|Backspace|Delete)$/;

/** Changes the pane as nobody's edit. */
function showing(p: Projection, change: () => void) {
    p.showing = true;
    try {
        change();
    } catch (error) {
        fault(error);
    } finally {
        p.showing = false;
    }
}

/** Shows what waits, each as it would go on from the text shown. */
export function showAhead(p: Projection) {
    const { view, held } = p;
    if (!view || p.composing) return;
    while ((p.ahead?.count ?? 0) < held.length) {
        const { state } = view;
        p.ahead ??= { before: state, changes: ChangeSet.empty(state.doc.length), count: 0 };
        const next = held[p.ahead.count++]!;
        showing(p, () => next.run());
    }
}

const showSoon = (p: Projection) => queueMicrotask(() => showAhead(p));

/** Takes back what is shown of it, until the work at hand has read the source or changed it. */
export function takeBack(p: Projection) {
    const { view, ahead } = p;
    if (!view || !ahead || p.showing) return;
    const { before, changes } = ahead;
    p.ahead = null;
    showing(p, () =>
        view.dispatch({ changes: changes.invert(before.doc), selection: before.selection }),
    );
    showSoon(p);
}

/** Does `done` once its turn comes, shown meanwhile; false when nothing it would wait for was
 * given. */
function wait(p: Projection, done: Waiting) {
    const run = () => {
        const at = p.held.indexOf(done);
        // Another document has taken the place of the one it was done in.
        if (at < 0) return;
        takeBack(p);
        p.held.splice(at, 1);
        p.going = true;
        try {
            done.run();
        } finally {
            p.going = false;
            showSoon(p);
        }
    };
    if (!p.deps.input.behind(run)) return false;
    p.held.push(done);
    showSoon(p);
    return true;
}

/** Notes the key pressed, while its command runs; one that did nothing waits all the same. */
export const notesKeys = (p: Projection) =>
    EditorView.domEventObservers({
        keydown(event, view) {
            const { length } = p.held;
            p.key = event;
            queueMicrotask(() => {
                p.key = null;
                if (p.held.length !== length || p.composing) return;
                if (ACTS.test(event.key))
                    wait(p, { run: () => void runScopeHandlers(view, event, 'editor') });
            });
        },
    });

/** What an edit puts in the place of the selection, and the text either side of it that it takes
 * with it, as a completion does the word begun; null for an edit elsewhere. */
function atSelection({ startState: { doc, selection }, changes }: Transaction) {
    const { from, to } = selection.main,
        edits: ({ insert: Text; before: Text; after: Text } | null)[] = [];
    changes.iterChanges((a, b, _from, _to, insert) =>
        edits.push(
            a <= from && to <= b
                ? { insert, before: doc.slice(a, from), after: doc.slice(to, b) }
                : null,
        ),
    );
    return edits.length === 1 ? edits[0]! : null;
}

/** Where a selection made in the pane stands in the text `now`: as far from the start, or from the
 * end, as it was made while all on that side of it reads as it did, what was typed ahead of it
 * included; else where the changes since have taken it. */
function standing({ selection: { main }, made, text }: Pressed, now: Text) {
    const by = now.length - text.length;
    const reads = (from: number, to: number, moved: number) =>
        from + moved >= 0 &&
        to + moved <= now.length &&
        now.slice(from + moved, to + moved).eq(text.slice(from, to));
    const at = (place: number, taken: number) =>
        reads(0, place, 0) ? place : reads(place, text.length, by) ? place + by : taken;
    return EditorSelection.single(at(made.anchor, main.anchor), at(made.head, main.head));
}

/** What a transaction does once its turn comes: the key's command; the text typed, pasted or
 * completed over the selection as it is then, where the text it takes with it still stands; the
 * selection made, where its text then is. Null for an edit that goes elsewhere. */
function doneLater(p: Projection, transaction: Transaction): Waiting | null {
    const view = p.view!,
        { key } = p,
        { startState, newSelection } = transaction,
        userEvent = transaction.annotation(Transaction.userEvent);
    // The key that takes a completion does so only while its list is open.
    if (key && userEvent !== 'input.complete')
        return { run: () => void runScopeHandlers(view, key, 'editor') };
    if (!transaction.docChanged) {
        const pressed = { selection: newSelection, made: newSelection.main, text: startState.doc };
        return {
            pressed,
            // No `select.pointer`: the view would take the keyboard for it, wherever that is now.
            run() {
                const selection = standing(pressed, view.state.doc);
                view.dispatch({ selection, userEvent: 'select', scrollIntoView: true });
            },
        };
    }
    const edit = atSelection(transaction);
    if (!edit) return null;
    const { insert, before, after } = edit;
    return {
        run() {
            const { doc, selection } = view.state,
                from = selection.main.from - before.length,
                to = selection.main.to + after.length;
            const stands = (text: Text, at: number) =>
                at >= 0 &&
                at + text.length <= doc.length &&
                doc.slice(at, at + text.length).eq(text);
            if (!stands(before, from) || !stands(after, to - after.length))
                p.deps.message(say('session.typing-backlog'));
            else
                view.dispatch({
                    changes: { from, to, insert },
                    selection: { anchor: from + insert.length },
                    userEvent,
                    scrollIntoView: true,
                });
        },
    };
}

/** Whether what the person did waits behind what they gave before. A press of the pointer is where
 * what is typed next goes, at once unless something done here waits already or a command given
 * here has yet to act at the selection. A command's own edit is made. */
export function waitsBehind(p: Projection, transaction: Transaction) {
    const { view, key, deps } = p;
    if (!view || p.going || p.composing || transaction.annotation(atCaret) !== undefined)
        return false;
    const pressed = !!transaction.selection && (!!p.held.length || deps.session.givenInSource);
    if (!key && !transaction.docChanged && !pressed) return false;
    const later = doneLater(p, transaction);
    if (!wait(p, later ?? { run() {} })) return false;
    if (!later) deps.message(say('session.typing-backlog'));
    return true;
}
