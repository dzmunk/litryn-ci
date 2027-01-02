// Exact paint partition/resource identity and the editor's glyph runs; no geometry or source
// planner.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import v8 from 'node:v8';
import vm from 'node:vm';
const window = {};
const paintReader = async (window) => {
    for (const name of ['same_ends', 'presentation_reuse'])
        vm.runInNewContext(await fs.readFile(`app/native_${name}.js`, 'utf8'), { window });
    return window;
};
await paintReader(window);
// Producer names are g<face * 2^32 + glyph>: face 1, glyph 2.
const g12 = 'g4294967298';
const defs = `<svg width="0"><defs><path id="${g12}" d="M1 2L3 4"/></defs></svg>`;
const page = (n, body) =>
    `<section data-page="${n}" data-resource="1"><svg class="page" width="576">${body}</svg></section>`;
// line face glyph x y size size-n size-d upem expansion-n expansion-d cluster start length color
const fields0 = ['0', '1', '2', '-3', '4', '5', '1', '6', '2048', '1', '1', '0', '0', '1', '0'];
// One line of records under a header of zeros: its relative fields are then the absolute ones.
const line = (text, table) =>
    `<g data-lines="0,0,0,0,0"${table === undefined ? '' : ` data-gradients="${table}"`} data-glyphs="${text}"/>`;
const run = (...records) => line(records.join(';'));
const use = run(fields0.join(','));
const source = defs + page(0, use) + page(1, use);
const parts = window.litrynPaintParts(source);
assert.equal(parts.definitions, defs);
assert.equal(parts.pages.length, 2);
assert.equal(
    parts.definitions + parts.pages.map((p) => p.before + p.paint + p.after).join(''),
    source,
);
assert.equal(parts.pages[0].paint, use);
const paths = window.litrynPaintResources(defs);
assert.equal(paths.get(g12), `<path id="${g12}" d="M1 2L3 4"/>`);
assert.notEqual(
    window.litrynPaintResources(defs.replace('M1', 'M2')).get(g12),
    paths.get(g12),
    'Glyph ID alone never proves outline identity',
);
// The same partition from the producer's units: the page's svg element is one unit, keyed.
{
    const head = '<header>h</header><main><article id="document" class="x">',
        tail = '</article></main><aside>a</aside>';
    const svg = (n) => page(n, use).slice(page(n, use).indexOf('<svg'), -'</section>'.length);
    const units = [
        { key: '', text: head },
        { key: 'd', text: defs },
        { key: '', text: '<section data-page="0" data-resource="1">' },
        { key: 'p0', text: svg(0) },
        { key: '', text: '</section><section data-page="1" data-resource="1">' },
        { key: 'p1', text: svg(1) },
        { key: '', text: '</section>' + tail },
    ];
    const fromUnits = window.litrynPaintUnits(units);
    assert.equal(fromUnits.head, head);
    assert.equal(fromUnits.tail, tail);
    assert.equal(fromUnits.definitions, defs);
    assert.equal(fromUnits.definitionsKey, 'd');
    assert.equal(
        JSON.stringify(fromUnits.pages.map(({ before, paint, after }) => [before, paint, after])),
        JSON.stringify(parts.pages.map(({ before, paint, after }) => [before, paint, after])),
    );
    assert.equal(fromUnits.pages.map((p) => p.key).join(), 'p0,p1');
    // Anything else is read whole: no page unit, pages out of order, text past the last page.
    for (const bad of [
        units.filter((u) => !u.key.startsWith('p')),
        [units[0], units[1], units[4], units[5], units[2], units[3], units[6]],
        [...units.slice(0, -1), { key: '', text: '</section><p></p>' + tail }],
        [...units.slice(0, 3), { key: 'p0', text: svg(0) + ' ' }, ...units.slice(4)],
        null,
    ])
        assert.equal(window.litrynPaintUnits(bad), null);
}
// An edit's units are the last publication's but for a few: read after any others they say what
// they say read alone, and a page whose units and place stand is the very page it was.
{
    const unit = (text, kind = 1, key = text) => Object.freeze({ key, text, kind });
    let made = 0,
        seed = 7;
    const below = (n) => (seed = (seed * 48271) % 2147483647) % n,
        line = () => unit(`<g>line ${++made}</g>`, 5),
        page = (lines) => ({
            lead: unit(`<svg class="page" id="p${++made}">`),
            lines: Array.from({ length: lines }, line),
            end: unit('</svg>'),
        });
    const gaps = new Map(),
        gap = (text) => gaps.get(text) ?? gaps.set(text, unit(text, 0, '')).get(text),
        open = (i) => `<section data-page="${i}" data-resource="1">`,
        front = gap('<main><article id="document">'),
        outlines = unit('<defs></defs>', 0);
    const listed = (pages) => [
        gap(`<header>${++made}</header>`),
        front,
        outlines,
        gap(open(0)),
        ...pages.flatMap((p, i) => [
            p.lead,
            ...p.lines,
            p.end,
            gap('</section>' + (i < pages.length - 1 ? open(i + 1) : '</article></main>')),
        ]),
    ];
    const said = ({ head, tail, definitions, definitionsKey, pages }) =>
        JSON.stringify([head, tail, definitions, definitionsKey, pages]);
    const pages = Array.from({ length: 6 }, () => page(4));
    let shown = window.litrynPaintUnits(listed(pages)),
        kept = 0;
    for (let k = 0; k < 400; k++) {
        const was = [...pages],
            at = below(pages.length);
        if (k % 4 === 0 && pages.length < 12) pages.splice(at, 0, page(below(5)));
        else if (k % 4 === 1 && pages.length > 1) pages.splice(at, 1);
        else {
            const lines = [...pages[at].lines];
            lines.splice(below(lines.length + 1), below(2), ...(below(2) ? [line()] : []));
            pages[at] = { ...pages[at], lines };
        }
        const units = listed(pages),
            next = window.litrynPaintUnits(units),
            alone = (await paintReader({})).litrynPaintUnits(units);
        assert.equal(said(next), said(alone), `edit ${k}`);
        pages.forEach((p, i) => {
            const last = i === pages.length - 1 || i === was.length - 1;
            if (p !== was[i] || (last && pages.length !== was.length)) return;
            assert.equal(next.pages[i], shown.pages[i], `page ${i} at edit ${k}`);
            kept++;
        });
        shown = next;
    }
    assert(kept > 800, `${kept} pages kept`);
}
assert.equal(window.litrynPaintParts(defs).pages.length, 0);
assert.equal(
    window.litrynPaintParts(defs + Array.from({ length: 1001 }, (_, i) => page(i, '')).join(''))
        .pages.length,
    1001,
);
for (const bad of [
    null,
    defs + page(1, use),
    source.slice(0, -1),
    defs + '<section data-page="0"><svg></svg></section>',
])
    assert.throws(() => window.litrynPaintParts(bad));
assert.throws(() => window.litrynPaintResources(defs + defs), /Duplicate native outline/);
// Names follow face/glyph, not first use: any unique order is admitted.
assert.deepEqual(
    [...window.litrynPaintResources(defs.replace(g12, 'g9') + defs).keys()],
    ['g9', g12],
);
assert.equal(window.litrynPaintResources(defs.replace(g12, 'g01')).size, 0);
console.log('PASS exact paint partitions, resource identity, malformed and size controls');

