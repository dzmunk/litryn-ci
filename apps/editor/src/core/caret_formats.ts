// The formats turned on or off at the page's caret, as Word's Bold with nothing selected
// (EDITOR_APP "Formats at a caret"): they go with the next text typed there, which the native
// session writes in them, and are dropped when the caret goes elsewhere or anything else changes
// the document. Nothing is written until text is typed.
import type { VisualInput } from './visual_input_state';

/** What was turned at one caret: a bit for each wrapper whose state there was changed. */
export interface CaretFormats {
    readonly at: string;
    readonly bits: number;
}

/** The caret a page target names, in its document's revision, whatever publication shows it. */
const caretOf = (v: VisualInput, target: readonly string[]) => {
    const { current } = v.deps.session;
    return JSON.stringify([current?.document, current?.revision, ...target.slice(7)]);
};

/** The formats turned at the caret `target`, 0 for none. */
export function formatsAt(v: VisualInput, target: readonly string[]) {
    const { caretFormats } = v.state;
    return caretFormats && caretFormats.at === caretOf(v, target) ? caretFormats.bits : 0;
}

/** Holds `bits` as the formats turned at the caret `target`. */
export function holdFormats(v: VisualInput, target: readonly string[], bits: number) {
    v.state.caretFormats = bits ? { at: caretOf(v, target), bits } : null;
    ((globalThis as any).__trail ??= []).push(['hold', performance.now() | 0, bits, caretOf(v, target)]);
}

/** The caret is at `target`, or at none: what was turned at another one is dropped. */
export function caretAt(v: VisualInput, target: readonly string[] | null) {
    if (v.state.caretFormats && (!target || !formatsAt(v, target)))
        ((globalThis as any).__trail ??= []).push(['drop', performance.now() | 0, target && caretOf(v, target), v.state.caretFormats.at, new Error().stack]);
    if (!target || !formatsAt(v, target)) v.state.caretFormats = null;
}
