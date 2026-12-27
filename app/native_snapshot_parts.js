'use strict';
// A sectioned publication's snapshot from its parts (the producer's units, each one whole JSON
// value with its separating comma, between literal text): the skeleton is parsed with each unit
// a numbered placeholder, the edit targets and the stories' components and calls are parsed now
// (litrynSnapshotHead reads them), and the bindings, chunks, contexts and source chunks by
// complete(), when first asked. Every unit is used exactly once. Anything else is parsed whole.
{
    // Section decoding preserves a verified unit object when it copies the
    // unit intact. Hold only immutable relative tuples, never offsets, a
    // publication or a reader. Rebinding starts anew for every publication.
    const targets = new WeakMap();
    const parse = (text) => JSON.parse(text.endsWith(',') ? text.slice(0, -1) : text);
    const targetUnit = (part, text) => {
        const kept = targets.get(part);
        if (kept && kept.text === text) return kept.value;
        const value = parse(text);
        if (
            Array.isArray(value) &&
            value.every(
                (t) =>
                    Array.isArray(t) &&
                    t.length === 4 &&
                    Number.isSafeInteger(t[0]) &&
                    Number.isSafeInteger(t[1]) &&
                    (t[2] === null || Number.isSafeInteger(t[2])) &&
                    typeof t[3] === 'string',
            )
        ) {
            for (const t of value) Object.freeze(t);
            targets.set(part, { text, value: Object.freeze(value) });
        }
        return value;
    };
    window.litrynSnapshotParts = (parts) => {
        const fail = () => {
            throw Error('Invalid publication snapshot');
        };
        if (!Array.isArray(parts) || parts.some((p) => typeof p?.text !== 'string')) fail();
        const whole = () => {
            const data = JSON.parse(parts.map((p) => p.text).join(''));
            return { data, complete: () => data };
        };
        const units = [],
            texts = [];
        const skeleton = parts
            .map((p) => {
                if (!p.unit || !p.text) return p.text;
                const comma = p.text.endsWith(',');
                units.push(p);
                texts.push(p.text);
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
        const value = (x, target = false) => {
            if (typeof x !== 'number') return x;
            if (!Number.isSafeInteger(x) || x < 0 || x >= units.length || used.has(x)) fail();
            used.add(x);
            return target ? targetUnit(units[x], texts[x]) : parse(texts[x]);
        };
        data.native.edits = data.native.edits.map((x) => (x === null ? null : value(x, true)));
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
}
