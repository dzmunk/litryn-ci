'use strict';
// Inspection transcript only. Native packet IDs, logical positions and source
// capabilities stay untouched. Scoped story metadata is rebased solely for the
// existing flat read-only component inspector; it never supplies edit authority.
// Snapshot 6 travels as position-relative units with bindings per unit, so a keystroke does
// not resend global offsets: each story's bindings and the edit targets are lists of units
// (arrays of entries) ending with null, each entry written less the one before it, and its
// contexts are units of contexts ending with null, a supplier's basis in its own unit written as
// -(1 + its place in that unit). This rebinds it to the version 3 form the reader admits below.
{
    const snapshotFail = () => {
        throw Error('Invalid publication snapshot');
    };
    // base + relative, exactly: a u64 base, a signed decimal string or number.
    const snapshotAdd = (base, relative) => {
        const sum = Number(base) + Number(relative);
        return Number.isSafeInteger(sum) ? String(sum) : String(BigInt(base) + BigInt(relative));
    };
    // The entries of a list of units ending with null, in order.
    const snapshotUnits = (units) => {
        if (!Array.isArray(units) || units.at(-1) !== null) snapshotFail();
        const entries = [];
        for (const unit of units.slice(0, -1)) {
            if (!Array.isArray(unit) || !unit.length) snapshotFail();
            for (const entry of unit) entries.push(entry);
        }
        return entries;
    };
    // Edit targets in units, each start relative to the previous target's end, as absolute targets;
    // a list not ending with null is already absolute and is returned as it is.
    window.litrynSnapshotEdits = (edits) => {
        if (!Array.isArray(edits) || edits.at(-1) !== null) return edits;
        let end = 0;
        return snapshotUnits(edits).map((t) => {
            if (!Array.isArray(t) || !Number.isSafeInteger(t[0]) || !Number.isSafeInteger(t[1]))
                snapshotFail();
            const start = end + t[0];
            end = start + t[1];
            return [start, ...t.slice(1)];
        });
    };
    window.litrynExpandSnapshot = (data) => {
        if (!data || data.version !== 6) return data;
        const fail = snapshotFail;
        // Each list ends with null; the input is not changed (a staged snapshot outlives one read).
        if (!Array.isArray(data.sourceChunks) || data.sourceChunks.at(-1) !== null) fail();
        const add = snapshotAdd;
        const stories = data.stories?.map((story) => {
            const bindings = [];
            let base = ['0', 0, 0, 0];
            for (const b of snapshotUnits(story.bindings)) {
                if (
                    !Array.isArray(b) ||
                    b.length !== 4 ||
                    b.slice(1).some((n) => !Number.isSafeInteger(n))
                )
                    fail();
                base = [add(base[0], b[0]), base[1] + b[1], base[2] + b[2], base[3] + b[3]];
                bindings.push(base);
            }
            if (
                !Array.isArray(bindings) ||
                !Array.isArray(story.chunks) ||
                story.chunks.at(-1) !== null ||
                bindings.length !== story.chunks.length - 1
            )
                fail();
            const chunks = story.chunks.slice(0, -1);
            const text = [],
                paragraphs = [],
                items = [],
                mappings = [];
            let logical = 0;
            chunks.forEach((chunk, at) => {
                const [source, occurrence, construction, context] = bindings[at];
                if (typeof chunk?.t !== 'string') fail();
                const firstItem = items.length,
                    firstMapping = mappings.length;
                if (chunk.p)
                    paragraphs.push([
                        logical + chunk.p[0],
                        chunk.p[1],
                        firstItem + chunk.p[2],
                        chunk.p[3],
                        firstMapping + chunk.p[4],
                        chunk.p[5],
                    ]);
                for (const i of chunk.i) items.push([logical + i[0], i[1], context + i[2], i[3]]);
                for (const m of chunk.m)
                    mappings.push({
                        start: logical + m[0],
                        length: m[1],
                        component: m[2],
                        domain: m[3],
                        occurrence: occurrence + m[4],
                        referenceCall: m[5],
                        construction: construction + m[6],
                        context: context + m[7],
                        // A source position (authored text, domain 0, or source trivia, 2)
                        // is written less its chunk's base; a generated origin as it is.
                        source: [add(m[3] === 0 || m[3] === 2 ? source : '0', m[8]), m[9]],
                        generated: [m[10], m[11]],
                    });
                text.push(chunk.t);
                logical += chunk.t.length / 2;
            });
            const contexts = [];
            for (const unit of story.contexts?.at?.(-1) === null
                ? story.contexts.slice(0, -1)
                : fail()) {
                if (!Array.isArray(unit) || !unit.length) fail();
                const first = contexts.length;
                for (const context of unit) {
                    if (!Array.isArray(context?.suppliers)) fail();
                    contexts.push({
                        ...context,
                        suppliers: context.suppliers.map((s) => {
                            if (!Array.isArray(s) || s.length !== 4) fail();
                            const b = s[3];
                            if (b === null || (Number.isSafeInteger(b) && b >= 0)) return s;
                            if (!Number.isSafeInteger(b) || first - b - 1 >= contexts.length)
                                fail();
                            return [s[0], s[1], s[2], first - b - 1];
                        }),
                    });
                }
            }
            const { bindings: _bindings, chunks: _chunks, ...kept } = story;
            return { ...kept, text: text.join(''), paragraphs, items, mappings, contexts };
        });
        const { sourceChunks, ...kept } = data;
        return {
            ...kept,
            version: 3,
            native: { ...data.native, edits: window.litrynSnapshotEdits(data.native?.edits) },
            source: sourceChunks.slice(0, -1).join(''),
            stories,
        };
    };
}
window.litrynSnapshot = (input) => {
    if (!input || input.version === 2) return input;
    const data = window.litrynExpandSnapshot(input);
    const fail = () => {
        throw Error('Invalid publication snapshot');
    };
    if (data.version !== 3 || !Array.isArray(data.stories)) fail();
    const integer = (n) => Number.isSafeInteger(n) && n >= 0;
    const range = (start, length, total) =>
        integer(start) && integer(length) && start <= total && length <= total - start;
    const hex = (text) =>
        typeof text === 'string' &&
        text.length <= 268435456 &&
        text.length % 2 === 0 &&
        !/[^0-9a-f]/.test(text);
    const index = (i, n) => integer(i) && i < n;
    const nullable = (i, n) => i === null || index(i, n);
    const u64 = (value) =>
        typeof value === 'string' &&
        /^[1-9][0-9]{0,19}$/.test(value) &&
        BigInt(value) <= 18446744073709551615n;
    const keys = ['paragraphs', 'items', 'contexts', 'components', 'mappings', 'calls'];
    const flat = Object.fromEntries(keys.map((k) => [k, []]));
    const totals = Object.fromEntries(keys.map((k) => [k, 0]));
    const ids = new Set(),
        texts = [],
        stories = [];
    let bytes = 0,
        targets = 0;
    if (!Array.isArray(data.native?.edits)) fail();
    // Complete shape/range admission precedes any reader construction or DOM work.
    for (const story of data.stories) {
        if (
            !story ||
            !hex(story.id) ||
            !story.id.length ||
            story.id.length > 126 ||
            ids.has(story.id) ||
            !u64(story.evaluation) ||
            typeof story.overset !== 'boolean' ||
            !hex(story.text)
        )
            fail();
        ids.add(story.id);
        const size = story.text.length / 2;
        if (
            !Number.isSafeInteger(size + bytes) ||
            !range(targets, story.targets, data.native.edits.length)
        )
            fail();
        for (const key of keys) {
            if (!Array.isArray(story[key])) fail();
        }
        let mappingEnd = 0;
        for (const p of story.paragraphs) {
            if (
                !Array.isArray(p) ||
                p.length !== 6 ||
                !range(p[0], p[1], size) ||
                !range(p[2], p[3], story.items.length) ||
                !range(p[4], p[5], story.mappings.length)
            )
                fail();
            // Native paragraphs own disjoint ordered mapping ranges. Reject
            // overlap before traversal so hostile metadata cannot multiply work.
            if (p[4] < mappingEnd) fail();
            mappingEnd = p[4] + p[5];
            for (let i = p[4]; i < mappingEnd; ++i) {
                const m = story.mappings[i];
                if (!m || m.start < p[0] || !range(m.start - p[0], m.length, p[1])) fail();
            }
        }
        for (const t of story.items) {
            if (
                !Array.isArray(t) ||
                t.length !== 4 ||
                !range(t[0], t[1], size) ||
                !index(t[2], story.contexts.length) ||
                !integer(t[3])
            )
                fail();
        }
        for (const [i, c] of story.components.entries()) {
            if (
                !Array.isArray(c) ||
                c.length !== 5 ||
                !index(c[0], story.calls.length) ||
                !nullable(c[1], i) ||
                !integer(c[2]) ||
                c[2] > i ||
                !integer(c[3]) ||
                c[3] <= i ||
                c[3] > story.components.length ||
                !integer(c[4])
            )
                fail();
        }
        for (const m of story.mappings) {
            if (
                !m ||
                !range(m.start, m.length, size) ||
                !nullable(m.component, story.components.length) ||
                !nullable(m.referenceCall, story.calls.length) ||
                !index(m.context, story.contexts.length) ||
                !integer(m.occurrence)
            )
                fail();
        }
        for (const c of story.contexts) {
            if (!c || !Array.isArray(c.suppliers) || c.suppliers.length > 64) fail();
            for (const supplier of c.suppliers) {
                if (
                    !Array.isArray(supplier) ||
                    supplier.length !== 4 ||
                    !nullable(supplier[3], story.contexts.length)
                )
                    fail();
            }
        }
        for (let i = targets; i < targets + story.targets; ++i) {
            const t = data.native.edits[i];
            if (
                !Array.isArray(t) ||
                t.length !== 4 ||
                !range(t[0], t[1], size) ||
                !(
                    t[2] === null ||
                    (integer(t[2]) &&
                        t[2] >= totals.components &&
                        t[2] - totals.components < story.components.length)
                ) ||
                !hex(t[3])
            )
                fail();
        }
        stories.push({
            id: story.id,
            evaluation: story.evaluation,
            overset: story.overset,
            firstParagraph: totals.paragraphs,
            paragraphCount: story.paragraphs.length,
            firstComponent: totals.components,
            componentCount: story.components.length,
            firstTarget: targets,
            targetCount: story.targets,
            transcriptBase: bytes,
        });
        targets += story.targets;
        bytes += size;
        for (const key of keys) totals[key] += story[key].length;
    }
    if (targets !== data.native.edits.length) fail();
    for (const [storyIndex, story] of data.stories.entries()) {
        const base = stories[storyIndex].transcriptBase,
            item = flat.items.length,
            mapping = flat.mappings.length,
            context = flat.contexts.length,
            component = flat.components.length,
            call = flat.calls.length;
        texts.push(story.text);
        for (const p of story.paragraphs)
            flat.paragraphs.push([base + p[0], p[1], item + p[2], p[3], mapping + p[4], p[5]]);
        for (const t of story.items) flat.items.push([base + t[0], t[1], context + t[2], t[3]]);
        for (const c of story.contexts)
            flat.contexts.push({
                ...c,
                suppliers: c.suppliers.map((s) => [
                    s[0],
                    s[1],
                    s[2],
                    s[3] === null ? null : context + s[3],
                ]),
            });
        for (const c of story.components)
            flat.components.push([
                call + c[0],
                c[1] === null ? null : component + c[1],
                component + c[2],
                component + c[3],
                c[4],
            ]);
        for (const m of story.mappings)
            flat.mappings.push({
                ...m,
                start: base + m.start,
                component: m.component === null ? null : component + m.component,
                context: context + m.context,
                referenceCall: m.referenceCall === null ? null : call + m.referenceCall,
                story: storyIndex,
                localStart: m.start,
            });
        for (const c of story.calls) flat.calls.push({ ...c, story: storyIndex });
    }
    return { ...data, ...flat, text: texts.join(''), stories };
};
// What staging reads of a complete publication's snapshot (version 3 or 6), without its stories'
// text, items, mappings, contexts or source: the story headers with their edit-target ranges, and
// the components and calls flattened as litrynSnapshot flattens them. Those are admitted here;
// the rest is admitted by litrynSnapshot when first asked (the component inspector, source
// excerpts). Null for a selected story's version 2, which is read whole.
window.litrynSnapshotHead = (raw) => {
    if (!raw || raw.version === 2) return null;
    const input =
        raw.version === 6
            ? {
                  ...raw,
                  native: { ...raw.native, edits: window.litrynSnapshotEdits(raw.native?.edits) },
              }
            : raw;
    const fail = () => {
        throw Error('Invalid publication snapshot');
    };
    if (
        ![3, 6].includes(input.version) ||
        !Array.isArray(input.stories) ||
        !Array.isArray(input.native?.edits)
    )
        fail();
    const integer = (n) => Number.isSafeInteger(n) && n >= 0;
    const index = (i, n) => integer(i) && i < n;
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
    const ids = new Set(),
        stories = [],
        components = [],
        calls = [];
    let targets = 0;
    for (const [storyIndex, story] of input.stories.entries()) {
        if (
            !story ||
            !hex(story.id) ||
            !story.id.length ||
            story.id.length > 126 ||
            ids.has(story.id) ||
            !u64(story.evaluation) ||
            typeof story.overset !== 'boolean' ||
            !integer(story.targets) ||
            story.targets > input.native.edits.length - targets ||
            !Array.isArray(story.components) ||
            !Array.isArray(story.calls)
        )
            fail();
        ids.add(story.id);
        for (const [i, c] of story.components.entries()) {
            if (
                !Array.isArray(c) ||
                c.length !== 5 ||
                !index(c[0], story.calls.length) ||
                !nullable(c[1], i) ||
                !integer(c[2]) ||
                c[2] > i ||
                !integer(c[3]) ||
                c[3] <= i ||
                c[3] > story.components.length ||
                !integer(c[4])
            )
                fail();
        }
        const component = components.length,
            call = calls.length;
        stories.push({
            id: story.id,
            evaluation: story.evaluation,
            overset: story.overset,
            firstComponent: component,
            componentCount: story.components.length,
            firstTarget: targets,
            targetCount: story.targets,
        });
        for (const c of story.components)
            components.push([
                call + c[0],
                c[1] === null ? null : component + c[1],
                component + c[2],
                component + c[3],
                c[4],
            ]);
        for (const c of story.calls) calls.push({ ...c, story: storyIndex });
        targets += story.targets;
    }
    if (targets !== input.native.edits.length) fail();
    const { sourceChunks: _sourceChunks, stories: _stories, ...kept } = input;
    return { ...kept, version: 3, stories, components, calls };
};
// A sectioned publication's snapshot from its parts (the producer's units, each one whole JSON
// value with its separating comma, between literal text): the skeleton is parsed with each unit
// a numbered placeholder, the edit targets and the stories' components and calls are parsed now
// (litrynSnapshotHead reads them), and the bindings, chunks, contexts and source chunks by
// complete(), when first asked. Every
// unit is used exactly once. Anything else is parsed whole.
window.litrynSnapshotParts = (parts) => {
    const fail = () => {
        throw Error('Invalid publication snapshot');
    };
    if (!Array.isArray(parts) || parts.some((p) => typeof p?.text !== 'string')) fail();
    const whole = () => {
        const data = JSON.parse(parts.map((p) => p.text).join(''));
        return { data, complete: () => data };
    };
    const units = [];
    const skeleton = parts
        .map((p) => {
            if (!p.unit || !p.text) return p.text;
            const comma = p.text.endsWith(',');
            units.push(comma ? p.text.slice(0, -1) : p.text);
            return String(units.length - 1) + (comma ? ',' : '');
        })
        .join('');
    let data;
    try {
        data = JSON.parse(skeleton);
    } catch {
        return whole();
    }
    if (!units.length) return { data, complete: () => data };
    if (
        data?.version !== 6 ||
        !Array.isArray(data.stories) ||
        !Array.isArray(data.sourceChunks) ||
        !Array.isArray(data.native?.edits)
    )
        return whole();
    const used = new Set();
    const value = (x) => {
        if (typeof x !== 'number') return x;
        if (!Number.isSafeInteger(x) || x < 0 || x >= units.length || used.has(x)) fail();
        used.add(x);
        return JSON.parse(units[x]);
    };
    data.native.edits = data.native.edits.map((x) => (x === null ? null : value(x)));
    for (const story of data.stories) {
        if (!story) fail();
        story.components = value(story.components);
        story.calls = value(story.calls);
    }
    let done = false;
    const complete = () => {
        if (done) return data;
        for (const story of data.stories) {
            if (!Array.isArray(story.chunks)) fail();
            if (!Array.isArray(story.bindings)) fail();
            story.bindings = story.bindings.map((x) => (x === null ? null : value(x)));
            story.chunks = story.chunks.map((x) => (x === null ? null : value(x)));
            if (!Array.isArray(story.contexts)) fail();
            story.contexts = story.contexts.map((x) => (x === null ? null : value(x)));
        }
        data.sourceChunks = data.sourceChunks.map((x) => (x === null ? null : value(x)));
        if (used.size !== units.length) fail();
        done = true;
        return data;
    };
    return { data, complete };
};
