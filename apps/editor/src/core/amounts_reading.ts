// A composition reading's `protrusion-amounts` list as Source writes it (LANGUAGE §6): the text
// its origin spans (UTF-16 offsets) in the source of the same revision, where Source shows it.
import { COMPOSITION_FIELDS, type CompositionState, type Snapshot } from '../protocol';
import { snapshotText } from '../source_delta';

const FIELD = COMPOSITION_FIELDS.indexOf('protrusion-amounts');

/** A reading of `revision` with its `protrusion-amounts` list as written, where Source shows it
 * and the source at hand is that revision's. */
export function withAmounts(
    state: CompositionState,
    current: Snapshot | null | undefined,
    revision: string,
): CompositionState {
    if (!(state.revealable & (1 << FIELD)) || current?.revision !== revision) return state;
    const origin = state.origins[FIELD];
    if (!origin) return state;
    return { ...state, amountsText: snapshotText(current).sliceString(origin.from, origin.to) };
}
