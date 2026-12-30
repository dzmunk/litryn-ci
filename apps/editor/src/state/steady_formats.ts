// The format states the controls show, kept steady while an edit is in flight (docs/EDITOR_APP.md,
// "Formats at a caret"). Between a typed key and the publication of its revision the page has no
// current selection, so the states read there are unknown, not changed: Strong armed at the caret
// stays pressed and enabled while the letters land, and greys only when the selection really
// leaves text. While a new text selection's states are read, the last ones stay shown. A state written
// while work is in flight replaces the shown one only when it is a reading (`ready`) or the person's
// own choice: none or busy then is not known yet, never "nothing selected", whether what is shown is
// a reading or one still being read. It is held, and once the work has landed the selection is read
// again, which shows the state then known.
import type { EditorState, Formats } from './slices';
import type { Store } from './store';

type Show = (next: Formats, chosen?: boolean) => void;

/** Whether the session has work in flight or the page is not yet the source's current one. */
const inFlight = (s: EditorState) =>
    s.session.pending > 0 || s.session.busy || !s.publication.current;

/** `show` as the controls should see it: an unknown state written during an edit is held, and
 * `reread` asks for the selection's states again once the edit has landed. `working` tells the
 * work in flight now, which the store's copy of it shows a status pass later. */
export function steadyFormats(
    show: Show,
    store: Store<EditorState>,
    working: () => boolean,
    reread: () => void,
): Show {
    let held = false;
    store.watch(
        (s) => [inFlight(s), s.publication.id] as const,
        ([flying]) => {
            if (flying || !held || working()) return;
            held = false;
            reread();
        },
        (a, b) => a[0] === b[0] && a[1] === b[1],
    );
    return (next, chosen = true) => {
        const state = store.get();
        if (
            !chosen &&
            next.state !== 'ready' &&
            state.selection.formats.state !== 'none' &&
            state.selection.subject.kind === 'text' &&
            (working() || inFlight(state))
        ) {
            held = true;
            return;
        }
        // Text selected after text: what was read stays shown until the new reading, never grey between.
        if (
            !chosen &&
            next.state === 'busy' &&
            state.selection.formats.state === 'ready' &&
            state.selection.subject.kind === 'text'
        )
            return;
        held = false;
        show(next, chosen);
    };
}
