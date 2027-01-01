import { test } from 'node:test';
import assert from 'node:assert/strict';
import { styleChange, styleReset } from './style_change';
import { STYLE_FIELDS } from './style_fields';

const field = (name: string) => STYLE_FIELDS.find((f) => f.name === name)!;
const change = (name: string, typed: string) => styleChange('Body', field(name), typed);
/** The change's fields, which a refusal has none of. */
const parts = (made: unknown) =>
    typeof made === 'string' ? {} : (made as Record<string, unknown>);

test('every field has one name, a known section and a target', () => {
    const names = STYLE_FIELDS.map((f) => f.name);
    assert.equal(new Set(names).size, names.length);
    for (const f of STYLE_FIELDS) {
        // keep-with-next alone counts without a most: any whole number of lines.
        if (f.kind === 'count')
            assert.equal(
                f.min !== undefined && (f.max !== undefined) !== (f.name === 'keep-with-next'),
                true,
                f.name,
            );
        if (f.kind === 'choice' && f.name !== 'first-line-style')
            assert.equal(!!f.choices?.length, true, f.name);
    }
});

test('a length needs a unit, and zero needs none', () => {
    assert.deepEqual(change('first-indent', '12pt'), {
        kind: 'style-paragraph',
        style: 'Body',
        field: 'first-indent',
        inherit: false,
        value: { numerator: '1', denominator: '6' },
        unit: 'pt',
    });
    assert.equal(typeof change('first-indent', '12'), 'string');
    assert.deepEqual(change('end-indent', '0'), {
        kind: 'style-paragraph',
        style: 'Body',
        field: 'end-indent',
        inherit: false,
        value: { numerator: '0', denominator: '1' },
    });
});

test('a hanging first line is negative and more than zero', () => {
    const hanging = change('first-indent', '-1in');
    assert.equal(parts(hanging).negative, true);
    assert.equal(parts(hanging).unit, 'in');
    assert.equal(typeof change('first-indent', '-0pt'), 'string');
    assert.equal(typeof change('leading', '0'), 'string');
});

test('counts and choices are checked', () => {
    assert.equal(typeof change('drop-cap', '11'), 'string');
    const drop = change('drop-cap', '3');
    assert.equal(parts(drop).count, 3);
    const keep = change('keep-with-next', '2');
    assert.equal(parts(keep).keepWithNext, 2);
    assert.equal(parts(change('keep-with-next', '12')).keepWithNext, 12);
    assert.equal(typeof change('keep-with-next', '1.5'), 'string');
    const span = change('span', 'all');
    assert.equal(parts(span).count, 0);
    assert.equal(typeof change('span', '1'), 'string');
    // `none` is one column or lane: what another scope gives is switched off.
    assert.equal(parts(change('span', 'none')).count, 1);
    assert.equal(parts(change('split', 'none')).count, 1);
    assert.equal(parts(change('split', '3')).count, 3);
    for (const bad of ['1', 'all', '2.5']) assert.equal(typeof change('split', bad), 'string', bad);
});

test('character values: size, colour and weight', () => {
    assert.equal(typeof change('font-size', '0pt'), 'string');
    // The source writes a size in the unit typed: the first term's.
    assert.equal(parts(change('font-size', '14pt')).unit, 'pt');
    assert.equal(parts(change('font-size', '5mm + 1pt')).unit, 'mm');
    assert.deepEqual(change('color', '#ff0000'), {
        kind: 'style-property',
        style: 'Body',
        field: 'color',
        inherit: false,
        value: { numerator: String(0xff0000), denominator: '1' },
    });
    const named = change('color', 'accent');
    assert.equal(parts(named).text, 'accent');
    assert.equal(typeof change('font-weight', '1001'), 'string');
    const bold = change('font-weight', 'true');
    assert.equal(parts(bold).boolean, true);
    assert.equal(typeof change('font-family', ''), 'string');
});

test('a paragraph box length is written in points', () => {
    assert.deepEqual(change('stroke-width', '1.5pt'), {
        kind: 'box-edit',
        box: 'Body',
        field: 'stroke-width',
        value: '1.5',
        style: true,
    });
    const rule = change('rule-top-width', '1mm');
    assert.equal(typeof rule, 'string', '1mm is not points to four decimals');
    const width = change('box-width', 'column');
    assert.equal(parts(width).value, 'column');
    const top = change('rule-top', 'none');
    assert.equal(parts(top).edge, 'top');
});

