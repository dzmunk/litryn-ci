'use strict';
// An edit's snapshot from its parts (the producer's units, each one whole JSON value with its
// separating comma, between literal text). The units follow one another, so the text is parsed
// with one number in their place, and each unit by itself: a story's row that the last publication
// had too is not parsed again. Anything else is parsed whole.
{
    // Section decoding preserves a verified unit object when it copies the unit intact. Hold only
    // the immutable row it says, never where that stands, a publication or a reader.
    const rowsOf = window.litrynReadOnce((part) => {
        const row = JSON.parse(part.text.endsWith(',') ? part.text.slice(0, -1) : part.text);
        if (Array.isArray(row)) row.forEach(Object.freeze);
        return Object.freeze(row);
    });
    const isUnit = (part) => part.unit && part.text !== '';
    window.litrynSnapshotParts = (parts) => {
        const fail = () => {
            throw Error('Invalid publication snapshot');
        };
        if (!Array.isArray(parts) || parts.some((p) => typeof p?.text !== 'string')) fail();
        const whole = () => JSON.parse(parts.map((p) => p.text).join(''));
        const from = parts.findIndex(isUnit),
            to = parts.findLastIndex(isUnit) + 1;
        if (from < 0) return whole();
        const units = parts.slice(from, to),
            text = (some) => some.map((p) => p.text).join('');
        if (!units.every((p, i) => isUnit(p) && (i === units.length - 1 || p.text.endsWith(','))))
            return whole();
        let data = null;
        try {
            data = JSON.parse(
                `${text(parts.slice(0, from))}0${units.at(-1).text.endsWith(',') ? ',' : ''}` +
                    text(parts.slice(to)),
            );
        } catch {
            /* The units are not values of their own. */
        }
        const edits = data?.native?.edits;
        if (data?.version !== 8 || !Array.isArray(edits)) return whole();
        const at = edits.indexOf(0);
        if (at < 0 || edits.some((x, i) => typeof x === 'number' && i !== at)) fail();
        data.native.edits = edits.slice(0, at).concat(rowsOf(units), edits.slice(at + 1));
        return data;
    };
}
