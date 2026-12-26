// Where two texts differ, as separate changes: the lines that differ, in them the words, and in
// those the characters. What stands between two changes is in neither.

/** `from`–`to` of the text before is `insert` in the text after. */
interface Difference {
    from: number;
    to: number;
    insert: string;
}

/** A line with its end; a word, or any other character by itself; a character. */
const PARTS = [/[^\n]*\n|[^\n]+/g, /[\p{L}\p{M}\p{N}]+|[^]/gu, /[^]/gu];

/** Parts dropped and put in up to which the fewest are looked for: the time grows as their square. */
const MOST = 1000;

/** Parts `from`–`to` before are `start`–`end` after; `earlier` is the stretch before this one. */
interface Stretch {
    from: number;
    to: number;
    start: number;
    end: number;
    earlier?: Stretch;
}

/** The last of the stretches in which `before` and `after` differ, with the fewest parts dropped and
 * put in (E. W. Myers, "An O(ND) Difference Algorithm and Its Variations"); all of both where those
 * are more than MOST. */
function fewest(before: readonly string[], after: readonly string[]): Stretch | undefined {
    const all = { from: 0, to: before.length, start: 0, end: after.length };
    if (!before.length || !after.length) return before.length || after.length ? all : undefined;
    // For each number of parts more dropped than put in: how far into `before` that comes, and the
    // last stretch on its way.
    const ways = new Map<number, { x: number; last?: Stretch }>([[1, { x: 0 }]]);
    for (let d = 0; d <= MOST; d++)
        for (let k = -d; k <= d; k += 2) {
            const put = ways.get(k + 1),
                dropped = ways.get(k - 1);
            const drops = !!dropped && (!put || dropped.x >= put.x);
            const { x: from, last: earlier } = drops ? dropped : put!;
            let x = drops ? from + 1 : from;
            const start = drops ? x - k : x - k - 1;
            const joins = earlier?.to === from && earlier.end === start;
            const step = joins
                ? { ...earlier, to: x, end: x - k }
                : { from, to: x, start, end: x - k, earlier };
            while (x < before.length && x - k < after.length && before[x] === after[x - k]) x++;
            const last = d ? step : undefined;
            if (x >= before.length && x - k >= after.length) return last;
            ways.set(k, { x, last });
        }
    return all;
}

/** The stretches in which two lists of parts differ, in order. */
function stretches(before: readonly string[], after: readonly string[]) {
    const least = Math.min(before.length, after.length);
    let head = 0,
        tail = 0;
    while (head < least && before[head] === after[head]) head++;
    while (tail < least - head && before.at(-1 - tail) === after.at(-1 - tail)) tail++;
    const found: Stretch[] = [];
    const middle = (parts: readonly string[]) => parts.slice(head, parts.length - tail);
    for (let s = fewest(middle(before), middle(after)); s; s = s.earlier)
        found.unshift({
            from: head + s.from,
            to: head + s.to,
            start: head + s.start,
            end: head + s.end,
        });
    return found;
}

/** The changes that make `after` of `before`, in order. */
export function differences(before: string, after: string, [by, ...finer] = PARTS): Difference[] {
    if (!by) return [{ from: 0, to: before.length, insert: after }];
    const old = before.match(by) ?? [],
        now = after.match(by) ?? [];
    let part = 0,
        at = 0;
    return stretches(old, now).flatMap(({ from, to, start, end }) => {
        const text = old.slice(from, to).join('');
        const here = at + old.slice(part, from).join('').length;
        part = to;
        at = here + text.length;
        return differences(text, now.slice(start, end).join(''), finer).map((d) => ({
            ...d,
            from: here + d.from,
            to: here + d.to,
        }));
    });
}
