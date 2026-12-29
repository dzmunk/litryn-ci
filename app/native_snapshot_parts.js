'use strict';
// An edit's snapshot from its parts (the producer's units, each one whole JSON value with its
// separating comma, between literal text): the skeleton is parsed with each unit a numbered
// placeholder, and each unit by itself, so one of edit targets that the last publication had too is
// not parsed again. Every unit is used exactly once. Anything else is parsed whole.
{
    // Section decoding preserves a verified unit object when it copies the
    // unit intact. Hold only immutable relative tuples, never offsets, a
    // publication or a reader. Rebinding starts anew for every publication.
    const targets = new WeakMap();
    const parse = (text) => JSON.parse(text.endsWith(',') ? text.slice(0, -1) : text);
    const targetUnit = (part) => {
        const kept = targets.get(part);
        if (kept && kept.text === part.text) return kept.value;
        const value = parse(part.text);
        if (
            Array.isArray(value) &&
            value.length >= 2 &&
            Number.isSafeInteger(value[0]) &&
            Number.isSafeInteger(value[1]) &&
            value.every(
                (t, i) =>
                    i < 2 ||
                    (Array.isArray(t) &&
                        t.length === 3 &&
                        Number.isSafeInteger(t[0]) &&
                        Number.isSafeInteger(t[1]) &&
                        (t[2] === null || Number.isSafeInteger(t[2]))),
            )
        ) {
            for (let i = 2; i < value.length; ++i) Object.freeze(value[i]);
            targets.set(part, { text: part.text, value: Object.freeze(value) });
        }
        return value;
    };
    window.litrynSnapshotParts = (parts) => {
        const fail = () => {
            throw Error('Invalid publication snapshot');
        };
        if (!Array.isArray(parts) || parts.some((p) => typeof p?.text !== 'string')) fail();
        const units = [];
        const skeleton = parts
            .map((p) => {
                if (!p.unit || !p.text) return p.text;
                units.push(p);
                return String(units.length - 1) + (p.text.endsWith(',') ? ',' : '');
            })
            .join('');
        let data = null;
        try {
            data = JSON.parse(skeleton);
        } catch {
            /* A unit is not a value of its own. */
        }
        if (
            data?.version !== 7 ||
            !Array.isArray(data.stories) ||
            !Array.isArray(data.native?.edits)
        )
            return JSON.parse(parts.map((p) => p.text).join(''));
        const used = new Set();
        const value = (x, read) => {
            if (typeof x !== 'number') return x;
            if (!Number.isSafeInteger(x) || x < 0 || x >= units.length || used.has(x)) fail();
            used.add(x);
            return read(units[x]);
        };
        data.native.edits = data.native.edits.map((x) => value(x, targetUnit));
        for (const story of data.stories) {
            if (!story) fail();
            story.components = value(story.components, (p) => parse(p.text));
            story.calls = value(story.calls, (p) => parse(p.text));
        }
        if (used.size !== units.length) fail();
        return data;
    };
}
