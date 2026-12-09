// Read-only independent decoder for exact native SVG metadata, old and current.
// Native packet queries remain the sole geometry/edit authority in applications.
import assert from 'node:assert/strict';
const fields = [
    'line',
    'face',
    'glyph',
    'x',
    'y',
    'size',
    'size-n',
    'size-d',
    'upem',
    'expansion-n',
    'expansion-d',
    'cluster',
    'logical-start',
    'logical-length',
];
export function decodeDraw(element) {
    const attributes = {};
    let consumed = '<use';
    for (const match of element.matchAll(/ ([a-z-]+)="([^"]*)"/g)) {
        assert(!Object.hasOwn(attributes, match[1]), 'Duplicate draw attribute');
        attributes[match[1]] = match[2];
        consumed += match[0];
    }
    assert.equal(consumed + '/>', element, 'Closed draw syntax');
    let values;
    if (Object.hasOwn(attributes, 'data-draw')) {
        assert.deepEqual(Object.keys(attributes).sort(), ['data-draw', 'href', 'transform']);
        const parts = attributes['data-draw'].split(' ');
        assert.equal(parts.shift(), '3');
        // A turned glyph adds its inline axis, and a sheared one its block axis's shear (STATUS
        // "Text on a path").
        assert(parts.length === 14 || parts.length === 16 || parts.length === 18);
        values = parts;
    } else {
        assert.deepEqual(
            Object.keys(attributes).sort(),
            ['href', 'transform', ...fields.map((f) => 'data-' + f)].sort(),
        );
        values = fields.map((f) => attributes['data-' + f]);
    }
    for (const [i, value] of values.entries()) {
        assert(
            value.length <= 20 && /^(?:0|-?[1-9][0-9]*)$/.test(value),
            'Canonical bounded integer',
        );
        const n = BigInt(value),
            signed = (i >= 3 && i <= 5) || i >= 14;
        assert(
            n >= (signed ? -(1n << 63n) : 0n) && n < (signed ? 1n << 63n : 1n << 64n),
            'Integer width',
        );
    }
    assert(/^#g[0-9]+$/.test(attributes.href));
    const number = '-?[0-9]+(?:\\.[0-9]+)?';
    assert(
        new RegExp(
            values.length >= 16
                ? `^matrix\\(${number} ${number} ${number} ${number} ${number} ${number}\\)$`
                : `^matrix\\(${number} 0 0 ${number} ${number} ${number}\\)$`,
        ).test(attributes.transform),
    );
    return { href: attributes.href, transform: attributes.transform, values };
}
// Extract exact outer SVG bytes from the native generated HTML envelope. Script
// and snapshot payloads are inert data here, not markup or executable test input.
export function renderedSvg(html) {
    assert(Buffer.byteLength(html) <= 134217728, 'Aggregate remains bounded');
    const markup = html.replace(/<script\b[^>]*>[^]*?<\/script\s*>/g, '');
    assert(!/<script\b/.test(markup), 'Closed native script envelope');
    const svgs = [];
    let depth = 0,
        start = 0;
    for (const match of markup.matchAll(/<\/?svg\b[^>]*>/g)) {
        if (match[0].startsWith('</')) {
            assert(depth > 0, 'Matched SVG close');
            if (--depth === 0) svgs.push(markup.slice(start, match.index + match[0].length));
        } else {
            if (depth++ === 0) start = match.index;
            assert(depth <= 128, 'Bounded SVG nesting');
            if (match[0].endsWith('/>') && --depth === 0) svgs.push(match[0]);
        }
    }
    assert.equal(depth, 0, 'Complete SVG pages');
    assert(svgs.length, 'Native SVG present');
    return svgs;
}
// The editor's glyph run (TEXT_DISPLAY, Glyph runs): per line a header (line, x, y, cluster,
// logical start) and its records, each fifteen decimal fields relative to the header where they
// are line, x, y, cluster and logical start, an empty field repeating the previous record's in the
// line and trailing empty ones omitted; a record may go on with a turned glyph's axis and shear, a
// text-stroke and a gradient's place in the run's data-gradients (twenty-three fields at most), of
// which the fifteen are returned. Decoded to each glyph's complete absolute fields (line,
// cluster and logical start relative to the line's frame run), bounded like a draw's: x, y and
// size signed, the rest unsigned.
export function decodeRun(element) {
    const m =
        /^<g data-lines="([0-9,;-]*)"(?: data-gradients="[0-9a-f#.; -]*")? data-glyphs="([0-9,;|-]*)"\/>$/.exec(
            element,
        );
    assert(m, 'Closed glyph run syntax');
    const canonical = (value, signed) => {
        assert(value.length <= 20 && /^(?:0|-?[1-9][0-9]*)$/.test(value), 'Canonical integer');
        const n = BigInt(value);
        assert(
            n >= (signed ? -(1n << 63n) : 0n) && n < (signed ? 1n << 63n : 1n << 64n),
            'Integer width',
        );
        return n;
    };
    const heads = m[1].split(';'),
        lines = m[2].split('|');
    assert(heads.length === lines.length, 'A header per line');
    return lines.flatMap((line, k) => {
        const head = heads[k].split(',');
        assert(head.length === 5, 'Line header width');
        const base = head.map((value, i) => canonical(value, i === 1 || i === 2));
        let previous = null;
        return line.split(';').map((record) => {
            const given = record === '' ? [] : record.split(',');
            assert(given.length <= 23 && (previous || given.length >= 15), 'Glyph record width');
            const values = previous ? previous.slice() : [];
            given.forEach((value, i) => {
                if (value === '') return assert(previous, 'Elided field has a previous glyph');
                canonical(value, (i >= 3 && i <= 5) || (i >= 15 && i <= 18));
                values[i] = value;
            });
            previous = values;
            const out = values.slice(0, 15);
            for (const [field, at] of [
                [0, 0],
                [3, 1],
                [4, 2],
                [11, 3],
                [12, 4],
            ])
                out[field] = (base[at] + BigInt(values[field])).toString();
            return out;
        });
    });
}
export function canonicalSvg(html) {
    const svgs = renderedSvg(html);
    let count = 0;
    return svgs.map((svg) =>
        svg
            .replace(/<use\b[^]*?\/>/g, (element) => {
                assert(++count <= 2000000, 'Bounded draw count');
                return JSON.stringify(decodeDraw(element));
            })
            .replace(
                /<g data-lines="[^"]*"(?: data-gradients="[^"]*")? data-glyphs="[^"]*"\/>/g,
                (element) => {
                    const glyphs = decodeRun(element);
                    count += glyphs.length;
                    assert(count <= 2000000, 'Bounded draw count');
                    return JSON.stringify(glyphs);
                },
            ),
    );
}
