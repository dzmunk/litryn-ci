// A composition reading's `protrusion-amounts` list as Source writes it (LANGUAGE §6): the text
// its origin spans (UTF-16 offsets) in the source of the same revision, where Source shows it.
import { base64Bytes } from '../edits/base64';
import { COMPOSITION_FIELDS, type CompositionState } from '../protocol';

const FIELD = COMPOSITION_FIELDS.indexOf('protrusion-amounts');

/** A reading of `revision` with its `protrusion-amounts` list as written, where Source shows it
 * and the source at hand (base64, as the session holds it) is that revision's. */
export function withAmounts(
    state: CompositionState,
    current: { revision: string; source: string } | null | undefined,
    revision: string,
): CompositionState {
    if (!(state.revealable & (1 << FIELD)) || current?.revision !== revision) return state;
    const origin = state.origins[FIELD];
    if (!origin) return state;
    const text = new TextDecoder().decode(base64Bytes(current.source));
    return { ...state, amountsText: text.slice(origin.from, origin.to) };
}
