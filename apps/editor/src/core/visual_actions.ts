import { LIMIT } from '../../host/protocol_constants.mjs';

// A run records intent, independent of how many keys one worker transaction
// can prove. Moves and commands have action zero.
type TextInput = { text: string; source?: string };
export type Following = { count: number; inputs?: TextInput[] };
export type ActionEntry = TextInput & {
    bytes?: number;
    paste?: boolean;
    action: number;
    word?: boolean;
    extra?: number;
};
// The largest representable JS Array. Dispatch has a separate bound on the
// number of actions it can prove at a time.
export const maxEntries = 0xffff_ffff;
// Keep the total exact even with a full queue and one held intention.
const maxRun = Math.floor((Number.MAX_SAFE_INTEGER - 1) / maxEntries);

export function extendAction(last: ActionEntry | undefined, action: number) {
    if (!last || last.action !== action || last.word || last.extra === maxRun - 1) return false;
    last.extra = (last.extra ?? 0) + 1;
    return true;
}

// The dispatch budget includes copied source. An input over budget goes alone.
export const turnBytes = 65536;

/** The prefix that can be offered with the first input. Entries may already
 * stand for a long hold. Only insertions carry bytes. */
export function following(first: ActionEntry, values: readonly ActionEntry[]): Following | null {
    if (!values.length || first.word || (!first.action && (!first.paste || !first.text)))
        return null;
    const inputs: TextInput[] | undefined = first.action ? undefined : [];
    let budget = turnBytes;
    if (inputs) {
        if (first.text.length + (first.source?.length ?? 0) >= budget) return null;
        budget -= textBytes(first.text) + textBytes(first.source);
    }
    let count = 0;
    for (const item of values) {
        if (item.action !== first.action || item.word || count === LIMIT.repeats) break;
        if (inputs) {
            if (!item.paste || !item.text || !!first.source !== !!item.source) break;
            if (item.bytes! + (item.source?.length ?? 0) > budget) break;
            budget -= item.bytes! + textBytes(item.source);
            if (budget < 0) break;
            inputs.push({ text: item.text, ...(item.source ? { source: item.source } : {}) });
        }
        count += Math.min(1 + (item.extra ?? 0), LIMIT.repeats - count);
    }
    return count ? { count, ...(inputs ? { inputs } : {}) } : null;
}

const encoder = new TextEncoder();
const textBytes = (text?: string) => (text ? encoder.encode(text).length : 0);

/** Remove an acknowledged prefix from the queue or its recovery copy. A
 * partial run keeps the same place. Shift the remaining entries only once. */
export function takeInputs(values: ActionEntry[], count: number) {
    let entries = 0,
        bytes = 0;
    while (count) {
        const entry = values[entries];
        const size = 1 + (entry.extra ?? 0);
        if (count < size) {
            if (size === count + 1) delete entry.extra;
            else entry.extra = size - count - 1;
            break;
        }
        ++entries;
        bytes += entry.bytes ?? 0;
        count -= size;
    }
    values.splice(0, entries);
    return { entries, bytes };
}

// Keep just the text and the ordered, compressed actions through recovery.
export function recoverActions(kept: ActionEntry[]) {
    if (!kept.some((v) => v.action)) return [];
    return kept.map(({ text, action, word, extra }) => ({
        text,
        action,
        ...(word ? { word } : {}),
        ...(extra ? { extra } : {}),
    }));
}
