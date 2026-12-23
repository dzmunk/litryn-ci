// The formats turned on or off at the page's caret, as Word's Bold with nothing selected
// (EDITOR_APP "Formats at a caret"): they go with the next text typed there, which the native
// session writes in them, and are dropped when the caret goes elsewhere or anything else changes
// the document, a setting of the caret's own paragraph apart. Nothing is written until text is typed.
import type { VisualInput } from './visual_input_state';

/** What was turned at one caret: a bit for each wrapper whose state there was changed. */
export interface CaretFormats {
    readonly at: string;
    readonly bits: number;
    /** The revision a setting of the caret's paragraph has made since: they are at the caret the
     * page puts back in it. */
    readonly over?: string;
}

/** The caret a page target names, in its document's revision, whatever publication shows it. */
export const caretOf = (v: VisualInput, target: readonly string[]) => {
    const { current } = v.deps.session;
    return JSON.stringify([current?.document, current?.revision, ...target.slice(7)]);
};

/** The formats turned at the caret `target`, 0 for none. */
export function formatsAt(v: VisualInput, target: readonly string[]) {
    const { state, deps } = v,
        at = caretOf(v, target);
    if (state.caretFormats?.over && state.caretFormats.over === deps.session.current?.revision)
        state.caretFormats = { at, bits: state.caretFormats.bits };
    return state.caretFormats?.at === at ? state.caretFormats.bits : 0;
}

/** The caret's paragraph was set, which made `revision`: what was turned at the caret goes on with
 * the text typed there after it. */
export function formatsOver(v: VisualInput, revision: string) {
    const { state } = v;
    if (state.caretFormats) state.caretFormats = { ...state.caretFormats, at: '', over: revision };
}

/** Holds `bits` as the formats turned at the caret `target`. */
export function holdFormats(v: VisualInput, target: readonly string[], bits: number) {
    v.state.caretFormats = bits ? { at: caretOf(v, target), bits } : null;
}

/** The caret is at `target`, or at none, where the `person` or the page moved it: what was turned
 * at another one is dropped. */
export function caretAt(v: VisualInput, target: readonly string[] | null, person: boolean) {
    const moved = person && !!v.state.caretFormats?.over;
    if (!target || moved || !formatsAt(v, target)) v.state.caretFormats = null;
}
