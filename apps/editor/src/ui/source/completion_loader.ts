// Install the list at first use. A reset makes a fresh editor state and needs the
// extensions again, but the schema and the module belong to this editor.
import { Compartment, Prec, type EditorState } from '@codemirror/state';
import { type EditorView, keymap } from '@codemirror/view';
import { heldPart, loadPart } from '../../state/code_parts';
import type { createCompletion } from './completion';

/** What the list needs from the session: the view, whether a composition is running, the
 * identity a schema belongs to (document, revision and libraries), and the schema query. */
export interface CompletionHost {
    view(): EditorView | null;
    composing(): boolean;
    identity(): string | null;
    query(): Promise<{ commandSchema?: string | null }>;
}

function triggersCompletion(state: EditorState) {
    const head = state.selection.main.head;
    return /[\\(,:"]/.test(state.sliceDoc(Math.max(0, head - 1), head));
}

export function completionOnInput(host: CompletionHost) {
    const slot = new Compartment();
    type List = ReturnType<typeof createCompletion>;
    const loading = heldPart(() =>
        loadPart(() => import('./completion')).then((m) => m.createCompletion(host)),
    );
    let active: List | undefined;
    let wanted: EditorState | null = null;
    function request(state: EditorState) {
        if (host.composing()) return;
        // While the part is in flight, further typing updates the request. Escape, a
        // change of document or selection, and leaving Source all cancel it.
        if (wanted) {
            wanted = state;
            return;
        }
        wanted = state;
        // Code that could not load leaves no request waiting: the next one loads it again.
        void loading().then(
            (list) => {
                const view = host.view();
                const last = wanted;
                wanted = null;
                if (
                    !last ||
                    !view?.hasFocus ||
                    host.composing() ||
                    view.state.doc !== last.doc ||
                    !view.state.selection.eq(last.selection)
                )
                    return;
                active = list;
                view.dispatch({ effects: slot.reconfigure(list.extensions) });
                list.request(view);
            },
            () => void (wanted = null),
        );
    }
    const keys = firstKeys(request, () => {
        wanted = null;
    });
    return {
        get extensions() {
            // A new editor state cannot inherit a request made for the old document.
            active?.dismiss();
            wanted = null;
            return [slot.of(active?.extensions ?? keys)];
        },
        typed(state: EditorState) {
            if (active && slot.get(state) === active.extensions)
                active.typed(triggersCompletion(state));
            else if (wanted || triggersCompletion(state)) request(state);
        },
    };
}

function firstKeys(request: (state: EditorState) => void, dismiss: () => void) {
    return Prec.highest(
        keymap.of([
            {
                key: 'Ctrl-Space',
                run(view) {
                    request(view.state);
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
