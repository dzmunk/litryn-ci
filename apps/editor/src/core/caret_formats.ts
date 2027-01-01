// What is chosen at the page's caret for the text typed next there, as Word's Bold with nothing
// selected (EDITOR_APP "Formats at a caret"): marks turned on or off, text properties and a character
// style, in the order chosen, behind the formats of the text that a deletion took all of or Enter
// ended. They go with the next text typed, composed or pasted there, which the native session
// writes in them, and on to the paragraph Enter begins; they are dropped when the caret goes
// elsewhere, by Escape, or when anything else changes the document, a setting of the caret's own
// paragraph apart. Nothing is written until text is typed.
import { WRAPPERS } from '../../host/protocol_constants.mjs';
import { fault } from '../messages/say';
import type { TypedFormat } from '../protocol';
import { type VisualInput, preview } from './visual_input_state';

/** What is chosen at one caret. */
export interface CaretFormats {
    readonly at: string;
    readonly chosen: readonly TypedFormat[];
    /** The revision a change that leaves them chosen has made since: they are at the caret the
     * page puts back after it. */
    readonly over?: string;
}

const NONE: readonly TypedFormat[] = [];

/** What the marks set that is a property too, or another mark's. */
const SETS: Partial<Record<string, string>> = {
    strong: 'font-weight',
    emphasis: 'italic',
    superscript: 'script',
    subscript: 'script',
};

/** What a format sets of the text: one chosen later takes the place of what sets the same. */
export function setBy(format: TypedFormat): string {
    if ('kept' in format) return 'kept';
    if ('property' in format) return format.property.field;
    if ('bound' in format) return format.bound.field;
    if ('style' in format) return 'style';
    const mark = WRAPPERS[format.wrapper]!;
    return SETS[mark] ?? mark;
}

/** `chosen` without what sets `what`. */
export const without = (chosen: readonly TypedFormat[], what: string) =>
    chosen.some((f) => setBy(f) === what) ? chosen.filter((f) => setBy(f) !== what) : chosen;

/** `chosen` with `format` chosen last. */
export const also = (chosen: readonly TypedFormat[], format: TypedFormat) => [
    ...without(chosen, setBy(format)),
    format,
];

/** What the page has selected, null where it cannot be read. That is reported and no more: what is
 * typed or cut goes all the same. */
function selected(v: VisualInput) {
    try {
        return preview(v)?.selectionState() ?? null;
    } catch (error) {
        fault(error);
        return null;
    }
}

/** The caret or range a page target names, in its document's revision, whatever publication shows
 * it: by its ends' places in the text where it is what the page has selected. Its stops, which name
 * it elsewhere, are numbered over the pages made exact, and name other text once pages before it
 * complete. */
export const caretOf = (v: VisualInput, target: readonly string[]) => {
    const { current } = v.deps.session,
        state = selected(v),
        s = state?.nativeSelection,
        stops = target.slice(7);
    const same =
        !!s &&
        [s.target, s.anchor, s.focus].every((stop, i) => String(stop) === stops[i]) &&
        preview(v)!.identity.publication === target[4];
    const places = same ? state!.places : null;
    return JSON.stringify([current?.document, current?.revision, places ?? stops]);
};

/** What is chosen at the caret `target`. */
export function formatsAt(v: VisualInput, target: readonly string[]) {
    const { state, deps } = v,
        held = state.caretFormats;
    if (!held) return NONE;
    const at = caretOf(v, target);
    if (held.over && held.over === deps.session.current?.revision)
        state.caretFormats = { at, chosen: held.chosen };
    return state.caretFormats?.at === at ? held.chosen : NONE;
}

/** Breaks on their own leave the formats for the text to come. */
export const onlyBreaks = (text: string) => /^[\n\u2029]+$/.test(text);

/** Whether an edit leaves the caret in a line or paragraph that it began: what is chosen there is
 * for the text typed in it too. */
export const beginsLine = (action: unknown, text: unknown, source?: unknown) =>
    action === 1 ||
    (action === 0 &&
        !source &&
        typeof text === 'string' &&
        (onlyBreaks(text) || text.endsWith('\u2029')));

/** What made `revision` leaves the caret to the text typed there after it with what is chosen there,
 * where that `stays`, behind what it `kept` of the formats of the text it took away or ended. */
export function formatsOver(v: VisualInput, revision: string, stays: boolean, kept: boolean) {
    const held = stays ? (v.state.caretFormats?.chosen ?? NONE) : NONE,
        chosen = kept ? [{ kept: revision }, ...without(held, 'kept')] : held;
    if (chosen.length) v.state.caretFormats = { at: '', chosen, over: revision };
}

/** Holds `chosen` at the caret `target`. */
export function holdFormats(
    v: VisualInput,
    target: readonly string[],
    chosen: readonly TypedFormat[],
) {
    v.state.caretFormats = chosen.length ? { at: caretOf(v, target), chosen } : null;
}

/** The caret is at `target`, or at none, where the `person` or the page moved it: what was chosen
 * at another one is dropped. */
export function caretAt(v: VisualInput, target: readonly string[] | null, person: boolean) {
    const moved = person && !!v.state.caretFormats?.over;
    if (!target || moved || !formatsAt(v, target).length) v.state.caretFormats = null;
}