test('Reset removes the style’s own option, a box option or a part of its line by an empty value', () => {
    assert.deepEqual(styleReset('Body', field('leading')), {
        kind: 'style-paragraph',
        style: 'Body',
        field: 'leading',
        inherit: true,
    });
    assert.deepEqual(styleReset('Body', field('hyphenate')), {
        kind: 'style-composition',
        style: 'Body',
        field: 'hyphenate',
        inherit: true,
    });
    const removal = (name: string) => {
        const change = styleReset('Body', field(name));
        assert.equal(typeof change, 'object', name);
        return parts(change).value;
    };
    // `none`, `0` and `column` are values a style writes; Reset takes its own away.
    const names = ['fill', 'stroke', 'stroke-width', 'rule-top', 'rule-top-width', 'rule-bottom'];
    names.push('corner', 'inset', 'inset-top', 'inset-left', 'box-width');
    assert.deepEqual(
        names.map(removal),
        names.map(() => ''),
    );
    // A side of the inset is its own field, sent by its name.
    assert.deepEqual(styleChange('Body', field('inset-right'), '2pt'), {
        kind: 'box-edit',
        box: 'Body',
        field: 'inset-right',
        value: '2',
        style: true,
    });
    assert.deepEqual(styleReset('Body', field('rule-top-width')), {
        kind: 'box-edit',
        box: 'Body',
        field: 'edge-width',
        value: '',
        style: true,
        edge: 'top',
    });
});

test('each option kind travels as its intention', () => {
    for (const value of ['none', 'column', 'frame', 'page', 'left', 'right'])
        assert.equal(parts(change('break-before', value)).breakBefore, value);
    assert.equal(typeof change('break-before', 'changed'), 'string');
    for (const [name, property] of [
        ['keep-with-next', 'keepWithNext'],
        ['orphans', 'count'],
        ['widows', 'count'],
    ] as const) {
        assert.equal(parts(change(name, '8'))[property], 8);
        for (const bad of ['-1', '1.5', '2pt', ...(name === 'keep-with-next' ? [] : ['9'])])
            assert.equal(typeof change(name, bad), 'string');
    }
    assert.deepEqual(parts(change('keep-together', 'true')).count, 1);
    assert.deepEqual(parts(change('space-before', '0')).value, {
        numerator: '0',
        denominator: '1',
    });
    for (const bad of ['0', '-1pt', '1/0pt', '0em', '18446744073709551615/18446744073709551614pt'])
        assert.equal(typeof change('leading', bad), 'string', bad);
    assert.deepEqual(parts(change('leading', '18pt')).value, { numerator: '1', denominator: '4' });
    assert.equal(parts(change('font-family', 'Tinos')).text, 'Tinos');
    // A family list in order, typed with commas or as Source writes it, on the wire one string.
    for (const typed of ['Tinos, Noto Serif Thai', '["Tinos", "Noto Serif Thai"]'])
        assert.equal(parts(change('font-family', typed)).text, 'Tinos\u001fNoto Serif Thai');
    assert.equal(parts(change('font-family', '"Tinos"')).text, 'Tinos');
    assert.equal(typeof change('font-family', 'Tinos, '), 'string');
    assert.equal(parts(change('language', 'en')).text, 'en');
    assert.equal(parts(change('italic', 'false')).boolean, false);
    assert.equal(parts(change('italic', 'toggle')).text, 'toggle');
    assert.equal(parts(change('underline', '(skip: false)')).text, '(skip: false)');
    assert.equal(parts(change('overline', 'none')).boolean, false);
    assert.equal(parts(change('strike', 'none')).text, 'none');
    assert.equal(typeof change('underline', 'false'), 'string');
});

test('a style’s composition writes the source value', () => {
    assert.equal(parts(change('composer', '1')).value, 1);
    assert.equal(typeof change('composer', '2'), 'string');
    assert.equal(parts(change('hyphenate', '1')).value, 1);
    for (const [name, typed] of [
        ['word-spacing.min', '80'],
        ['word-spacing.max', '133%'],
        ['letter-spacing.min', '-0.4'],
        ['glyph-scaling.min', '99.9999'],
    ])
        assert.equal(parts(change(name, typed)).value, `${typed.replace(/%$/, '')}%`);
    for (const [name, bad] of [
        ['glyph-scaling.max', '102.5'],
        ['glyph-scaling.max', '100.00001'],
        ['letter-spacing.min', '5.01'],
        ['word-spacing.min', '49'],
        ['word-spacing.max', '1e2'],
    ])
        assert.equal(typeof change(name, bad), 'string', `${name} ${bad}`);
    assert.equal(parts(change('scoring.line-penalty', '10')).value, 10);
});

test('leading in em writes the exact ratio and is distinct from an absolute length', () => {
    for (const text of ['1.8em', '9/5em']) {
        assert.deepEqual(change('leading', text), {
            kind: 'style-paragraph',
            style: 'Body',
            field: 'leading',
            inherit: false,
            value: { numerator: '9', denominator: '5' },
            unit: 'em',
        });
    }
    for (const invalid of ['-2em', '0em', '2/0em', '2em + 4pt', '7mmem'])
        assert.equal(typeof change('leading', invalid), 'string');
    assert.equal(typeof change('space-after', '2em'), 'string');
});
