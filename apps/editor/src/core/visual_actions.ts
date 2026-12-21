import { LIMIT } from '../../host/protocol_constants.mjs';

// A run records intent, independent of how many keys one worker transaction
// can prove. Moves and commands have action zero.
export type ActionEntry = {
    text: string;
    action: number;
    word?: boolean;
    extra?: number;
};
export const maxEntries = 256;
// Keep the total exact even with a full queue and one held intention.
const maxRun = Math.floor((Number.MAX_SAFE_INTEGER - 1) / maxEntries);

export function extendAction(last: ActionEntry | undefined, action: number) {
    if (!last || last.action !== action || last.word || last.extra === maxRun - 1) return false;
    last.extra = (last.extra ?? 0) + 1;
    return true;
}

export function actionPrefix(values: readonly ActionEntry[], action: number) {
    let count = 0;
    for (const entry of values) {
        if (!action || entry.action !== action || entry.word) break;
        count += 1 + (entry.extra ?? 0);
    }
    return count;
}

export function takeActions(values: ActionEntry[], action: number, count: number) {
    if (!Number.isInteger(count) || count < 0 || count > actionPrefix(values, action))
        throw Error('Invalid continuation consumption');
    while (count) {
        const entry = values[0];
        const size = 1 + (entry.extra ?? 0);
        if (count < size) {
            if (size === count + 1) delete entry.extra;
            else entry.extra = size - count - 1;
            return;
        }
        values.shift();
        count -= size;
    }
}

// Keep the first action by identity so an in-flight receipt can still consume
// its exact prefix. Never expand a long hold when interrupting or saving.
export function recoverActions(kept: ActionEntry[]) {
    if (!kept.some((v) => v.action)) return [];
    return kept.map((v) => (v.action ? v : { text: v.text, action: 0 }));
}

export function offer(values: ActionEntry[], action: number, recovery: () => ActionEntry[]) {
    const count = Math.min(LIMIT.repeats, actionPrefix(values, action));
    if (!count) return null;
    const first = values[0];
    let settled = false;
    return {
        count,
        accept(taken: number) {
            if (settled || !Number.isInteger(taken) || taken < 1 || taken > count)
                throw Error('Invalid visual repeat count');
            settled = true;
            const kept = recovery();
            if (values[0] === first) takeActions(values, action, taken);
            else if (kept[0] === first) takeActions(kept, action, taken);
        },
    };
}
