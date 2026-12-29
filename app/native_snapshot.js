'use strict';
// Inspection transcript only. Native packet IDs, logical positions and source
// capabilities stay untouched. Scoped story metadata is rebased solely for the
// existing flat read-only component inspector; it never supplies edit authority.
// A complete file's snapshot is version 3 (a selected story's 2). An edit's has its head alone,
// version 7: what staging and editing the pages read, its edit targets in units that an edit
// elsewhere leaves as they are. The rest is asked for when somebody looks into the publication.

// A unit is one capture row. Its offsets count from the story's logical
// and forwarded input prefixes. A target can refer to an earlier input.
// Resolve every owner in the new story, including when a unit was copied.
window.litrynSnapshotEdits = (edits, stories) => {
    const fail = () => {
        throw Error('Invalid publication snapshot');
    };
    const natural = (n) => Number.isSafeInteger(n) && n >= 0;
    if (!Array.isArray(edits) || edits.at(-1) !== null || !Array.isArray(stories)) fail();
    const targets = [];
    let next = 0,
        components = 0;
    for (const story of stories) {
        if (
            !story ||
            !Array.isArray(story.components) ||
            !natural(story.targets) ||
            !natural(story.bytes) ||
            !natural(story.rows) ||
            story.rows > edits.length - 1 - next ||
            !Array.isArray(story.owners) ||
            !story.owners.length
        )
            fail();
        const { owners, bytes } = story;
        for (let i = 0; i < owners.length; ++i) {
            const owner = owners[i];
            if (i === 0 && owner === null) continue;
            if (
                !Array.isArray(owner) ||
                owner.length !== 2 ||
                (i === 0
                    ? owner[0] !== null
                    : !natural(owner[0]) || owner[0] >= story.components.length) ||
                typeof owner[1] !== 'string' ||
                owner[1].length > 268435456 ||
                owner[1].length % 2 ||
                /[^0-9a-f]/.test(owner[1])
            )
                fail();
        }
        let logical = 0,
            inputs = 0;
        const first = targets.length;
        for (let r = 0; r < story.rows; ++r) {
            const row = edits[next++];
            if (
                !Array.isArray(row) ||
                row.length < 2 ||
                !natural(row[0]) ||
                !natural(row[1]) ||
                row[0] > bytes - logical ||
                row[1] > owners.length - 1 - inputs
            )
                fail();
            for (let j = 2; j < row.length; ++j) {
                const t = row[j];
                if (
                    !Array.isArray(t) ||
                    t.length !== 3 ||
                    !Number.isSafeInteger(t[0]) ||
                    !natural(t[1]) ||
                    (t[2] !== null && !Number.isSafeInteger(t[2]))
                )
                    fail();
                const start = logical + t[0];
                const index = t[2] === null ? 0 : inputs + t[2] + 1;
                if (
                    !natural(start) ||
                    t[1] > bytes - start ||
                    !natural(index) ||
                    index >= owners.length ||
                    (index === 0 && t[2] !== null) ||
                    !owners[index]
                )
                    fail();
                const [component, field] = owners[index];
                targets.push([
                    start,
                    t[1],
                    component === null ? null : components + component,
                    field,
                ]);
            }
            logical += row[0];
            inputs += row[1];
        }
        if (
            targets.length - first !== story.targets ||
            logical !== bytes ||
            inputs !== owners.length - 1
        )
            fail();
        components += story.components.length;
        if (!natural(components)) fail();
    }
    if (next !== edits.length - 1) fail();
    return targets;
};
// A head with what its publication answered for it (the host's inspection.json): the snapshot a
// complete file of that publication has. An answer about another one is refused.
window.litrynSnapshotWhole = (head, answer) => {
    const named = ['publication', 'evaluation', 'sourceId', 'revision', 'sourceLength'];
    if (
        answer?.version !== 3 ||
        named.some((key) => answer[key] !== head[key]) ||
        !Array.isArray(answer.stories) ||
        answer.stories.length !== head.stories.length ||
        head.stories.some((s, i) => {
            const told = answer.stories[i];
            // Coverage names a component in its own story. A changed partition would put it
            // under another command even when the totals over all stories still agree.
            return (
                told?.id !== s.id ||
                told.evaluation !== s.evaluation ||
                told.overset !== s.overset ||
                told.targets !== s.targets ||
                (s.rows && told.text?.length !== 2 * s.bytes) ||
                told.calls?.length !== s.calls.length ||
                told.components?.length !== s.components.length ||
                s.components.some(
                    ([call, index], j) =>
                        told.components[j]?.[0] !== call || told.components[j]?.[1] !== index,
                )
            );
        })
    )
        throw Error('The answer is about another publication');
    return {
        ...head,
        version: 3,
        native: {
            ...head.native,
            edits: window.litrynSnapshotEdits(head.native.edits, head.stories),
        },
        source: answer.source,
        stories: answer.stories,
    };
};
window.litrynSnapshot = (data) => {
    if (!data || data.version === 2) return data;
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
        for (const c of story.components) {
            if (
                !Array.isArray(c) ||
                c.length !== 2 ||
                !index(c[0], story.calls.length) ||
                !integer(c[1])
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
        for (const c of story.components) flat.components.push([call + c[0], c[1]]);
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
// What staging reads of a publication's snapshot, a complete file's or an edit's: the story headers
// with their edit-target ranges, and the components and calls flattened as litrynSnapshot flattens
// them. Those are admitted here, the rest by litrynSnapshot when first asked (the component
// inspector, source excerpts). Null for a selected story's version 2, which is read whole.
window.litrynSnapshotHead = (raw) => {
    if (!raw || raw.version === 2) return null;
    const input =
        raw.version === 7
            ? {
                  ...raw,
                  native: {
                      ...raw.native,
                      edits: window.litrynSnapshotEdits(raw.native?.edits, raw.stories),
                  },
              }
            : raw;
    const fail = () => {
        throw Error('Invalid publication snapshot');
    };
    if (
        ![3, 7].includes(input.version) ||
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
        for (const c of story.components) {
            if (
                !Array.isArray(c) ||
                c.length !== 2 ||
                !index(c[0], story.calls.length) ||
                !integer(c[1])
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
        for (const c of story.components) components.push([call + c[0], c[1]]);
        for (const c of story.calls) calls.push({ ...c, story: storyIndex });
        targets += story.targets;
    }
    if (targets !== input.native.edits.length) fail();
    const { source: _source, ...kept } = input;
    return { ...kept, version: 3, stories, components, calls };
};
