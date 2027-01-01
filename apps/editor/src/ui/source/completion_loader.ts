// Loads the completion list and the notes under the pointer (completion.ts) at first use: something
// typed that the list can go on from, Ctrl+Space, or the pointer moved over the text. A reset makes
// a fresh editor state and needs the extensions again, but the part belongs to this editor.
import { Compartment, Prec, type EditorState } from '@codemirror/state';
import { EditorView, keymap } from '@codemirror/view';
import { heldPart, loadPart } from '../../state/code_parts';
import type { createCompletion } from './completion';

/** What the list needs from the session: the view, whether a composition is running, and what the
 * language service says at a place in Source. `at` gives the place as the question is sent, when
 * the view shows the source asked of, or null to send none. */
export interface CompletionHost {
    view(): EditorView | null;
    composing(): boolean;
    ask(method: 'completion' | 'hover', at: () => number | null): Promise<unknown>;
}

/** Whether the character just typed begins something the list can offer: a command after a
 * backslash, what a call takes after its `(`. After the others only where the paragraph so far
 * holds a `(`, so that the service is not asked at every comma of the prose. */
function begins({ doc, selection }: EditorState) {
    const { head } = selection.main,
        typed = doc.sliceString(head - 1, head);
    if (/[\\(]/.test(typed)) return true;
    if (!/[,:"./]/.test(typed)) return false;
    let line = doc.lineAt(head),
        text = line.text.slice(0, head - line.from);
    while (!text.includes('(')) {
        if (line.number === 1 || !/\S/.test(text)) return false;
        line = doc.line(line.number - 1);
        ({ text } = line);
    }
    return true;
}

type Part = ReturnType<typeof createCompletion>;

export function completionOnInput(host: CompletionHost) {
    const slot = new Compartment();
    const loading = heldPart(() =>
        loadPart(() => import('./completion')).then((m) => m.createCompletion(host)),
    );
    let part: Part | undefined;
    let wanted: { state: EditorState; held: boolean } | null = null;
    /** The part, in the view from now on. */
    async function installed() {
        part = await loading();
        const view = host.composing() ? null : host.view();
        if (view && slot.get(view.state) !== part.extensions)
            view.dispatch({ effects: slot.reconfigure(part.extensions) });
        return part;
    }
    function request(state: EditorState, held: boolean) {
        if (host.composing()) return;
        // While the part is in flight, further typing updates the request. Escape, a
        // change of document or selection, and leaving Source all cancel it.
        const waiting = wanted;
        wanted = { state, held };
        if (waiting) return;
        // Code that could not load leaves no request waiting: the next one loads it again.
        void installed().then(
            ({ ask }) => {
                const view = host.view();
                const last = wanted;
                wanted = null;
                if (
                    last &&
                    view?.hasFocus &&
                    view.state.doc === last.state.doc &&
                    view.state.selection.eq(last.state.selection)
                )
                    ask(view.state, last.held);
            },
            () => void (wanted = null),
        );
    }
    const first = [
        firstKeys(request, () => void (wanted = null)),
        EditorView.domEventObservers({
            // The next move asks again for code that could not load.
            mousemove: () => void installed().catch(() => {}),
        }),
    ];
    return {
        get extensions() {
            // A new editor state cannot inherit a request made for the old document.
            part?.leave();
            wanted = null;
            return [slot.of(part?.extensions ?? first)];
        },
        typed(state: EditorState) {
            if (part && slot.get(state) === part.extensions) {
                if (begins(state)) part.ask(state, false);
            } else if (wanted || begins(state)) request(state, false);
        },
    };
}

function firstKeys(request: (state: EditorState, held: boolean) => void, dismiss: () => void) {
    return Prec.highest(
        keymap.of([
            {
                key: 'Ctrl-Space',
                run(view) {
                    request(view.state, true);
                    return true;
                },
            },
            {
                key: 'Escape',
                run() {
                    dismiss();
                    return false;
                },
            },
        ]),
    );
}
