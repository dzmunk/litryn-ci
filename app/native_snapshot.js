'use strict';
// A publication's snapshot (PUBLISHING "Update transport", version 8) as its page reads it. Each
// story is told in rows, one for a paragraph, that say nothing of where they stand: an edit
// elsewhere leaves a row as it is. Where a row's text, source, edit targets and calls begin is the
// sum of those before it, so a target or a call is found by its number and nothing is made of the
// others. A complete file has the stories' text and all else too; an edit's publication is asked
// for that when somebody looks into it (litrynInspection).
{
    const fail = () => {
        throw Error('Invalid publication snapshot');
    };
    const natural = (n) => Number.isSafeInteger(n) && n >= 0;
    const range = (start, length, total) =>
        natural(start) && natural(length) && start <= total && length <= total - start;
    const index = (i, n) => natural(i) && i < n;
    const nullable = (i, n) => i === null || index(i, n);
    const hex = (text) =>
        typeof text === 'string' &&
        text.length <= 268435456 &&
        text.length % 2 === 0 &&
        !/[^0-9a-f]/.test(text);
    const u64 = (value) =>
        typeof value === 'string' &&
        /^[1-9][0-9]{0,19}$/.test(value) &&
        BigInt(value) <= 18446744073709551615n;

    // A row, [bytes, next, targets, calls, stand-ins], what is empty at its end left out: how long
    // its text is and how far on the source of the next one is; each target's start in that text
    // and its length; each call it shows that stands in no other of it, a component: its number
    // among them, how many stand in it, itself among them, and how far back the one it belongs to
    // is, zero for none (a note's body is read after its mark: its calls belong to the mark's);
    // and of each that stands in for a problem its number and where it is written, its start from
    // the row's source and its length, zero in another file. How much of each it has, checked once:
    // an edit keeps the row itself, frozen (native_snapshot_parts.js).
    const NONE = [];
    const checked = new WeakMap();
    const counts = (row) => {
        const known = checked.get(row);
        if (known) return known;
        if (!Array.isArray(row) || row.length < 2 || row.length > 5) fail();
        const [bytes, next, targets = NONE, calls = NONE, standins = NONE] = row;
        if (
            !natural(bytes) ||
            !Number.isSafeInteger(next) ||
            ![targets, calls, standins].every(Array.isArray) ||
            (row.length > 2 && !row.at(-1).length) ||
            targets.length % 2 ||
            calls.length % 3 ||
            standins.length % 3
        )
            fail();
        for (let i = 0; i < targets.length; i += 2)
            if (!range(targets[i], targets[i + 1], bytes)) fail();
        // Where the calls open at one end, the innermost last. Those in no other follow one
        // another; one in another belongs to one before it.
        const open = [];
        let components = 0,
            reach = 0;
        for (let i = 0; i < calls.length; i += 3) {
            const [self, count, back] = calls.slice(i, i + 3);
            if (![self, count, back].every(natural) || !count || (i && self <= calls[i - 3]))
                fail();
            while (open.length && open.at(-1) <= self) open.pop();
            if (open.length ? !back || self + count > open.at(-1) : self !== components) fail();
            if (!open.length) components += count;
            open.push(self + count);
            reach = Math.max(reach, back - self);
        }
        for (let i = 0; i < standins.length; i += 3)
            if (
                !index(standins[i], components) ||
                (i && standins[i] <= standins[i - 3]) ||
                !Number.isSafeInteger(standins[i + 1]) ||
                !natural(standins[i + 2])
            )
                fail();
        const n = {
            bytes,
            next,
            targets: targets.length / 2,
            components,
            standins: standins.length / 3,
            // Whether one belongs to another, and how far before the row's first that may be.
            apart: calls.some((back, at) => at % 3 === 2 && back),
            reach,
        };
        if (Object.isFrozen(row)) checked.set(row, n);
        return n;
    };

    // The stories told by `told` read of `edits`, their rows one after another and null after the
    // last: each with its first target and component, numbered over all of them, and how many it
    // has; and `texts`, what the rows say of a target or a component.
    const rowsRead = (told, edits) => {
        const rows = edits.length - 1,
            logical = new Float64Array(rows),
            source = new Float64Array(rows),
            targets = new Float64Array(rows + 1),
            components = new Float64Array(rows + 1),
            apart = []; // The rows with a call that belongs to another.
        let r = 0,
            standins = 0;
        const stories = told.map((story) => {
            const { id, evaluation, overset, margin = null, bytes } = story;
            const first = r,
                end = r + story.rows;
            let text = 0,
                at = story.start;
            if (end > rows) fail();
            for (; r < end; ++r) {
                const n = counts(edits[r]);
                logical[r] = text;
                source[r] = at;
                targets[r + 1] = targets[r] + n.targets;
                components[r + 1] = components[r] + n.components;
                if (n.reach > components[r] - components[first]) fail();
                if (n.apart) apart.push(r);
                standins += n.standins;
                text += n.bytes;
                at += n.next;
            }
            if (
                text !== bytes ||
                !Number.isSafeInteger(at) ||
                targets[end] - targets[first] !== story.targets
            )
                fail();
            return {
                id,
                evaluation,
                overset,
                margin,
                rows: story.rows,
                bytes,
                firstTarget: targets[first],
                targetCount: story.targets,
                firstComponent: components[first],
                componentCount: components[end] - components[first],
            };
        });
        if (r !== rows || edits[rows] !== null) fail();
        // The last of `n` whose first number, `first(k)`, is not past `i`.
        const holding = (n, first, i) => {
            let low = 0,
                high = n;
            while (high - low > 1) {
                const middle = (low + high) >> 1;
                if (first(middle) <= i) low = middle;
                else high = middle;
            }
            return low;
        };
        // The row holding number `i` of what `before` counts: the last one asked for or one beside
        // it, as a reader going on from there asks, or else found by halving.
        let last = 0;
        const rowOf = (before, i) => {
            for (let k = Math.max(last - 1, 0); k < Math.min(last + 2, rows); ++k)
                if (i >= before[k] && i < before[k + 1]) return (last = k);
            return (last = holding(rows, (k) => before[k], i));
        };
        const texts = Object.freeze({
            targets: targets[rows],
            components: components[rows],
            // Target `i`: where it starts in its story's text, and how long it is.
            target(i) {
                if (!index(i, targets[rows])) fail();
                const k = rowOf(targets, i),
                    at = 2 * (i - targets[k]);
                return [logical[k] + edits[k][2][at], edits[k][2][at + 1]];
            },
            // The story target `i` stands in, or null.
            story: (i) =>
                index(i, targets[rows])
                    ? stories[holding(stories.length, (k) => stories[k].firstTarget, i)]
                    : null,
            // The outermost call about component `i`, as the components that stand in it: from its
            // own to past the last.
            outermost(i) {
                if (!index(i, components[rows])) fail();
                for (;;) {
                    const k = rowOf(components, i),
                        calls = edits[k][3],
                        at = i - components[k];
                    let last = calls.length - 3;
                    while (calls[last] > at || calls[last] + calls[last + 1] <= at) last -= 3;
                    const self = components[k] + calls[last];
                    if (!calls[last + 2]) return [self, self + calls[last + 1]];
                    i = self - calls[last + 2];
                }
            },
            // All that shows the call of components [first, end): those, and then the calls that
            // belong to one of them and stand after them, each [first, end) too.
            shows(first, end) {
                const all = [[first, end]];
                for (const k of apart)
                    for (let at = 0; at < edits[k][3].length; at += 3) {
                        const self = components[k] + edits[k][3][at],
                            back = edits[k][3][at + 2];
                        if (!back || self < all.at(-1)[1]) continue;
                        const [from, to] = all[holding(all.length, (n) => all[n][0], self - back)];
                        if (self - back >= from && self - back < to)
                            all.push([self, self + edits[k][3][at + 1]]);
                    }
                return all;
            },
            // How many components stand in for problems.
            standins,
            // Where component `i` is written if it stands in for a problem, else null: its start
            // in the source and its length, none of this document's for one in another file.
            standin(i) {
                if (!index(i, components[rows])) return null;
                const k = rowOf(components, i),
                    held = edits[k][4] ?? NONE;
                for (let at = 0; at < held.length; at += 3)
                    if (held[at] === i - components[k])
                        return held[at + 2] ? [source[k] + held[at + 1], held[at + 2]] : [0, 0];
                return null;
            },
        });
        return { stories, texts };
    };

    // What staging and editing read of a snapshot. Null `edits` are a page's that is only looked at.
    window.litrynSnapshot = (raw) => {
        const { native } = raw ?? {};
        const selected = native?.selected === true;
        if (
            raw?.version !== 8 ||
            !Array.isArray(raw.stories) ||
            (selected && raw.stories.length !== 1) ||
            !(Array.isArray(native?.edits) || (selected && native.edits === null))
        )
            fail();
        const ids = new Set();
        for (const story of raw.stories) {
            if (
                !story ||
                !hex(story.id) ||
                (!story.id && !selected) ||
                story.id.length > 126 ||
                ids.has(story.id) ||
                !u64(story.evaluation) ||
                typeof story.overset !== 'boolean' ||
                ![undefined, 'header', 'footer'].includes(story.margin) ||
                ![story.targets, story.rows, story.bytes].every(natural) ||
                !Number.isSafeInteger(story.start)
            )
                fail();
            ids.add(story.id);
        }
        return { ...raw, ...rowsRead(raw.stories, native.edits ?? [null]) };
    };

    // What only an inspection reads: `told`, a complete file's snapshot or its publication's answer
    // (the host's inspection.json), admitted for the publication `data` was read of. One about
    // another is refused.
    window.litrynInspection = (data, told) => {
        const named = ['publication', 'evaluation', 'sourceId', 'revision', 'sourceLength'];
        if (
            told?.version !== 8 ||
            named.some((key) => told[key] !== data[key]) ||
            !Array.isArray(told.stories) ||
            told.stories.length !== data.stories.length ||
            data.stories.some((story, i) => {
                const s = told.stories[i];
                // A component is named by its number in its own story: with another count it would
                // be under another command.
                return (
                    s?.id !== story.id ||
                    s.evaluation !== story.evaluation ||
                    (data.native.edits &&
                        (s.text?.length !== 2 * story.bytes ||
                            s.components?.length !== story.componentCount))
                );
            })
        )
            throw Error('The answer is about another publication');
        if (!hex(told.source) || BigInt(told.sourceLength) !== BigInt(told.source.length / 2))
            throw Error('Source length mismatch');
        for (const story of told.stories) {
            const { text, paragraphs, items, contexts, components, mappings, calls } = story;
            if (
                !hex(text) ||
                ![paragraphs, items, contexts, components, mappings, calls].every(Array.isArray)
            )
                fail();
            const size = text.length / 2;
            let mappingEnd = 0;
            for (const p of paragraphs) {
                // Native paragraphs own disjoint ordered mapping ranges. Reject overlap before
                // traversal so hostile metadata cannot multiply work.
                if (
                    !Array.isArray(p) ||
                    p.length !== 6 ||
                    !range(p[0], p[1], size) ||
                    !range(p[2], p[3], items.length) ||
                    !range(p[4], p[5], mappings.length) ||
                    p[4] < mappingEnd
                )
                    fail();
                mappingEnd = p[4] + p[5];
                for (let i = p[4]; i < mappingEnd; ++i) {
                    const m = mappings[i];
                    if (!m || m.start < p[0] || !range(m.start - p[0], m.length, p[1])) fail();
                }
            }
            for (const t of items)
                if (
                    !Array.isArray(t) ||
                    t.length !== 4 ||
                    !range(t[0], t[1], size) ||
                    !index(t[2], contexts.length) ||
                    !natural(t[3])
                )
                    fail();
            // [call, occurrence, the component it belongs to or null, the end of those in it].
            for (const [i, c] of components.entries())
                if (
                    !Array.isArray(c) ||
                    c.length !== 4 ||
                    !index(c[0], calls.length) ||
                    !natural(c[1]) ||
                    !nullable(c[2], i) ||
                    !natural(c[3]) ||
                    c[3] <= i ||
                    c[3] > components.length
                )
                    fail();
            for (const m of mappings)
                if (
                    !m ||
                    !range(m.start, m.length, size) ||
                    !nullable(m.component, components.length) ||
                    !nullable(m.referenceCall, calls.length) ||
                    !index(m.context, contexts.length) ||
                    !natural(m.occurrence)
                )
                    fail();
            for (const c of contexts)
                if (
                    !Array.isArray(c?.suppliers) ||
                    c.suppliers.length > 64 ||
                    c.suppliers.some(
                        (s) =>
                            !Array.isArray(s) || s.length !== 4 || !nullable(s[3], contexts.length),
                    )
                )
                    fail();
        }
        return told;
    };
}
