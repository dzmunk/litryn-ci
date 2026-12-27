import assert from 'node:assert/strict';
import { test } from 'node:test';
import language from '../../../../docs/LANGUAGE.md';
import { emptyText, STYLE_FIELDS } from './style_fields';

/** The Default column of LANGUAGE's table of `options`, by option. */
function defaults(options: string) {
    const from = language.indexOf(`<!-- options: ${options} -->`);
    const table = language.slice(from, language.indexOf('<!-- options:end -->', from));
    const rows = table
        .split('\n')
        .flatMap((line) => (line.startsWith('|') ? [line.split(' | ')] : []));
    const column = (name: string) => rows[0]!.findIndex((cell) => cell.replace('| ', '') === name);
    const [option, value] = [column('Option'), column('Default')];
    return new Map(rows.slice(2).map((r) => [r[option]!.replace(/[|` ]/g, ''), r[value]!]));
}

test('what a field shows where nothing writes it is the default of its option in LANGUAGE', () => {
    const properties = new Map([
        ...defaults('text, named text'),
        ...defaults('paragraph'),
        ...defaults('paragraph box'),
        ...defaults('line'),
    ]);
    // A part of the box's stroke: its line's width, or an edge's own line.
    const part = (name: string) =>
        name.endsWith('-width') && name !== 'font-width' && name !== 'box-width'
            ? 'stroke.width'
            : name.replace(/^rule-(top|bottom)$/, 'stroke');
    const told = STYLE_FIELDS.filter((field) => field.unset !== undefined);
    assert.equal(told.length > 40, true, `${told.length} fields`);
    for (const { name, unset } of told) {
        const row = properties.get(part(name));
        assert.equal(row?.includes(unset!), true, `${name}: ${unset}, in LANGUAGE ${row}`);
    }
});

test('an empty field of a style says what holds, by its choice’s name, or what it takes', () => {
    const says = (name: string) => emptyText(STYLE_FIELDS.find((field) => field.name === name)!);
    assert.equal(says('italic'), 'Off');
    assert.equal(says('hyphenate-across'), 'Columns and pages');
    assert.equal(says('slant'), '0deg');
    assert.equal(says('hyphenate-limit'), '0 for no limit');
    // A heading keeps with the next paragraph and balances its lines; other text does not.
    assert.equal(says('keep-with-next'), undefined);
    assert.equal(says('balance-lines'), undefined);
});
