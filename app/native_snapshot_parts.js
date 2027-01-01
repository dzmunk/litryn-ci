'use strict';
// An edit's snapshot from its parts (the producer's units, each one whole JSON value with its
// separating comma, between literal text): the skeleton is parsed with each unit a numbered
// placeholder, and each unit by itself, so a story's row that the last publication had too is not
// parsed again. Every unit is used exactly once. Anything else is parsed whole.
{
    // Section decoding preserves a verified unit object when it copies the unit intact. Hold only
    // the immutable row it says, never where that stands, a publication or a reader.
    const rows = new WeakMap();
    const rowOf = (part) => {
        const kept = rows.get(part);
        if (kept && kept.text === part.text) return kept.row;
        const row = JSON.parse(part.text.endsWith(',') ? part.text.slice(0, -1) : part.text);
        if (Array.isArray(row)) {
            row.forEach(Object.freeze);
            rows.set(part, { text: part.text, row: Object.freeze(row) });
        }
        return row;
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
        if (data?.version !== 8 || !Array.isArray(data.native?.edits))
            return JSON.parse(parts.map((p) => p.text).join(''));
        const used = new Set();
        data.native.edits = data.native.edits.map((x) => {
            if (typeof x !== 'number') return x;
            if (!Number.isSafeInteger(x) || x < 0 || x >= units.length || used.has(x)) fail();
            used.add(x);
            return rowOf(units[x]);
        });
        if (used.size !== units.length) fail();
        return data;
    };
}