// Independent decoding of a run (OUTPUT, Glyph runs): fifteen decimal fields per glyph,
// then a turned glyph's inline axis (two more, zero when not written on a line's first glyph) and
// its block axis's shear from the rotation (two more again, zero likewise; a shear needs an axis),
// then a text-stroke's width, colour and join (three more, zero likewise: no stroke), then a
// gradient colour's place in the run's table (one more, zero likewise: none), an empty
// field repeating the previous glyph's, trailing empty fields omitted; only x, y, size, the axis
// and the shear signed; face nonzero, face and glyph below 2^32; size nonnegative; em and
// expansion nonzero; color at most COLOR_SET | 0xffffff; a stroke's colour likewise and its join
// at most 2, both zero without a width; a gradient's place within the table; the glyph matrix
// within 10^6. The table: `;` between shades, each 0 (linear) and x1 y1 x2 y2, or 1 (radial) and
// cx cy r, in page inches, then two or more stops, each an offset from 0 to 1 and #rrggbb.
const shades = (table) => {
    if (table === undefined) return [];
    const scalar = /^-?(?:0|[1-9][0-9]{0,6})\.[0-9]{9}$/;
    const out = [];
    for (const entry of table.split(';')) {
        const p = entry.split(' ');
        if (p[0] !== '0' && p[0] !== '1') return null;
        const size = p[0] === '1' ? 3 : 4,
            count = Number(p[size + 1]);
        if (!Number.isInteger(count) || count < 2 || p.length !== size + 2 + 2 * count) return null;
        if (!p.slice(1, size + 1).every((v) => scalar.test(v))) return null;
        const stops = [];
        for (let k = 0; k < count; k++) {
            const at = p[size + 2 + 2 * k],
                color = p[size + 3 + 2 * k];
            if (!scalar.test(at) || Number(at) < 0 || Number(at) > 1) return null;
            if (!/^#[0-9a-f]{6}$/.test(color)) return null;
            stops.push([Number(at), color]);
        }
        out.push({ radial: p[0] === '1', geometry: p.slice(1, size + 1).map(Number), stops });
    }
    return out;
};
const reference = (text, table) => {
    const draws = [];
    const table_ = shades(table);
    if (!table_) return null;
    let previous = null;
    for (const record of text.split(';')) {
        const given = record === '' ? [] : record.split(',');
        if (
            given.length > 23 ||
            (!previous && ![15, 17, 19, 22, 23].includes(given.length)) ||
            (given.length > 15 && given[given.length - 1] === '')
        )
            return null;
        const fields = previous ? previous.slice() : [];
        if (!previous) for (let i = 15; i < 23; i++) fields[i] = '0';
        for (let i = 0; i < given.length; i++) {
            if (given[i] === '') {
                if (!previous) return null;
                continue;
            }
            const signed = (i >= 3 && i <= 5) || (i >= 15 && i <= 18);
            const digits = signed && given[i].startsWith('-') ? given[i].slice(1) : given[i];
            if (!/^[0-9]+$/.test(digits) || (digits.length > 1 && digits[0] === '0')) return null;
            if (signed && given[i] === '-0') return null;
            const max = signed
                ? given[i].startsWith('-')
                    ? 2n ** 63n
                    : 2n ** 63n - 1n
                : 2n ** 64n * 10n;
            if (BigInt(digits) > max || digits.length > 20) return null;
            fields[i] = given[i];
        }
        const n = fields.map((f) => BigInt(f));
        if (n[1] === 0n || n[1] >= 2n ** 32n || n[2] >= 2n ** 32n) return null;
        if (n[5] < 0n || n[8] === 0n || n[9] === 0n || n[10] === 0n || n[14] > 0x1ffffffn)
            return null;
        const sy = Number(n[5]) / 2 ** 32 / Number(n[8]);
        const sx = (sy * Number(n[9])) / Number(n[10]);
        const tx = Number(n[15]) / 2 ** 32,
            ty = Number(n[16]) / 2 ** 32,
            turned = n[15] !== 0n || n[16] !== 0n,
            sheared = n[17] !== 0n || n[18] !== 0n;
        if (sheared && !turned) return null;
        if (n[19] === 0n ? n[20] !== 0n || n[21] !== 0n : n[20] > 0x1ffffffn || n[21] > 2n)
            return null;
        if (n[22] > BigInt(table_.length)) return null;
        // The block axis (c, d) is (-ty, tx) plus the shear; the matrix (sx a, sx b, -sy c, -sy d).
        const matrix = [
            turned ? sx * tx : sx,
            turned ? sx * ty : 0,
            turned ? (sheared ? (sy * Number(n[16] - n[17])) / 2 ** 32 : sy * ty) : 0,
            turned ? (sheared ? (-sy * Number(n[15] + n[18])) / 2 ** 32 : -sy * tx) : -sy,
            Number(n[3]) / 2 ** 32,
            Number(n[4]) / 2 ** 32,
        ];
        if (matrix.some((v) => !Number.isFinite(v) || Math.abs(v) > 1e6)) return null;
        draws.push({
            id: 'g' + ((n[1] << 32n) + n[2]).toString(),
            fields: fields.slice(0, 15),
            matrix,
            stroke: n[19]
                ? {
                      width: Number(n[19]) / 2 ** 32,
                      color: '#' + (n[20] & 0xffffffn).toString(16).padStart(6, '0'),
                      join: ['miter', 'round', 'bevel'][Number(n[21])],
                  }
                : null,
            gradient: n[22] ? table_[Number(n[22]) - 1] : null,
        });
        previous = fields;
    }
    return draws;
};
const bankFor = (draws) =>
    new Map((draws || []).map((d) => [d.id, `<path id="${d.id}" d="M0 0L1 1"/>`]));
let cases = 0;
const checkRun = (text, accepted, table) => {
    const expected = reference(text, table);
    if (accepted !== undefined) assert.equal(!!expected, accepted, JSON.stringify(text));
    const actual = () =>
        window.litrynVisualPaint(
            { ...parts.pages[0], paint: line(text, table) },
            expected ? bankFor(expected) : paths,
        );
    if (!expected) assert.throws(actual, undefined, JSON.stringify(text));
    else {
        const visual = actual();
        assert.equal(visual.skeleton, '<g data-glyphs=""/>');
        assert.equal(visual.viewport, '<svg class="page" width="576">');
        assert.deepEqual(
            JSON.parse(
                JSON.stringify(
                    visual.draws.map((d) => ({
                        id: d.id,
                        fields: d.fields,
                        matrix: d.matrix,
                        stroke: d.stroke,
                        gradient: d.gradient
                            ? {
                                  radial: d.gradient.radial,
                                  geometry: d.gradient.geometry,
                                  stops: d.gradient.stops,
                              }
                            : null,
                    })),
                ),
            ),
            JSON.parse(JSON.stringify(expected)),
        );
        assert.equal(visual.runs.length, 1);
    }
    cases++;
};
checkRun(fields0.join(','), true);
// Elision: equal fields may be left out, trailing ones too; an empty record repeats the glyph.
checkRun(fields0.join(',') + ';,,3,7,,,,,,,,1,1', true);
checkRun(fields0.join(',') + ';', true);
checkRun(fields0.join(',') + ';;,,,8', true);
checkRun(';' + fields0.join(','), false);
checkRun(fields0.slice(0, 14).join(','), false);
checkRun(fields0.join(',') + ',0', false);
checkRun(fields0.join(',') + ';' + ','.repeat(15), false);
// A glyph on a path carries its direction; the next glyph turns back upright with zeros.
checkRun(fields0.join(',') + ',2147483648,-3719550787', true);
checkRun(fields0.join(',') + ';,,,9,,,,,,,,,,,,1073741824,0;,,,,,,,,,,,,,,,0', true);
checkRun(fields0.join(',') + ';' + ','.repeat(16), false);
checkRun(fields0.join(',') + ',0,0,0', false);
// A skewed glyph (path-effect: skew) carries its block axis's shear; the next takes a rotation
// again with zeros; a shear without an axis, or a twentieth field, is refused.
checkRun(fields0.join(',') + ',3719550787,2147483648,-2147483648,-3719550787', true);
checkRun(
    fields0.join(',') + ',4294967296,0,0,0;,,,9,,,,,,,,,,,,,,1073741824,-12;,,,,,,,,,,,,,,,,,0,0',
    true,
);
checkRun(fields0.join(',') + ',0,0,5,0', false);
checkRun(fields0.join(',') + ',4294967296,0,0,0,0', false);
checkRun(fields0.join(',') + ';' + ','.repeat(18), false);
// A stroked glyph carries its text-stroke's width, colour and join, written whole on a line's
// first glyph; the next glyph strokes nothing again with zeros; a colour or a join without a
// width, a fourth join, a signed stroke field or a twenty-third field is refused.
checkRun(fields0.join(',') + ',0,0,0,0,29826162,16777216,1', true);
checkRun(fields0.join(',') + ';,,,9,,,,,,,,,,,,,,,,59652324,28594216;,,,,,,,,,,,,,,,,,,,0,0', true);
checkRun(fields0.join(',') + ',0,0,0,0,0,16777216,0', false);
checkRun(fields0.join(',') + ',0,0,0,0,29826162,16777216,3', false);
checkRun(fields0.join(',') + ',0,0,0,0,-29826162,16777216,0', false);
checkRun(fields0.join(',') + ',0,0,0,0,29826162,16777216,0,0,0', false);
checkRun(fields0.join(',') + ',0,0,0,0,29826162,16777216', false);
// Gradient text names a shade of its run's table by place, written whole on a line's first glyph;
// the next glyph fills with a colour again with a zero; a place past the table, a run without a
// table, a malformed shade or a twenty-fourth field is refused.
const dusk =
    '0 1.968503937 1.574803150 1.968503937 0.393700787 2 0.000000000 #ff963c 1.000000000 #9646e6';
const disc =
    '1 2.000000000 1.000000000 0.750000000 3 0.000000000 #000000 0.500000000 #808080 1.000000000 #ffffff';
checkRun(fields0.join(',') + ',0,0,0,0,0,0,0,1', true, dusk);
checkRun(
    fields0.join(',') + ',0,0,0,0,0,0,0,2;,,,9;,,,,,,,,,,,,,,,,,,,,,,1;,,,,,,,,,,,,,,,,,,,,,,0',
    true,
    dusk + ';' + disc,
);
checkRun(fields0.join(',') + ',0,0,0,0,29826162,16777216,1,1', true, dusk);
// Any number of stops from two: twelve, and a shade of one refused.
const band =
    '0 1.000000000 1.000000000 2.000000000 1.000000000 12 ' +
    Array.from(
        { length: 12 },
        (_, k) => `${(k / 11).toFixed(9)} #${(255 - 20 * k).toString(16).padStart(2, '0')}0000`,
    ).join(' ');
checkRun(fields0.join(',') + ',0,0,0,0,0,0,0,1', true, band);
checkRun(
    fields0.join(',') + ',0,0,0,0,0,0,0,1',
    false,
    '0 1.000000000 1.000000000 2.000000000 1.000000000 1 0.000000000 #ff0000',
);
checkRun(fields0.join(',') + ',0,0,0,0,0,0,0,2', false, dusk);
checkRun(fields0.join(',') + ',0,0,0,0,0,0,0,1', false);
checkRun(fields0.join(',') + ',0,0,0,0,0,0,0,1,0', false, dusk);
checkRun(fields0.join(',') + ',0,0,0,0,0,0,0,-1', false, dusk);
checkRun(fields0.join(',') + ',0,0,0,0,0,0,0,1', false, dusk.replace('#9646e6', '#9646E6'));
checkRun(fields0.join(',') + ',0,0,0,0,0,0,0,1', false, dusk.replace(' 2 ', ' 3 '));
checkRun(fields0.join(',') + ',0,0,0,0,0,0,0,1', false, '2' + dusk.slice(1));
checkRun(
    fields0.join(',') + ',0,0,0,0,0,0,0,1',
    false,
    dusk.replace('1.000000000 #', '1.500000000 #'),
);
const magnitudes = [
    '0',
    '1',
    '9',
    '2147483647',
    '4294967295',
    '4294967296',
    '9007199254740991',
    '9007199254740993',
    '9223372036854775807',
    '9223372036854775808',
    '18446744073709551615',
    '99999999999999999999',
];
for (let field = 0; field < 15; field++) {
    for (const value of [
        ...magnitudes,
        ...magnitudes.filter((x) => x !== '0').map((x) => '-' + x),
    ]) {
        const f = [...fields0];
        f[field] = value;
        checkRun(f.join(','));
        // The same value elided against an equal previous glyph.
        checkRun(f.join(',') + ';' + ','.repeat(field) + '');
    }
    for (const value of [
        '00',
        '01',
        '-0',
        '+1',
        '-',
        '1.0',
        '1e2',
        '0x10',
        '١',
        '１',
        '1 2',
        '1\n',
        '100000000000000000000',
        '9'.repeat(4096),
    ]) {
        const f = [...fields0];
        f[field] = value;
        checkRun(f.join(','), false);
    }
}
for (let sample = 0; sample < 128; sample++) {
    const f = fields0.map((v, i) =>
        i === 1 || i === 8 || i === 9 || i === 10 ? v : magnitudes[(sample * 7 + i * 11) % 6],
    );
    const next = f.map((v, i) => ((sample + i) % 3 ? '' : magnitudes[(sample + i) % 5]));
    checkRun(f.join(',') + ';' + next.join(','));
}
console.log(`PASS ${cases} independent glyph run admission, elision and exact-integer cases`);

// Visual identity and diagnostics: run-relative line, cluster and logical start leave the paint
// equal; every other field and the outline's path make a different paint.
const visual = window.litrynVisualPaint(parts.pages[0], paths);
const withField = (i, value, bank = paths) => {
    const f = [...fields0];
    f[i] = value;
    return window.litrynVisualPaint(paintPage(run(f.join(','))), bank);
};
const paintPage = (paint) => ({ ...parts.pages[0], paint });
const same = (a, b, bankA = paths, bankB = paths) => window.litrynVisualEqual(a, b, bankA, bankB);
for (const [i, v] of [
    [0, '99'],
    [11, '5'],
    [12, '7'],
])
    assert(same(visual, withField(i, v)));
for (const [i, v] of [
    [3, '-2'],
    [4, '5'],
    [5, '6'],
    [6, '2'],
    [7, '7'],
    [8, '1000'],
    [9, '2'],
    [10, '2'],
    [13, '2'],
    [14, '16711680'],
])
    assert(!same(visual, withField(i, v)), String(i));
const g13 = 'g4294967299';
const other = new Map([[g13, `<path id="${g13}" d="M1 2L3 4"/>`]]);
assert(!same(visual, withField(2, '3', other), paths, other), 'another glyph is another paint');
// A variable face's instance: face value 1 + 600 * 2^32 (weight 600) names g<1 * 2^32 + 2>v600, as
// text_svg's glyph_name does; another instance is another outline. Bits 56 and up are the face's
// role in its text (a face standing in, a region default), which names no other outline; a face
// index of zero, or a value past 64 bits, refuses.
const instance = window.litrynPaintResources(
    `<svg width="0"><defs><path id="g4294967298v600" d="M1 2L3 9"/></defs></svg>`,
);
assert.equal(instance.size, 1);
assert.equal(
    window.litrynPaintResources('<path id="g4294967298v0" d="M1"/><path id="g1v01" d="M1"/>').size,
    0,
);
const heavy = window.litrynVisualPaint(
    paintPage(run(fields0.with(1, '2576980377601').join(','))),
    instance,
);
assert.equal(heavy.draws[0].id, 'g4294967298v600');
assert(!same(visual, heavy, paths, instance), 'another instance is another paint');
for (const role of [2n ** 56n, 2n ** 57n, 2n ** 56n + 2n ** 57n]) {
    const standsIn = window.litrynVisualPaint(
        paintPage(run(fields0.with(1, String(role + 1n)).join(','))),
        paths,
    );
    assert.equal(standsIn.draws[0].id, 'g4294967298');
    const heavyStandsIn = window.litrynVisualPaint(
        paintPage(run(fields0.with(1, String(role + 2576980377601n)).join(','))),
        instance,
    );
    assert.equal(heavyStandsIn.draws[0].id, 'g4294967298v600');
}
for (const face of [2n ** 56n, 600n * 2n ** 32n, 2n ** 64n + 1n])
    assert.throws(
        () =>
            window.litrynVisualPaint(
                paintPage(run(fields0.with(1, String(face)).join(','))),
                instance,
            ),
        /Invalid native glyph resource/,
    );
const moved = new Map([[g12, `<path id="${g12}" d="M1 2L3 5"/>`]]);
assert(!same(visual, window.litrynVisualPaint(parts.pages[0], moved), paths, moved));
assert(!same(visual, window.litrynVisualPaint(paintPage(use + use), paths)));
assert.throws(() =>
    window.litrynVisualPaint(paintPage(run(fields0.join(',')).replace('"/>', '" x="1"/>')), paths),
);
assert.throws(
    () => window.litrynVisualPaint(paintPage(run(fields0.join(',').replace(',2,', ',9,'))), paths),
    /Missing native outline/,
);
assert.throws(
    () => window.litrynVisualPaint(paintPage('<use href="#g0"/>'), paths),
    /Unknown native draw structure/,
);
const full =
    '<html><style>shell</style><header>UI</header><main><article>paint</article></main><script type="application/json" id="snapshot">{"a":"&lt;"}</script><script>shell()</script></html>';
assert.deepEqual(JSON.parse(JSON.stringify(window.litrynPublicationBody(full))), {
    body: '<header>UI</header><main><article>paint</article></main>',
    snapshot: '{"a":"&lt;"}',
});
assert.throws(() => window.litrynPublicationBody(full.replace('id="snapshot"', 'id="missing"')));
assert.throws(() =>
    window.litrynPublicationBody(full.replace('</main>', '<script>unexpected()</script></main>')),
);
console.log('PASS visual/diagnostic split, outline identity and inert body extraction');

// A changed run of a kept page repaints only the band its differing glyphs cover. The plan's
// ends and band, against an independent expectation over the same draws.
const canvasOwner = {
    window: {},
    // The script redraws the tiles in view on scroll and resize; nothing scrolls here.
    addEventListener() {},
    Path2D: class {
        constructor(d) {
            this.d = d;
        }
    },
};
canvasOwner.window = canvasOwner;
vm.runInNewContext(await fs.readFile('app/native_glyph_canvas.js', 'utf8'), canvasOwner);
const square = 'M0 0L1 1';
const at = (x, glyph = '2') => {
    const f = [...fields0];
    f[2] = glyph;
    f[3] = String(x * 2 ** 32);
    f[4] = '0';
    f[5] = String(2048 * 2 ** 32);
    return f.join(',');
};
const runDraws = (...xs) =>
    window.litrynVisualPaint(
        paintPage(run(...xs.map((x) => at(x)))),
        new Map([[g12, `<path id="${g12}" d="${square}"/>`]]),
    ).draws;
const outlineOf = () => square;
const before = runDraws(0, 1, 2, 3, 4),
    after = runDraws(0, 1, 7, 3, 4);
const layer = { paints: before.map((d) => ({ ink: [d.matrix[4], -1, d.matrix[4] + 1, 0] })) };
const plan = canvasOwner.litrynGlyphPlan(layer, before, after, outlineOf);
assert.equal(plan.kept, 4, 'two leading and two trailing glyphs kept');
assert.deepEqual([...plan.band], [2, -1, 8, 0], 'band: the old glyph at 2 and the new one at 7');
assert.equal(canvasOwner.litrynGlyphPlan(layer, before, before, outlineOf).band, null);
const grown = canvasOwner.litrynGlyphPlan(layer, before, runDraws(0, 1, 2, 3, 4, 5), outlineOf);
assert.equal(grown.kept, 5);
assert.deepEqual([...grown.band], [5, -1, 6, 0]);
console.log('PASS changed-run repaint plans: kept ends and the exact band of what differs');

// Independently specified mixed paint. Exact shape order relative to glyphs is
// part of the visual key; current line tuples retain the existing exclusions.
const rectangle =
    '<path data-graphic="1 0 0 2147483648 2147483648 19327352832 6442450944 0 255 128 0" d="M 0.500000000 0.500000000 L 4.500000000 0.500000000 L 4.500000000 1.500000000 L 0.500000000 1.500000000 Z" fill="#ff8000" pointer-events="none"/>';
const rule =
    '<path data-graphic="1 1 1 17179869184 8589934592 8589934592 4294967296 268435456 0 64 255" d="M 4.000000000 2.000000000 L 2.000000000 1.000000000" fill="none" stroke="#0040ff" stroke-width="0.062500000" pointer-events="none"/>';
const mixed = (paint) => window.litrynVisualPaint(paintPage(paint), paths);
const diagnostic = (r) => r.replace('data-glyphs="0,', 'data-glyphs="99,');
const a = mixed(rectangle + use + rule + use),
    b = mixed(rectangle + use + rule + diagnostic(use));
assert(same(a, b));
for (const paint of [
    use + rectangle + rule + use,
    rectangle + use + use + rule,
    rectangle + use + rule.replace('2.000000000', '2.100000000') + use,
])
    assert(!same(a, mixed(paint)));
assert(
    same(mixed(rectangle + rule), mixed(rectangle + rule)),
    'shape-only page has exact identity',
);
for (const bad of [
    rectangle + rectangle,
    rule.replace('268435456', '0'),
    rectangle.replace('255 128 0', '256 128 0'),
    rectangle.replace('#ff8000', '#ffffff'),
    rectangle.replace('1 0 0', '1 16384 0'),
    rectangle.replace('1 0 0', '2 0 0'),
    rectangle.replace('pointer-events="none"', 'onclick="bad()"'),
    rule.replace('stroke-width="0.062500000"', 'stroke-width="0"'),
    rectangle.replace(' L ', ' Q '),
    rectangle + '<image href="https://example.test/"/>',
    use + rectangle + '<path/>',
])
    assert.throws(() => mixed(bad));
// A text line in a gradient (LANGUAGE §5): its rule names a definition the page holds before
// it, with or without drawn shapes; its gradient is part of the key, and a rule naming a
// definition the page does not hold is refused.
const lineShade = (id, to) =>
    `<defs><linearGradient id="${id}" gradientUnits="userSpaceOnUse" x1="1.000000000" y1="1.000000000" x2="${to}" y2="1.000000000"><stop offset="0.000000000" stop-color="#ff0000"/><stop offset="1.000000000" stop-color="#0000ff"/></linearGradient></defs>`;
const gradientRule = (id) =>
    `<path data-rule="1 0 1 4294967296 4294967296 8589934592 4402341478" d="M 1.000000000 1.000000000 L 2.000000000 1.000000000 L 2.000000000 1.025000000 L 1.000000000 1.025000000 Z" pointer-events="none" fill="url(#${id})"/>`;
const gradientText =
    lineShade('litryn-gradient-0_0', '2.000000000') + gradientRule('litryn-gradient-0_0');
assert(
    same(mixed(use + gradientText), mixed(use + gradientText)),
    'a gradient rule has exact identity',
);
assert(same(mixed(rectangle + use + gradientText), mixed(rectangle + use + gradientText)));
// A shade of any number of stops from two: twelve, and one of one refused.
const twelve = Array.from(
    { length: 12 },
    (_, k) =>
        `<stop offset="${(k / 11).toFixed(9)}" stop-color="#${(255 - 20 * k).toString(16).padStart(2, '0')}0000"/>`,
).join('');
const twelveText = gradientText.replace(/(<stop [^>]*>)+/, twelve);
assert(same(mixed(use + twelveText), mixed(use + twelveText)), 'twelve stops are a shade');
assert.throws(() =>
    mixed(use + gradientText.replace('<stop offset="1.000000000" stop-color="#0000ff"/>', '')),
);
assert(
    !same(
        mixed(use + gradientText),
        mixed(
            use +
                lineShade('litryn-gradient-0_0', '3.000000000') +
                gradientRule('litryn-gradient-0_0'),
        ),
    ),
    "a rule's gradient is part of the key",
);
for (const bad of [
    use + gradientRule('litryn-gradient-0_0'),
    use + lineShade('litryn-gradient-0_0', '2.000000000') + gradientRule('litryn-gradient-0_1'),
    rectangle + use + gradientRule('litryn-gradient-0_0'),
    use + gradientText.replace('fill="url(#', 'fill="url(https://example.test/#'),
])
    assert.throws(() => mixed(bad));
// A rule on text bent onto a path (OUTPUT, Strike rules): one outline of its pieces, its
// top edge and then its bottom edge back, at least four points, its tuple holding its bounds.
const bentRule = (d) =>
    `<path data-rule="1 0 1 4294967296 4294967296 8589934592 4402341478" d="${d}" pointer-events="none" fill="url(#litryn-gradient-0_0)"/>`;
const bent = bentRule(
    'M 1.000000000 1.000000000 L 1.500000000 0.980000000 L 2.000000000 1.000000000 L 2.000000000 1.025000000 L 1.500000000 1.005000000 L 1.000000000 1.025000000 Z',
);
const bentText = lineShade('litryn-gradient-0_0', '2.000000000') + bent;
assert(same(mixed(use + bentText), mixed(use + bentText)), 'a bent rule has exact identity');
assert(
    !same(mixed(use + bentText), mixed(use + gradientText)),
    "a bent rule's outline is part of the key",
);
for (const bad of [
    bentRule('M 1.000000000 1.000000000 L 2.000000000 1.000000000 L 2.000000000 1.025000000 Z'),
    bentRule(
        'M 1.000000000 1.000000000 L 2.000000000 1.000000000 L 2.000000000 1.025000000 L 1.0 1.025000000 Z',
    ),
    bentRule(
        'M 1.000000000 1.000000000 C 1.500000000 0.980000000 2.000000000 1.000000000 2.000000000 1.025000000 L 1.500000000 1.005000000 L 1.000000000 1.025000000 Z',
    ),
    bentRule(
        'M 1.000000000 1.000000000 L 1.500000000 0.980000000 L 2.000000000 1.000000000 L 2.000000000 1.025000000 L 1.000000000 1.025000000',
    ),
])
    assert.throws(() => mixed(lineShade('litryn-gradient-0_0', '2.000000000') + use + bad));
// A rule its text's pen strokes along its edges (OUTPUT, Text strokes): filled in the text's
// colour, its own or a gradient, then stroked by a colour, a width and a join other than mitred.
const pen = (attributes) =>
    gradientRule('litryn-gradient-0_0').replace(/(?: fill="[^"]*")?\/>$/, attributes + '/>');
const stroked = ' stroke="#b45028" stroke-width="0.006944444"';
for (const attributes of [
    stroked,
    stroked + ' stroke-linejoin="round"',
    ' fill="#decba4"' + stroked + ' stroke-linejoin="bevel"',
]) {
    assert(same(mixed(use + pen(attributes)), mixed(use + pen(attributes))));
    assert(!same(mixed(use + pen(attributes)), mixed(use + pen(''))), 'a pen is part of the key');
}
assert(
    mixed(
        use +
            lineShade('litryn-gradient-0_0', '2.000000000') +
            pen(' fill="url(#litryn-gradient-0_0)"' + stroked),
    ),
);
for (const bad of [
    ' stroke="#b45028"',
    ' stroke-width="0.006944444"',
    ' stroke="red" stroke-width="0.006944444"',
    stroked + ' stroke-linejoin="miter"',
    stroked.replace('0.006944444', '1'),
    stroked + ' fill="#decba4"',
])
    assert.throws(() => mixed(use + pen(bad)));
// Drawn shapes (LANGUAGE §3, §5): an ellipse fills its own four cubics, kind 2; a rectangle's
// or an ellipse's stroke is one more record of the same source, kind 3, a closed outline stroked
// over its fill; a stroke alone is that record.
const ellipse =
    '<path data-graphic="1 4 2 8589934592 2147483648 15032385536 6442450944 0 180 80 40" d="M 3.500000000 1.000000000 C 3.500000000 1.276150255 3.164225382 1.500000000 2.750000000 1.500000000 C 2.335774618 1.500000000 2.000000000 1.276150255 2.000000000 1.000000000 C 2.000000000 0.723849745 2.335774618 0.500000000 2.750000000 0.500000000 C 3.164225382 0.500000000 3.500000000 0.723849745 3.500000000 1.000000000 Z" fill="#b45028" pointer-events="none"/>';
const ellipseStroke =
    '<path data-graphic="1 4 3 8589934592 2147483648 15032385536 6442450944 119304647 0 0 0" d="M 3.500000000 1.000000000 C 3.500000000 1.276150255 3.164225382 1.500000000 2.750000000 1.500000000 C 2.335774618 1.500000000 2.000000000 1.276150255 2.000000000 1.000000000 C 2.000000000 0.723849745 2.335774618 0.500000000 2.750000000 0.500000000 C 3.164225382 0.500000000 3.500000000 0.723849745 3.500000000 1.000000000 Z" fill="none" stroke="#000000" stroke-width="0.027777778" pointer-events="none"/>';
const outline =
    '<path data-graphic="1 5 3 2147483648 8589934592 6442450944 12884901888 59652324 180 80 40" d="M 0.500000000 2.000000000 L 1.500000000 2.000000000 L 1.500000000 3.000000000 L 0.500000000 3.000000000 Z" fill="none" stroke="#b45028" stroke-width="0.013888889" pointer-events="none"/>';
assert(same(mixed(ellipse + ellipseStroke + outline), mixed(ellipse + ellipseStroke + outline)));
assert(!same(mixed(ellipse + ellipseStroke), mixed(ellipse)), 'a stroke is part of the key');
for (const bad of [
    ellipse + ellipse,
    outline + outline,
    ellipseStroke + ellipse,
    ellipseStroke.replace('fill="none"', 'fill="#000000"'),
    ellipseStroke.replace('stroke="#000000"', 'stroke="#000001"'),
    ellipseStroke.replace(' 119304647 ', ' 0 '),
    outline.replace('stroke-width="0.013888889"', 'stroke-width="0"'),
    outline.replace(' 3 2147483648 ', ' 4 2147483648 '),
    ellipse.replace('fill="#b45028"', 'fill="none" stroke="#b45028" stroke-width="1"'),
])
    assert.throws(() => mixed(bad));
// A path (LANGUAGE §3): its outlines, curves and open ones too, filled as kind 2 and stroked as
// kind 3, translated by its origin; its extent is the origin plus its points' furthest corner, so
// an outline above or left of the origin, or a straight one, is no box.
const path =
    '<path data-graphic="1 6 2 2147483648 536870912 7516192768 1610612736 0 30 60 90" d="M 0.500000000 0.125000000 L 1.000000000 0.125000000 Q 1.500000000 0.250000000 1.000000000 0.375000000 Z M 1.500000000 0.125000000 L 1.750000000 0.375000000" fill="#1e3c5a" pointer-events="none"/>';
const pathStroke =
    '<path data-graphic="1 6 3 2147483648 536870912 7516192768 1610612736 59652324 180 80 40" d="M 0.500000000 0.125000000 L 1.000000000 0.125000000 Q 1.500000000 0.250000000 1.000000000 0.375000000 Z M 1.500000000 0.125000000 L 1.750000000 0.375000000" fill="none" stroke="#b45028" stroke-width="0.013888889" pointer-events="none"/>';
const above =
    '<path data-graphic="1 7 3 10737418240 1073741824 10737418240 1073741824 59652324 0 0 0" d="M 2.500000000 0.125000000 L 2.500000000 -0.125000000" fill="none" stroke="#000000" stroke-width="0.013888889" pointer-events="none"/>';
assert(same(mixed(path + pathStroke + above), mixed(path + pathStroke + above)));
assert(!same(mixed(path + pathStroke), mixed(path)), "a path's stroke is part of the key");
for (const bad of [
    pathStroke.replace('d="M ', 'd="L '),
    pathStroke.replace(' Q 1.500000000 0.250000000 ', ' Q 1.500000000 '),
    above.replace(' 59652324 ', ' 0 '),
    path + path,
])
    assert.throws(() => mixed(bad));
// Corners and a frame's own paint (LANGUAGE §5): a rounded rectangle is an outline of
// lines and quarter-circle cubics, filled as kind 2 and stroked as kind 3; a frame's fill and
// stroke (here aligned inside, so clipped) are the same records under a source of their own,
// before its text. Records exactly as the producer writes them.
const roundedFill =
    '<path data-graphic="1 0 2 1073741824 1073741824 7516192768 5368709120 0 230 200 150" d="M 0.500000000 0.250000000 L 1.500000000 0.250000000 C 1.638075127 0.250000000 1.750000000 0.361924873 1.750000000 0.500000000 L 1.750000000 1.000000000 C 1.750000000 1.138075127 1.638075127 1.250000000 1.500000000 1.250000000 L 0.500000000 1.250000000 C 0.361924873 1.250000000 0.250000000 1.138075127 0.250000000 1.000000000 L 0.250000000 0.500000000 C 0.250000000 0.361924873 0.361924873 0.250000000 0.500000000 0.250000000 Z" fill="#e6c896" pointer-events="none"/>';
const roundedStroke =
    '<path data-graphic="1 0 3 1073741824 1073741824 7516192768 5368709120 119304647 180 80 40" d="M 0.500000000 0.250000000 L 1.500000000 0.250000000 C 1.638075127 0.250000000 1.750000000 0.361924873 1.750000000 0.500000000 L 1.750000000 1.000000000 C 1.750000000 1.138075127 1.638075127 1.250000000 1.500000000 1.250000000 L 0.500000000 1.250000000 C 0.361924873 1.250000000 0.250000000 1.138075127 0.250000000 1.000000000 L 0.250000000 0.500000000 C 0.250000000 0.361924873 0.361924873 0.250000000 0.500000000 0.250000000 Z" fill="none" stroke="#b45028" stroke-width="0.027777778" pointer-events="none"/>';
const frameFill =
    '<path data-graphic="1 2 2 5368709120 6442450944 16106127360 10737418240 0 240 235 220" d="M 1.361111111 1.500000000 L 3.638888889 1.500000000 C 3.700255612 1.500000000 3.750000000 1.549744388 3.750000000 1.611111111 L 3.750000000 2.388888889 C 3.750000000 2.450255612 3.700255612 2.500000000 3.638888889 2.500000000 L 1.361111111 2.500000000 C 1.299744388 2.500000000 1.250000000 2.450255612 1.250000000 2.388888889 L 1.250000000 1.611111111 C 1.250000000 1.549744388 1.299744388 1.500000000 1.361111111 1.500000000 Z" fill="#f0ebdc" pointer-events="none"/>';
const frameClip =
    '<clipPath id="litryn-clip-0_1"><path d="M 1.361111111 1.500000000 L 3.638888889 1.500000000 C 3.700255612 1.500000000 3.750000000 1.549744388 3.750000000 1.611111111 L 3.750000000 2.388888889 C 3.750000000 2.450255612 3.700255612 2.500000000 3.638888889 2.500000000 L 1.361111111 2.500000000 C 1.299744388 2.500000000 1.250000000 2.450255612 1.250000000 2.388888889 L 1.250000000 1.611111111 C 1.250000000 1.549744388 1.299744388 1.500000000 1.361111111 1.500000000 Z"/></clipPath>';
const frameStroke =
    '<path data-graphic="1 2 3 5368709120 6442450944 16106127360 10737418240 89478485 30 60 90" d="M 1.361111111 1.500000000 L 3.638888889 1.500000000 C 3.700255612 1.500000000 3.750000000 1.549744388 3.750000000 1.611111111 L 3.750000000 2.388888889 C 3.750000000 2.450255612 3.700255612 2.500000000 3.638888889 2.500000000 L 1.361111111 2.500000000 C 1.299744388 2.500000000 1.250000000 2.450255612 1.250000000 2.388888889 L 1.250000000 1.611111111 C 1.250000000 1.549744388 1.299744388 1.500000000 1.361111111 1.500000000 Z" fill="none" stroke="#1e3c5a" stroke-width="0.041666667" clip-path="url(#litryn-clip-0_1)" pointer-events="none"/>';
const boxes = roundedFill + roundedStroke + frameFill + frameClip + frameStroke;
assert(same(mixed(boxes + use), mixed(boxes + use)));
assert(
    !same(mixed(boxes + use), mixed(boxes.replace(' 0.361924873 ', ' 0.361924874 ') + use)),
    'a corner is part of the key',
);
for (const bad of [
    // A frame's stroke with no clip before it, a stroke repeated, an outline's cubic cut short.
    frameFill + frameStroke,
    roundedFill + roundedStroke + roundedStroke,
    roundedFill.replace(' C 1.638075127 0.250000000 ', ' C 1.638075127 '),
])
    assert.throws(() => mixed(bad + use));
// A box stroked by edge (LANGUAGE §12): each run of alike edges is one more kind 3 record of
// the box's source, an open outline along the edges' own lines within the box's extent, exactly
// as the producer writes it (the edges proof scene's inside run and its dashed left edge).
const edgeRun =
    '<path data-graphic="1 1 3 8589934592 1073741824 15032385536 5368709120 238609294 180 80 40" d="M 2.000000000 0.277777778 L 3.472222222 0.277777778 L 3.472222222 1.222222222 L 2.000000000 1.222222222" fill="none" stroke="#b45028" stroke-width="0.055555556" pointer-events="none"/>';
const edgeDashed =
    '<path data-graphic="1 1 3 8589934592 1073741824 15032385536 5368709120 59652324 30 60 90" d="M 2.000000000 1.250000000 L 2.000000000 0.250000000" fill="none" stroke="#1e3c5a" stroke-width="0.013888889" stroke-dasharray="0.041666667 0.027777778" pointer-events="none"/>';
assert(same(mixed(edgeRun + edgeDashed + use), mixed(edgeRun + edgeDashed + use)));
assert(
    !same(
        mixed(edgeRun + edgeDashed + use),
        mixed(
            edgeRun.replace(' 0.277777778 L 3.472222222', ' 0.277777779 L 3.472222222') +
                edgeDashed +
                use,
        ),
    ),
    "an edge's line is part of the key",
);
// Only open outlines follow one another as runs: a closed stroke after a run is a second stroke.
assert.throws(() =>
    mixed(
        edgeRun +
            edgeRun.replace(' L 2.000000000 1.222222222"', ' L 2.000000000 1.222222222 Z"') +
            use,
    ),
);
// The paragraph box (LANGUAGE §6): a rule above (one open run); a rounded callout broken
// across two frames, each part filled rounded where it closes and stroked by its outline open
// where it breaks, clipped to its part (the open edge implied); a box one inch wide. Records
// exactly as the producer writes them (the paragraphs proof scene).
const paragraphRule =
    '<path data-graphic="1 0 3 1073741824 1073741824 8589934592 2684354560 119304647 180 80 40" d="M 0.250000000 0.250000000 L 2.000000000 0.250000000" fill="none" stroke="#b45028" stroke-width="0.027777778" pointer-events="none"/>';
const calloutFill =
    '<path data-graphic="1 1 2 1073741824 2684354560 8589934592 5368709120 0 222 203 164" d="M 0.375000000 0.625000000 L 1.875000000 0.625000000 C 1.944035594 0.625000000 2.000000000 0.680964406 2.000000000 0.750000000 L 2.000000000 1.250000000 L 0.250000000 1.250000000 L 0.250000000 0.750000000 C 0.250000000 0.680964406 0.305964406 0.625000000 0.375000000 0.625000000 Z" fill="#decba4" pointer-events="none"/>';
const calloutClip =
    '<clipPath id="litryn-clip-0_1"><path d="M 0.250000000 1.250000000 L 0.250000000 0.750000000 C 0.250000000 0.680964406 0.305964406 0.625000000 0.375000000 0.625000000 L 1.875000000 0.625000000 C 1.944035594 0.625000000 2.000000000 0.680964406 2.000000000 0.750000000 L 2.000000000 1.250000000"/></clipPath>';
const calloutStroke =
    '<path data-graphic="1 1 3 1073741824 2684354560 8589934592 5368709120 59652324 30 60 90" d="M 0.250000000 1.250000000 L 0.250000000 0.750000000 C 0.250000000 0.680964406 0.305964406 0.625000000 0.375000000 0.625000000 L 1.875000000 0.625000000 C 1.944035594 0.625000000 2.000000000 0.680964406 2.000000000 0.750000000 L 2.000000000 1.250000000" fill="none" stroke="#1e3c5a" stroke-width="0.027777778" clip-path="url(#litryn-clip-0_1)" pointer-events="none"/>';
const continuedFill =
    '<path data-graphic="1 2 2 9663676416 1073741824 16106127360 2684354560 0 222 203 164" d="M 2.250000000 0.250000000 L 3.750000000 0.250000000 L 3.750000000 0.500000000 C 3.750000000 0.569035594 3.694035594 0.625000000 3.625000000 0.625000000 L 2.375000000 0.625000000 C 2.305964406 0.625000000 2.250000000 0.569035594 2.250000000 0.500000000 Z" fill="#decba4" pointer-events="none"/>';
const continuedClip =
    '<clipPath id="litryn-clip-0_2"><path d="M 3.750000000 0.250000000 L 3.750000000 0.500000000 C 3.750000000 0.569035594 3.694035594 0.625000000 3.625000000 0.625000000 L 2.375000000 0.625000000 C 2.305964406 0.625000000 2.250000000 0.569035594 2.250000000 0.500000000 L 2.250000000 0.250000000"/></clipPath>';
const continuedStroke =
    '<path data-graphic="1 2 3 9663676416 1073741824 16106127360 2684354560 59652324 30 60 90" d="M 3.750000000 0.250000000 L 3.750000000 0.500000000 C 3.750000000 0.569035594 3.694035594 0.625000000 3.625000000 0.625000000 L 2.375000000 0.625000000 C 2.305964406 0.625000000 2.250000000 0.569035594 2.250000000 0.500000000 L 2.250000000 0.250000000" fill="none" stroke="#1e3c5a" stroke-width="0.027777778" clip-path="url(#litryn-clip-0_2)" pointer-events="none"/>';
const sideFill =
    '<path data-graphic="1 3 0 9663676416 2684354560 13958643712 3758096384 0 180 80 40" d="M 2.250000000 0.625000000 L 3.250000000 0.625000000 L 3.250000000 0.875000000 L 2.250000000 0.875000000 Z" fill="#b45028" pointer-events="none"/>';
const paragraphBoxes = [
    paragraphRule,
    calloutFill,
    calloutClip,
    calloutStroke,
    continuedFill,
    continuedClip,
    continuedStroke,
    sideFill,
].join('');
assert(same(mixed(paragraphBoxes + use), mixed(paragraphBoxes + use)));
assert(
    !same(
        mixed(paragraphBoxes + use),
        mixed(paragraphBoxes.replace(' 0.305964406 ', ' 0.305964407 ') + use),
    ),
    "a broken box's open outline is part of the key",
);
// An open stroke clipped to its part needs that clip before it.
assert.throws(() => mixed(calloutFill + calloutStroke + use));
// A gradient fill: one closed definition, named by the shape after it (LANGUAGE §5).
const gradient =
    '<defs><linearGradient id="litryn-gradient-0_1" gradientUnits="userSpaceOnUse" x1="0.500000000" y1="1.000000000" x2="4.500000000" y2="1.000000000"><stop offset="0.000000000" stop-color="#ff0000"/><stop offset="1.000000000" stop-color="#0000ff"/></linearGradient></defs>';
const shaded = gradient + rectangle.replace('fill="#ff8000"', 'fill="url(#litryn-gradient-0_1)"');
assert(same(mixed(shaded + use), mixed(shaded + use)));
assert(!same(mixed(shaded + use), mixed(rectangle + use)));
for (const bad of [
    // Unknown attributes, one stop, a foreign script, a fill naming no definition, a radial
    // closed as linear, a definition twice.
    shaded.replace('gradientUnits="userSpaceOnUse"', 'gradientUnits="objectBoundingBox"'),
    shaded.replace(/<stop offset="1\.000000000" stop-color="#0000ff"\/>/, ''),
    shaded.replace('<stop offset="0', '<script/><stop offset="0'),
    rectangle.replace('fill="#ff8000"', 'fill="url(#litryn-gradient-0_9)"'),
    shaded.replace('<linearGradient', '<radialGradient'),
    gradient + shaded,
])
    assert.throws(() => mixed(bad + use));
// A radial one: a circle, or an ellipse as the unit circle under its map (a placed SVG's
// radial gradient whose map keeps no circle); a map that is not six numbers is refused.
const roundShade = shaded
    .replace(/linearGradient/g, 'radialGradient')
    .replace(
        / x1="[^"]*" y1="[^"]*" x2="[^"]*" y2="[^"]*"/,
        ' cx="2.500000000" cy="1.000000000" r="2.000000000"',
    );
const ellipseShade = roundShade.replace(
    ' cx="2.500000000" cy="1.000000000" r="2.000000000"',
    ' cx="0.000000000" cy="0.000000000" r="1.000000000" gradientTransform="matrix(2.000000000 0.000000000 0.000000000 0.500000000 2.500000000 1.000000000)"',
);
assert(same(mixed(roundShade + use), mixed(roundShade + use)));
assert(same(mixed(ellipseShade + use), mixed(ellipseShade + use)));
assert(
    !same(mixed(ellipseShade + use), mixed(roundShade + use)),
    "an ellipse's map is part of the key",
);
assert.throws(() => mixed(ellipseShade.replace(' 1.000000000)', ')') + use));
assert.throws(() =>
    mixed(
        shaded.replace(
            '" y2="1.000000000"',
            '" y2="1.000000000" gradientTransform="matrix(1.000000000 0.000000000 0.000000000 1.000000000 0.000000000 0.000000000)"',
        ) + use,
    ),
);
// A stroke paints in a gradient as a fill does, its definition right before it.
const shadedLine =
    gradient +
    '<path data-graphic="1 0 1 2147483648 4294967296 19327352832 4294967296 4294967296 255 0 0" d="M 0.500000000 1.000000000 L 4.500000000 1.000000000" fill="none" stroke="url(#litryn-gradient-0_1)" stroke-width="1.000000000" pointer-events="none"/>';
assert(same(mixed(shadedLine + use), mixed(shadedLine + use)));
assert(
    !same(
        mixed(shadedLine + use),
        mixed(
            shadedLine.replace(/url\(#litryn-gradient-0_1\)/, '#ff0000').slice(gradient.length) +
                use,
        ),
    ),
);
assert.throws(() => mixed(shadedLine.slice(gradient.length) + use));
// Lines (LANGUAGE §5): a dashed round-capped line and its arrowhead, kind 4 after it; a stroke
// aligned inside after its fill, clipped non-zero; one aligned outside before its fill, clipped
// even-odd. Records exactly as the producer writes them.
const dashedLine =
    '<path data-graphic="1 0 1 2147483648 2147483648 8589934592 2147483648 119304647 0 0 0" d="M 0.500000000 0.500000000 L 2.000000000 0.500000000" fill="none" stroke="#000000" stroke-width="0.027777778" stroke-linecap="round" stroke-dasharray="0.083333333 0.041666667" pointer-events="none"/>';
const arrowHead =
    '<path data-graphic="1 0 4 8470629945 1908874354 8947848533 2386092942 0 0 0 0" d="M 2.083333333 0.500000000 L 1.972222222 0.555555556 L 2.000000000 0.500000000 L 1.972222222 0.444444444 Z" fill="#000000" pointer-events="none"/>';
const insideBox =
    '<path data-graphic="1 4 0 9663676416 2147483648 13958643712 5368709120 0 220 235 250" d="M 2.250000000 0.500000000 L 3.250000000 0.500000000 L 3.250000000 1.250000000 L 2.250000000 1.250000000 Z" fill="#dcebfa" pointer-events="none"/>';
const insideClip =
    '<clipPath id="litryn-clip-0_1"><path d="M 2.250000000 0.500000000 L 3.250000000 0.500000000 L 3.250000000 1.250000000 L 2.250000000 1.250000000 Z"/></clipPath>';
const insideStroke =
    '<path data-graphic="1 4 3 9663676416 2147483648 13958643712 5368709120 238609294 30 60 90" d="M 2.250000000 0.500000000 L 3.250000000 0.500000000 L 3.250000000 1.250000000 L 2.250000000 1.250000000 Z" fill="none" stroke="#1e3c5a" stroke-width="0.111111111" stroke-linejoin="round" stroke-dasharray="0.041666667 0.013888889 0.013888889 0.013888889" clip-path="url(#litryn-clip-0_1)" pointer-events="none"/>';
const outsideClip =
    '<clipPath id="litryn-clip-0_2"><path d="M 2.083333333 1.333333333 L 3.416666667 1.333333333 L 3.416666667 2.166666667 L 2.083333333 2.166666667 Z M 3.250000000 1.750000000 C 3.250000000 1.888075127 3.026150255 2.000000000 2.750000000 2.000000000 C 2.473849745 2.000000000 2.250000000 1.888075127 2.250000000 1.750000000 C 2.250000000 1.611924873 2.473849745 1.500000000 2.750000000 1.500000000 C 3.026150255 1.500000000 3.250000000 1.611924873 3.250000000 1.750000000 Z" clip-rule="evenodd"/></clipPath>';
const outsideStroke =
    '<path data-graphic="1 5 3 9663676416 6442450944 13958643712 8589934592 178956971 0 0 0" d="M 3.250000000 1.750000000 C 3.250000000 1.888075127 3.026150255 2.000000000 2.750000000 2.000000000 C 2.473849745 2.000000000 2.250000000 1.888075127 2.250000000 1.750000000 C 2.250000000 1.611924873 2.473849745 1.500000000 2.750000000 1.500000000 C 3.026150255 1.500000000 3.250000000 1.611924873 3.250000000 1.750000000 Z" fill="none" stroke="#000000" stroke-width="0.083333333" clip-path="url(#litryn-clip-0_2)" pointer-events="none"/>';
const outsideOval =
    '<path data-graphic="1 5 2 9663676416 6442450944 13958643712 8589934592 0 180 80 40" d="M 3.250000000 1.750000000 C 3.250000000 1.888075127 3.026150255 2.000000000 2.750000000 2.000000000 C 2.473849745 2.000000000 2.250000000 1.888075127 2.250000000 1.750000000 C 2.250000000 1.611924873 2.473849745 1.500000000 2.750000000 1.500000000 C 3.026150255 1.500000000 3.250000000 1.611924873 3.250000000 1.750000000 Z" fill="#b45028" pointer-events="none"/>';
const styled =
    dashedLine +
    arrowHead +
    insideBox +
    insideClip +
    insideStroke +
    outsideClip +
    outsideStroke +
    outsideOval;
assert(same(mixed(styled + use), mixed(styled + use)));
for (const change of [
    (x) => x.replace('stroke-linecap="round" ', ''),
    (x) => x.replace('0.083333333 0.041666667', '0.083333333 0.027777778'),
    (x) => x.replace('stroke-linejoin="round"', 'stroke-linejoin="bevel"'),
    (x) => x.replace(arrowHead, ''),
])
    assert(
        !same(mixed(styled + use), mixed(change(styled) + use)),
        'a line style is part of the key',
    );
for (const bad of [
    // A head with no stroke before it, or after a fill; a fill after an unclipped stroke; an odd
    // or non-positive dash; a clip on a line, or naming nothing; an even-odd clip that neither
    // an outside stroke nor a scope (a placed SVG's) follows. (Under a clip a source may repeat, as a second use of
    // an artwork paints its records again, so a fill after its stroke there is not refused.)
    arrowHead,
    insideBox + arrowHead.replace('1 0 4 ', '1 4 4 '),
    dashedLine + dashedLine.replace('1 0 1 ', '1 0 2 '),
    dashedLine.replace('0.083333333 0.041666667', '0.083333333'),
    dashedLine.replace('0.083333333 0.041666667', '0.000000000 0.041666667'),
    dashedLine.replace(' pointer-events', ' clip-path="url(#litryn-clip-0_1)" pointer-events'),
    insideStroke.replace(
        ' clip-path="url(#litryn-clip-0_1)"',
        ' clip-path="url(#litryn-clip-0_9)"',
    ),
    outsideClip + outsideOval + outsideStroke,
    dashedLine.replace('stroke-linecap="round"', 'stroke-linecap="pointy"'),
])
    assert.throws(() => mixed(bad + use));
console.log(
    'PASS closed native rectangles/lines, exact mixed order/keys, independent malformed controls',
);

// Independently specified clipped image metadata and full paint identity.
const hash = '27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019';
const image =
    '<svg data-image="1 2 ' +
    hash +
    ' 4294967296 8589934592 21474836480 17179869184 4294967296 8589934592 21474836480 17179869184 -4294967296 0 30064771072 25769803776" x="1.000000000" y="2.000000000" width="4.000000000" height="2.000000000" viewBox="1.000000000 2.000000000 4.000000000 2.000000000" overflow="hidden" pointer-events="none"><image x="-1.000000000" y="0.000000000" width="8.000000000" height="6.000000000" style="image-orientation:none" preserveAspectRatio="none" href="data:image/png;base64,iVBORw0KGgo="/></svg>';
const images = mixed(rectangle + image + use + rule);
assert(same(images, mixed(rectangle + image + diagnostic(use) + rule)));
assert(!same(images, mixed(rectangle + use + image + rule)));
assert(
    !same(images, mixed(rectangle + image.replace('iVBORw0KGgo=', 'iVBORw0KGgoA') + use + rule)),
);
assert(!same(images, mixed(rectangle + image.replace(hash, '0'.repeat(64)) + use + rule)));
assert(same(mixed(image), mixed(image)));
const nested = defs + page(0, rectangle + image + use) + page(1, image + rule);
const nestedParts = window.litrynPaintParts(nested);
assert.equal(nestedParts.pages.length, 2);
assert.equal(nestedParts.pages[0].paint, rectangle + image + use);
assert.equal(
    nestedParts.definitions + nestedParts.pages.map((p) => p.before + p.paint + p.after).join(''),
    nested,
);
for (const bad of [
    image + image,
    image.replace('1 2 ' + hash, '1 16384 ' + hash),
    image.replace('1 2 ' + hash, '2 2 ' + hash),
    image.replace('overflow="hidden"', 'overflow="visible"'),
    image.replace('data:image/png;base64,', 'https://example.test/'),
    image.replace('iVBORw0KGgo=', 'iVBORw0KGgo==='),
    image.replace('preserveAspectRatio="none"', 'onload="alert(1)"'),
    image.replace('width="4.000000000"', 'width="0.000000000"'),
    image.replace('viewBox="1.000000000', 'viewBox="0.000000000'),
    image.replace('1 2 ' + hash, '1 0 ' + hash) + rectangle,
    image.replace('-4294967296 0', '4294967297 0'),
    image + '<image href="bad"/>',
    // A raster image without the browser's turning off, a placed page with it.
    image.replace(' style="image-orientation:none"', ''),
    image.replace(' style="image-orientation:none"', ' style="image-orientation:from-image"'),
])
    assert.throws(() => mixed(bad));
// Sections paint: the same placement by a reference to its file's one definition, named by the
// digest its tuple carries; turned as the image would be.
const referred = image
    .replace(
        / style="image-orientation:none" preserveAspectRatio="none" href="[^"]*"\/>/,
        ` href="#litryn-image-${hash}"/>`,
    )
    .replace('<image ', '<use ');
assert(referred.includes('<use x="-1.000000000"'));
assert(same(mixed(rectangle + referred + use + rule), mixed(rectangle + referred + use + rule)));
assert(!same(mixed(referred), mixed(image)));
assert(
    !same(mixed(referred), mixed(referred.replaceAll(hash, 'f'.repeat(64)))),
    'a reference to another picture',
);
mixed(
    referred.replace(
        'x="-1.000000000" y="0.000000000" width="8.000000000" height="6.000000000"',
        'x="0.000000000" y="0.000000000" width="6.000000000" height="8.000000000" transform="matrix(0.000000000 1.000000000 1.000000000 0.000000000 0.000000000 -1.000000000)"',
    ),
);
for (const bad of [
    referred.replace(`#litryn-image-${hash}`, `#litryn-image-${'0'.repeat(64)}`),
    referred.replace(' href=', ' style="image-orientation:none" href='),
    referred.replace('<use ', '<image '),
    referred.replace(`#litryn-image-${hash}`, `#litryn-image-${hash.slice(1)}`),
    referred.replace(`#litryn-image-${hash}`, 'https://example.test/#x'),
    image.replace('<image ', '<use '),
])
    assert.throws(() => mixed(bad));
// An EXIF orientation: the stored picture from the origin under one of EXIF's seven turns.
const turned = (turn, at = 'x="0.000000000" y="0.000000000"') =>
    image.replace(
        'x="-1.000000000" y="0.000000000" width="8.000000000" height="6.000000000"',
        `${at} width="6.000000000" height="8.000000000" transform="matrix(${turn} 0.000000000 -1.000000000)"`,
    );
for (const turn of [
    '-1.000000000 0.000000000 0.000000000 1.000000000',
    '-1.000000000 0.000000000 0.000000000 -1.000000000',
    '1.000000000 0.000000000 0.000000000 -1.000000000',
    '0.000000000 1.000000000 1.000000000 0.000000000',
    '0.000000000 1.000000000 -1.000000000 0.000000000',
    '0.000000000 -1.000000000 -1.000000000 0.000000000',
    '0.000000000 -1.000000000 1.000000000 0.000000000',
])
    assert(same(mixed(turned(turn)), mixed(turned(turn))), turn);
for (const bad of [
    turned('1.000000000 0.000000000 0.000000000 1.000000000'),
    turned('0.000000000 0.000000000 0.000000000 1.000000000'),
    turned('1.000000000 1.000000000 0.000000000 1.000000000'),
    turned('0.500000000 0.000000000 0.000000000 1.000000000'),
    turned('0.000000000 1.000000000 -1.000000000 0.000000000', 'x="1.000000000" y="0.000000000"'),
    turned('0.000000000 1.000000000 -1.000000000 0.000000000').replace(
        ' style="image-orientation:none"',
        '',
    ),
])
    assert.throws(() => mixed(bad));
console.log(
    'PASS exact clipped PNG paint/bytes/metadata, nesting, mixed order and closed inert markup; ' +
        "EXIF's seven turns admitted, others refused",
);

// A placed PDF page's box, an SVG image of the producer's exact markup and nothing else.
const placedBox = (name, notice = 'placed PDF pages paint in PDF output only') => {
    const text =
        'font-family="sans-serif" font-size="0.200000000" text-anchor="middle" fill="#3d3a33"';
    return Buffer.from(
        '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 8.000000000 6.000000000" preserveAspectRatio="none">' +
            '<rect width="8.000000000" height="6.000000000" fill="#f2efe8" stroke="#8c8577" stroke-width="0.040000000"/>' +
            '<path d="M0 0L8.000000000 6.000000000M8.000000000 0L0 6.000000000" stroke="#cfc9bc" stroke-width="0.040000000"/>' +
            `<text x="4.000000000" y="2.960000000" ${text}>${name}, page 2</text>` +
            `<text x="4.000000000" y="3.280000000" ${text}>${notice}</text></svg>`,
    ).toString('base64');
};
const placed = image
    .replace(' style="image-orientation:none"', '')
    .replace('data:image/png;base64,iVBORw0KGgo=', 'data:image/svg+xml;base64,');
const placedPage = (data) => placed.replace('svg+xml;base64,', 'svg+xml;base64,' + data);
assert(
    same(mixed(placedPage(placedBox('leaflet.pdf'))), mixed(placedPage(placedBox('leaflet.pdf')))),
);
assert(
    !same(mixed(placedPage(placedBox('leaflet.pdf'))), mixed(placedPage(placedBox('cover.pdf')))),
);
for (const bad of [
    placedBox('a<b.pdf'),
    placedBox('leaflet.pdf', 'placed PDF pages paint here'),
    placedBox('leaflet.pdf').slice(0, -8),
    Buffer.from('<svg xmlns="http://www.w3.org/2000/svg"><script>alert(1)</script></svg>').toString(
        'base64',
    ),
])
    assert.throws(() => mixed(placedPage(bad)));
console.log("PASS a placed PDF page previews as its box, in the producer's exact markup only");

// Independently written composition markup, in the producer's fixed spelling: negative
// coordinates, a filled path, scopes, clip, mask and adjustment definitions. Source ids pass 512.
const negative =
    '<path data-graphic="1 600 0 -2147483648 -4294967296 2147483648 4294967296 0 1 2 3" d="M -0.500000000 -1.000000000 L 0.500000000 -1.000000000 L 0.500000000 1.000000000 L -0.500000000 1.000000000 Z" fill="#010203" pointer-events="none"/>';
const filled =
    '<path data-graphic="1 601 2 0 0 4294967296 4294967296 0 90 60 120" d="M 0.000000000 0.000000000 L 1.000000000 0.000000000 Q 1.500000000 0.500000000 1.000000000 1.000000000 C 0.500000000 1.250000000 0.250000000 1.250000000 0.000000000 1.000000000 Z" fill="#5a3c78" pointer-events="none"/>';
const offPageImage =
    '<svg data-image="1 602 ' +
    hash +
    ' -2147483648 0 11596411699 8589934592 -2147483648 0 11596411699 8589934592 -2147483648 0 11596411699 8589934592" x="-0.500000000" y="0.000000000" width="3.200000000" height="2.000000000" viewBox="-0.500000000 0.000000000 3.200000000 2.000000000" overflow="hidden" pointer-events="none"><image x="-0.500000000" y="0.000000000" width="3.200000000" height="2.000000000" style="image-orientation:none" preserveAspectRatio="none" href="data:image/png;base64,iVBORw0KGgo="/></svg>';
// A window outside the frame is still inside the image: the frame does not bound what shows.
const adjustedImage = (filter) =>
    '<svg data-image="1 603 ' +
    hash +
    ' 4294967296 4294967296 8589934592 8589934592 12884901888 4294967296 17179869184 8589934592 0 0 21474836480 8589934592" x="3.000000000" y="1.000000000" width="1.000000000" height="1.000000000" viewBox="3.000000000 1.000000000 1.000000000 1.000000000" overflow="hidden" pointer-events="none"><image x="0.000000000" y="0.000000000" width="5.000000000" height="2.000000000" style="image-orientation:none" filter="url(#' +
    filter +
    ')" preserveAspectRatio="none" href="data:image/png;base64,iVBORw0KGgo="/></svg>';
const clipDefinition =
    '<clipPath id="litryn-clip-0_1"><path d="M 0.000000000 0.000000000 L 3.000000000 0.000000000 L 3.000000000 1.500000000 Z"/></clipPath>';
const emptyClip = '<clipPath id="litryn-clip-0_2"></clipPath>';
const filterDefinition = (slope = '1.300000000') =>
    `<filter id="litryn-adjust-0_1" color-interpolation-filters="sRGB" x="0" y="0" width="1" height="1"><feComponentTransfer><feFuncR type="linear" slope="${slope}" intercept="0.100000000"/><feFuncG type="linear" slope="${slope}" intercept="0.100000000"/><feFuncB type="linear" slope="${slope}" intercept="0.100000000"/></feComponentTransfer></filter>`;
const maskOpen =
    '<mask id="litryn-mask-0_1" mask-type="alpha" maskUnits="userSpaceOnUse" x="-1.000000000" y="-1.000000000" width="10.500000000" height="13.000000000">';
const matrix = 'matrix(0.990268069 0.139173101 -0.139173101 0.990268069 3.250000000 0.500000000)';
const composed =
    clipDefinition +
    `<g data-scope="1" transform="${matrix}" clip-path="url(#litryn-clip-0_1)" opacity="0.500000000">` +
    negative +
    use +
    '</g>' +
    maskOpen +
    offPageImage +
    '</mask>' +
    '<g data-scope="1" mask="url(#litryn-mask-0_1)"><g data-scope="1">' +
    filled +
    '</g></g>' +
    // The same artwork again, as a second use paints it: the same source id, a new mask.
    maskOpen.replace('0_1', '0_2') +
    offPageImage +
    '</mask><g data-scope="1" mask="url(#litryn-mask-0_2)">' +
    use +
    '</g>' +
    filterDefinition() +
    adjustedImage('litryn-adjust-0_1') +
    emptyClip +
    '<g data-scope="1" clip-path="url(#litryn-clip-0_2)"></g>';
const scoped = mixed(composed);
// In sections paint a mask's picture is a reference to its file's definition; text it never holds.
const referring = (image) =>
    image
        .replace(
            / style="image-orientation:none" preserveAspectRatio="none" href="[^"]*"\/>/,
            ` href="#litryn-image-${hash}"/>`,
        )
        .replace('<image ', '<use ');
assert(!same(mixed(composed.replaceAll(offPageImage, referring(offPageImage))), scoped));
assert.throws(
    () => mixed(composed.replace(offPageImage, referring(offPageImage) + use)),
    /mask holds text/,
);
assert.equal(scoped.draws.length, 2);
assert(same(scoped, mixed(composed)));
assert.equal(scoped.runs.length, 2);
// Whole-page reuse: an equal page returns the retained value, any change repaints.
const scopedPage = paintPage(composed);
const retained = window.litrynPrepareVisualPaint(scopedPage, paths);
assert.equal(window.litrynPrepareVisualPaint(scopedPage, paths, retained), retained);
for (const change of [
    (x) => x.replace('opacity="0.500000000"', 'opacity="0.600000000"'),
    (x) => x.replace('3.250000000 0.500000000)', '3.250000000 0.750000000)'),
    (x) => x.replace('L 3.000000000 1.500000000 Z', 'L 3.000000000 1.250000000 Z'),
    (x) => x.replace('C 0.500000000 1.250000000', 'C 0.500000000 1.500000000'),
    (x) => x.replaceAll('slope="1.300000000"', 'slope="1.200000000"'),
]) {
    const next = window.litrynVisualPaint(paintPage(change(composed)), paths);
    assert(!same(scoped, next));
    assert.notEqual(
        window.litrynPrepareVisualPaint(paintPage(change(composed)), paths, retained),
        retained,
    );
}
// A figure's scope names its figure, and an object in text its story and index among the story's
// figures, with how Select takes it when it stands free (the editor's handles over it).
for (const named of [
    '<g data-scope="1" data-figure="text 0" data-object="text 42" data-free="size">',
    '<g data-scope="1" data-object="text 42" data-free="move">',
    '<g data-scope="1" data-object="text 42">',
])
    assert.equal(
        mixed(named + use + '</g>').draws.length,
        mixed('<g data-scope="1">' + use + '</g>').draws.length,
    );
for (const bad of [
    '<g>' + use + '</g>',
    '<g data-scope="1" data-object="text x">' + use + '</g>',
    '<g data-scope="1" data-object="text 4" data-figure="text 0">' + use + '</g>',
    '<g data-scope="1" data-free="size">' + use + '</g>',
    '<g data-scope="1" data-object="text 4" data-free="any">' + use + '</g>',
    '<g data-scope="1">' + use,
    use + '</g>',
    '<g data-scope="2">' + use + '</g>',
    '<g data-scope="1" onclick="bad()">' + use + '</g>',
    '<g data-scope="1" opacity="0.000000000">' + use + '</g>',
    '<g data-scope="1" opacity="1.500000000">' + use + '</g>',
    '<g data-scope="1" transform="rotate(4)">' + use + '</g>',
    '<g data-scope="1" clip-path="url(#litryn-clip-0_9)">' + use + '</g>',
    '<g data-scope="1" mask="url(#litryn-mask-0_9)">' + use + '</g>',
    '<g data-scope="1" clip-path="url(https://example.test/)">' + use + '</g>',
    clipDefinition.replace('litryn-clip-0_1', 'litryn-clip-3_1'),
    clipDefinition + clipDefinition,
    clipDefinition.replace(' Z', ' A 1 1'),
    clipDefinition.replace('<path d=', '<circle d='),
    '<clipPath id="other"></clipPath>',
    filterDefinition().replace('litryn-adjust-0_1', 'evil'),
    filterDefinition().replace(
        'feFuncG type="linear" slope="1.300000000"',
        'feFuncG type="linear" slope="1.200000000"',
    ),
    filterDefinition().replace('feFuncR', 'feImage'),
    adjustedImage('litryn-adjust-0_1'),
    maskOpen + use + '</mask>',
    maskOpen + offPageImage,
    offPageImage + '</mask>',
    maskOpen.replace('mask-type="alpha"', 'mask-type="luminance"') + offPageImage + '</mask>',
    // A mask's region is its page and an inch around it: four numbers, a size never negative.
    maskOpen.replace('width="10.500000000"', 'width="-10.500000000"') + offPageImage + '</mask>',
    maskOpen.replace(' x="-1.000000000"', '') + offPageImage + '</mask>',
    '<script>bad()</script>' + clipDefinition,
    // The fill rule is non-zero, never written (LANGUAGE §5).
    filled.replace(' fill=', ' fill-rule="evenodd" fill='),
    clipDefinition.replace('"/></clipPath>', '" clip-rule="evenodd"/></clipPath>'),
    filled.replace(' Q 1.500000000 0.500000000', ' Q 1.500000000'),
    filled.replace(' Q ', ' A '),
    filled.replace('1 601 2', '1 601 3'),
    rectangle.replace('fill="#ff8000"', 'fill-rule="evenodd" fill="#ff8000"'),
    negative.replace('-0.500000000 -1.000000000', '-0.500000000 -2000000.000000000'),
    filled.replace('M 0.000000000', 'L 0.000000000'),
])
    assert.throws(() => mixed(bad), undefined, bad.slice(0, 80));
console.log(
    'PASS closed composition markup: negative coordinates, filled paths, scopes, clips, masks, adjustments, repeated artwork',
);

// A placed SVG's paint: an even-odd fill, an even-odd clip on a scope, a stroke's miter limit.
const evenOddFill = filled.replace('" pointer-events', '" fill-rule="evenodd" pointer-events');
const evenOddScope =
    clipDefinition.replace('"/></clipPath>', '" clip-rule="evenodd"/></clipPath>') +
    '<g data-scope="1" clip-path="url(#litryn-clip-0_1)">' +
    filled +
    '</g>';
const dashedOutline = insideStroke.replace(' clip-path="url(#litryn-clip-0_1)"', '');
const mitred = dashedOutline.replace(
    ' stroke-linejoin="round"',
    ' stroke-linejoin="round" stroke-miterlimit="8.000000000"',
);
assert(!same(mixed(evenOddFill), mixed(filled)));
assert(same(mixed(evenOddScope), mixed(evenOddScope)));
assert(!same(mixed(mitred), mixed(dashedOutline)));
for (const bad of [
    mitred.replace(' fill="none"', ' fill="none" fill-rule="evenodd"'),
    mitred.replace('8.000000000', '0.500000000'),
    mitred.replace('8.000000000', '2000.000000000'),
    evenOddScope.replace('<g data-scope="1" clip', '<g data-scope="1" opacity="0.500000000" clip'),
])
    assert.throws(() => mixed(bad), undefined, bad.slice(0, 80));
console.log("PASS a placed SVG's even-odd fills and scope clips and its miter limits, exactly");

// Execute the actual stage grouping block, with minimal DOM ownership adapters.
// This detects lost mixed order without copying its element-selection predicate.
const shell = await fs.readFile('app/evaluated_preview.js', 'utf8');
const beginGroup = shell.indexOf(
    "const group = document.createElementNS('http://www.w3.org/2000/svg', 'g');",
);
assert(
    beginGroup >= 0 &&
        shell.indexOf(
            "const group = document.createElementNS('http://www.w3.org/2000/svg', 'g');",
            beginGroup + 1,
        ) < 0,
);
const endGroup = shell.indexOf('return group;', beginGroup) + 'return group;'.length;
const groupOwner = new Function('document', 'svg', shell.slice(beginGroup, endGroup));
const nodes = [
    ['rect', 'rect.paper'],
    ['svg', 'svg[data-image]'],
    ['foreignObject', 'foreignObject[data-glyphs]'],
    ['path', 'path[data-graphic]'],
    ['svg', 'svg[data-image]'],
    ['clipPath', 'clipPath'],
    ['g', 'g[data-scope]'],
    ['mask', 'mask'],
    ['filter', 'filter'],
].map(([localName, selector], i) => ({
    localName,
    ordinal: i,
    matches: (s) => s.split(', ').includes(selector),
}));
const resultGroup = groupOwner(
    {
        createElementNS: () => ({
            children: [],
            append(node) {
                this.children.push(node);
            },
        }),
    },
    { children: nodes },
);
assert.deepEqual(
    resultGroup.children.map((n) => n.ordinal),
    [0, 1, 2, 3, 4, 5, 6, 7, 8],
    'actual installation owner preserves complete text/shape/image/scope order',
);
console.log('PASS actual stage paint grouping retains image/text/shape order');

// Exact current-page memoization is independent of the visual-equivalence key:
// diagnostics, transforms, resource spelling and bytes must all still match.
const plain = (x) =>
    JSON.parse(
        JSON.stringify(x, (_, v) =>
            v instanceof Map || Object.prototype.toString.call(v) === '[object Map]' ? [...v] : v,
        ),
    );
const memo = window.litrynPrepareVisualPaint(parts.pages[0], paths);
assert.deepEqual(plain(memo.visual), plain(window.litrynVisualPaint(parts.pages[0], paths)));
assert.equal(window.litrynPrepareVisualPaint(parts.pages[0], new Map(paths), memo), memo);
const unrelated = new Map([...paths, ['g1', '<path id="g1" d="M99"/>']]);
assert.equal(
    window.litrynPrepareVisualPaint(parts.pages[0], unrelated, memo),
    memo,
    'Unused resource does not invalidate exact used dependencies',
);
const unrelatedG13 = new Map([...unrelated, [g13, `<path id="${g13}" d="M1"/>`]]);
for (const replacement of [
    diagnostic(use),
    use.replace(',2,-3,', ',3,-3,'),
    use.replace(',-3,', ',-4,'),
    use + use,
]) {
    const page = { ...parts.pages[0], paint: replacement };
    const actual = window.litrynPrepareVisualPaint(page, unrelatedG13, memo);
    assert.notEqual(actual, memo);
    assert.deepEqual(plain(actual.visual), plain(window.litrynVisualPaint(page, unrelatedG13)));
}
const resized = { ...parts.pages[0], before: parts.pages[0].before.replace('576', '577') };
assert.notEqual(window.litrynPrepareVisualPaint(resized, paths, memo), memo);
const changedBank = new Map(paths);
changedBank.set(g12, `<path id="${g12}" d="M88"/>`);
// Keep the verified page unread through an unrelated change of definitions.
// A changed used outline still rebuilds against the new path, even if the
// previous paint was shown pending across several changes of the bank.
{
    const keyed = { ...parts.pages[0], keys: ['lead', 'line'] };
    const held = window.litrynPrepareVisualPaint(keyed, paths, null, 'original');
    let reads = 0;
    const candidate = {
        before: keyed.before,
        keys: [...keyed.keys],
        get paint() {
            reads++;
            return keyed.paint;
        },
    };
    const kept = window.litrynPrepareVisualPaint(candidate, unrelated, held, 'more');
    assert.equal(kept, held);
    assert.equal(window.litrynPrepareVisualPaint(candidate, paths, kept, 'original'), held);
    assert.equal(reads, 0);
    const changed = window.litrynPrepareVisualPaint(candidate, changedBank, held, 'different');
    assert.notEqual(changed, held);
    assert.deepEqual(plain(changed.visual), plain(window.litrynVisualPaint(keyed, changedBank)));
    assert.throws(
        () => window.litrynPrepareVisualPaint(candidate, new Map(), held, null),
        /Missing native outline/,
    );
    for (const keys of [null, ['line', 'lead'], ['lead'], ['lead', 'other']]) {
        candidate.keys = keys;
        reads = 0;
        assert.equal(window.litrynPrepareVisualPaint(candidate, paths, held, 'original'), held);
        assert(reads > 0);
    }
}
const refreshed = window.litrynPrepareVisualPaint(parts.pages[0], changedBank, memo);
assert.notEqual(refreshed, memo);
assert.deepEqual(
    plain(refreshed.visual),
    plain(window.litrynVisualPaint(parts.pages[0], changedBank)),
);
assert.throws(
    () => window.litrynPrepareVisualPaint(parts.pages[0], new Map(), memo),
    /Missing native outline/,
);
assert.throws(() =>
    window.litrynPrepareVisualPaint(
        { ...parts.pages[0], paint: use.replace('data-glyphs="0,', 'data-glyphs="00,') },
        paths,
        memo,
    ),
);
assert.equal(
    window.litrynPrepareVisualPaint(parts.pages[0], paths, memo),
    memo,
    'Failed candidate leaves previous value intact',
);
assert.notEqual(
    window.litrynPrepareVisualPaint(parts.pages[0], paths),
    memo,
    'Null previous is a full recomputation control',
);
console.log(
    'PASS exact-page paint preparation, fresh diagnostics, dependency replacement/refusal and full control',
);

// A line is parsed once by its text: a run whose lines changed parses only those, and a line
// moved under another header keeps its parse; always exactly what a full parse gives.
{
    const g = (glyph) => 'g' + ((1n << 32n) + BigInt(glyph)).toString();
    const bank = new Map(
        [2, 3, 4, 5].map((glyph) => [g(glyph), `<path id="${g(glyph)}" d="M${glyph} 0"/>`]),
    );
    const base = fields0.join(',');
    const records = [base, ',,3,7', ',,4,9,,,,,,,,1,1', ';', ',,5,11', ',,2,13,,,,,,,,2,2'];
    const runText = (list) => line(list.join(';').replace(';;', ';'));
    const pageOf = (list) => paintPage(runText(list));
    const decoded = (visual) =>
        JSON.parse(JSON.stringify(visual.draws.map((d) => [d.id, d.fields, d.matrix, d.fill])));
    const memo = window.litrynPrepareVisualPaint(pageOf(records), bank);
    const variants = [
        records,
        records.map((r, i) => (i === 2 ? ',,4,10' : r)),
        records.map((r, i) => (i === 1 ? ',,3,8,,6' : r)),
        [...records, ',,3,15'],
        records.slice(0, 3),
        records.map((r, i) => (i === 0 ? base.replace(',-3,', ',-4,') : r)),
        [records[0], ',,4,7', ...records.slice(2)],
    ];
    for (const list of variants) {
        const page = pageOf(list);
        assert.deepEqual(
            decoded(window.litrynPrepareVisualPaint(page, bank, memo).visual),
            decoded(window.litrynVisualPaint(page, bank)),
            list.join(';'),
        );
    }
    const missing = new Map([...bank].filter(([id]) => id !== g(2)));
    assert.throws(
        () => window.litrynVisualPaint(pageOf(records), missing, memo.visual),
        /Missing native outline/,
    );
    console.log('PASS a line is parsed once by its text, exactly as a full parse');
}

// Lines under headers: a record's line, x, y, cluster and logical start are its header's plus its
// own, so the same line text under another header is the same glyphs moved; a header per line.
{
    const text = fields0.join(','),
        moved = (heads, lines) =>
            window.litrynVisualPaint(
                { ...parts.pages[0], paint: `<g data-lines="${heads}" data-glyphs="${lines}"/>` },
                paths,
            ).draws,
        two = moved('0,0,0,0,0;1,4294967296,8589934592,5,7', `${text}|${text}`);
    assert.equal(two.length, 2);
    const plain = (value) => JSON.parse(JSON.stringify(value));
    assert.deepEqual(plain(two[0].fields), fields0);
    assert.deepEqual(
        plain(two[1].fields),
        fields0.map((v, i) =>
            i === 0
                ? '1'
                : i === 3
                  ? String(4294967296 - 3)
                  : i === 4
                    ? String(8589934592 + 4)
                    : i === 11
                      ? '5'
                      : i === 12
                        ? '7'
                        : v,
        ),
    );
    assert.equal(two[1].matrix[4], two[0].matrix[4] + 1);
    assert.equal(two[1].matrix[5], two[0].matrix[5] + 2);
    // Exact past 2^53: the sum is decimal, not floating.
    const far = moved('0,0,0,18446744073709551000,0', text)[0].fields;
    assert.equal(far[11], '18446744073709551000');
    for (const [heads, lines] of [
        ['0,0,0,0,0', `${text}|${text}`],
        ['0,0,0,0,0;0,0,0,0,0', text],
        ['0,0,0,0', text],
        ['0,0,0,0,0,0', text],
        ['0,00,0,0,0', text],
        ['', ''],
    ])
        assert.throws(() => moved(heads, lines), undefined, `${heads} | ${lines}`);
    // Draws of one parsed line compare by their header's x and y alone, as their fields do:
    // line, cluster and logical start are diagnostics.
    const [p, q, r] = moved('0,0,0,0,0;7,0,0,9,11;0,1,0,0,0', `${text}|${text}|${text}`);
    const fieldsSame = (a, b) =>
        a.id === b.id &&
        [...Array(15).keys()].every((i) => [0, 11, 12].includes(i) || a.fields[i] === b.fields[i]);
    assert(p.record === q.record && p.record === r.record, 'one parse per line text');
    assert.equal(window.litrynDrawSame(p, q), true);
    assert.equal(window.litrynDrawSame(p, r), false);
    assert.equal(window.litrynDrawSame(p, q), fieldsSame(p, q));
    assert.equal(window.litrynDrawSame(p, r), fieldsSame(p, r));
    console.log('PASS line headers: moved lines translate exactly, malformed headers refuse');
}

// A kept page keeps its section at commit but takes its new place in a spread (LANGUAGE §7): its
// section tag is read from the page's text as the HTML parser reads it, and binding writes the
// attributes that differ and drops those the tag lacks (the actual code, run on minimal attribute
// owners). A page moving into a spread takes `data-spread` and its place, one leaving it drops
// both, and an unchanged one is not written.
{
    const tagStart = shell.indexOf('const litrynSectionTag = ');
    const sectionTag = new Function(
        shell.slice(tagStart, shell.indexOf('\n};\n', tagStart) + 3) + 'return litrynSectionTag;',
    )();
    const geometry = await fs.readFile('app/native_geometry.js', 'utf8');
    const bindStart = geometry.indexOf('for (const a of [...section.attributes])');
    assert(bindStart >= 0);
    const bindEnd = geometry.indexOf('page.attributes = attributes;', bindStart);
    const bind = new Function('section', 'attributes', geometry.slice(bindStart, bindEnd));
    // An attribute owner: its values, the writes made to it, and `attributes` as a section has them.
    const owner = (values) => ({
        values: { ...values },
        writes: 0,
        get attributes() {
            return Object.keys(this.values).map((name) => ({ name }));
        },
        getAttribute(name) {
            return Object.hasOwn(this.values, name) ? this.values[name] : null;
        },
        setAttribute(name, value) {
            this.writes++;
            this.values[name] = String(value);
        },
        removeAttribute(name) {
            this.writes++;
            delete this.values[name];
        },
    });
    const keep = (section, before) => {
        const tag = sectionTag(before + '<s' + 'vg class="page" width="1">');
        assert(tag, before);
        bind(section, tag);
    };
    const place = '--spread-left:612px;--spread-rise:0px';
    const alone = owner({ 'data-page': '2' });
    keep(alone, `<section data-page="2" data-spread="first" style="${place}">`);
    assert.deepEqual(alone.values, { 'data-page': '2', 'data-spread': 'first', style: place });
    const writes = alone.writes;
    keep(alone, `<section data-page="2" data-spread="first" style="${place}">`);
    assert.equal(alone.writes, writes, 'an unchanged place is not written');
    keep(alone, `<section data-page="2" data-spread="last" style="${place}">`);
    assert.equal(alone.values['data-spread'], 'last');
    keep(alone, '<section data-page="2">');
    assert.deepEqual(alone.values, { 'data-page': '2' });
    // A tag the parser could read otherwise is not read: the page is parsed again.
    for (const before of [
        '<section data-page="2" title="a&amp;b">',
        '<section data-page="2" data-page="3">',
        '<section data-page="2" hidden>',
        "<section data-page='2'>",
        '<section  data-page="2">',
        '<div data-page="2">',
    ])
        assert.equal(sectionTag(before), null, before);
    console.log('PASS a kept page takes its new place in a spread, and leaves one');
}
// A page of `count` lines of 60 glyphs, line k's first glyph at `at(k)` and its header's y at
// `y(k)`; each page's text is a string of its own, as one read from a publication is.
const linedPage = (count, at, y = (k) => k * 60000000) => {
    const lines = Array.from({ length: count }, (_, k) => k),
        glyph = (k, n) => (n ? `,,,${at(k) + n * 1000},,,,,,,,${n},${n}` : `0,1,2,${at(k)},`),
        glyphs = (k) => Array.from({ length: 60 }, (_, n) => glyph(k, n) + (n ? '' : '4,5,1,6,')),
        text = lines.map((k) => glyphs(k).join(';').replace('1,6,', '1,6,2048,1,1,0,0,1,0'));
    const headers = lines.map((k) => `${k},3221225472,${y(k)},0,0`).join(';');
    const paint = `<g data-lines="${headers}" data-glyphs="${text.join('|')}"/>`;
    return paintPage(Buffer.from(paint).toString('latin1'));
};
{
    const drawn = (page, previous) => window.litrynPrepareVisualPaint(page, paths, previous),
        linesOf = (paint) => paint.visual.shown[0].lines,
        at = (k) => 1000000000 + k,
        was = drawn(linedPage(20, at));
    // A letter typed in line 7 makes that line's glyphs anew and keeps every other's.
    const typedPage = linedPage(20, (k) => at(k) + (k === 7 ? 500000 : 0)),
        typed = drawn(typedPage, was);
    linesOf(typed).forEach((line, k) => assert.equal(line === linesOf(was)[k], k !== 7, `${k}`));
    assert.deepEqual(plain(typed.visual), plain(window.litrynVisualPaint(typedPage, paths)));
    assert(window.litrynVisualEqual(was.visual, drawn(linedPage(20, at)).visual, paths, paths));
    // A line put in before line 3: what stood above stays, and what moved down is drawn there by
    // the same glyphs.
    const enteredPage = linedPage(21, (k) => at(k < 3 ? k : k === 3 ? 900 : k - 1)),
        entered = drawn(enteredPage, was);
    linesOf(entered).forEach((line, k) => {
        assert.equal(line === linesOf(was)[k], k < 3, `line ${k} stands`);
        if (k > 3) assert.equal(line.parsed, linesOf(was)[k - 1].parsed, `line ${k} moved`);
    });
    assert.deepEqual(plain(entered.visual), plain(window.litrynVisualPaint(enteredPage, paths)));
    // A line taken out above lines that stay where they were, as in a column set from its foot.
    const footed = linedPage(
        19,
        (k) => at(k < 3 ? k : k + 1),
        (k) => (k < 3 ? k : k + 1) * 60000000,
    );
    footed.paint = footed.paint.replace(/data-lines="[^"]*"/, (headers) =>
        headers.replace(/(?<=[";])([0-9]+)(?=,)/g, (k) => (Number(k) < 3 ? k : Number(k) + 1)),
    );
    const left = linesOf(drawn(footed, was));
    left.forEach((line, k) => assert.equal(line, linesOf(was)[k < 3 ? k : k + 1], `line ${k}`));
    // An outline gone is refused for a line that stands as for one drawn anew.
    assert.throws(
        () => window.litrynPrepareVisualPaint(typedPage, new Map(), was),
        /Missing native outline/,
    );
    console.log('PASS a letter draws its line anew and keeps the glyphs of the others');
}
{
    // What a letter leaves behind is its line, never the text of its page; and what many leave is
    // bounded, however long the person types.
    v8.setFlagsFromString('--expose_gc');
    const collect = vm.runInNewContext('gc'),
        heap = () => (collect(), collect(), process.memoryUsage().heapUsed);
    let shown = null;
    // Letters `from` to `to` typed in the third line of a page of `count`.
    const type = (count, from, to) => {
        for (let n = from; n < to; ++n)
            shown = window.litrynPrepareVisualPaint(
                linedPage(count, (k) => 2000000000 + k + (k === 2 ? n * 7919 : 0)),
                paths,
                shown,
            );
        return heap();
    };
    const page = linedPage(60, () => 2000000000).paint.length,
        start = type(60, 0, 20),
        letters = 200,
        each = (type(60, 20, 20 + letters) - start) / letters;
    assert(each < page * 0.6, `a letter leaves ${each} bytes, its page's text is ${page}`);
    const most = type(3, 220, 3600),
        later = type(3, 3600, 6900);
    assert(later < most * 1.1, `typing on keeps growing: ${most} then ${later} bytes`);
    console.log(`PASS a letter leaves ${Math.round(each)} bytes of a page of ${page}, and no more`);
}
