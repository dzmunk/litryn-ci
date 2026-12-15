import { test } from 'node:test';
import assert from 'node:assert/strict';
import {
    amountRatio,
    amountsValue,
    paragraphAmounts,
    readAmounts,
    spellAmounts,
} from './protrusion_amounts';
import { styleChange } from './style_change';
import { STYLE_FIELDS } from './style_fields';

test('a hang is a percentage from 0 to 100 to one decimal, written as its shortest Ratio', () => {
    assert.equal(amountRatio('70'), '70%');
    assert.equal(amountRatio(' 50.5% '), '50.5%');
    assert.equal(amountRatio('50.0'), '50%');
    assert.equal(amountRatio('100'), '100%');
    for (const refused of ['100.1', '-1', '50.05', '', 'x', '1e2'])
        assert.equal(amountRatio(refused), null);
});

test('a list as Source writes it reads as its entries and spells back the same', () => {
    const written =
        '[(characters: ".,", right: 70%), (characters: "“\\"\\\\", left: 50.5%, right: 0%)]';
    const entries = readAmounts(written);
    assert.deepEqual(entries, [
        { characters: '.,', right: '70%' },
        { characters: '“"\\', left: '50.5%', right: '0%' },
    ]);
    assert.equal(spellAmounts(entries!), written);
    // Spaces, comments, a trailing comma, fields in any order and escapes all read.
    assert.deepEqual(readAmounts('[ -- hangs\n (right: 100%, characters: "\\u{2014}\\t",), ]'), [
        { characters: '—\t', right: '100%' },
    ]);
    assert.deepEqual(readAmounts('[]'), []);
    assert.equal(spellAmounts([]), '[]');
});

test('one entry reads and spells alone, without brackets, and in brackets reads the same', () => {
    const alone = '(characters: "-", left: 0%, right: 100%)';
    const entry = { characters: '-', left: '0%', right: '100%' };
    assert.deepEqual(readAmounts(alone), [entry]);
    assert.deepEqual(readAmounts(`[${alone}]`), [entry]);
    assert.equal(spellAmounts([entry]), alone);
});

test('a list written otherwise is not read as entries', () => {
    for (const other of [
        'hangs',
        '[(characters: ".")]',
        '[(left: 10%)]',
        '[(characters: "", left: 10%)]',
        '[(characters: ".", left: 10%, left: 20%)]',
        '[(characters: ".", top: 10%)]',
        '[(characters: ".", left: 100.1%)]',
        '[(characters: ".", left: 10.05%)]',
        '[(characters: "\\q", left: 10%)]',
        '[(characters: ".", left: 10%)] x',
        '[(characters: ".", left: 10%) (characters: ",", left: 10%)]',
    ])
        assert.equal(readAmounts(other), null, other);
});

test('a committed list writes its entries, or the empty list, or is refused', () => {
    const target = Array.from({ length: 10 }, (_, i) => String(i));
    const set = paragraphAmounts('[(characters: ".", right: 70%)]');
    assert.notEqual(typeof set, 'string');
    assert.deepEqual((set as (t: string[]) => unknown)(target), {
        kind: 'paragraph-fields',
        target,
        action: 'set',
        amounts: [{ characters: '.', right: '70%' }],
    });
    const none = paragraphAmounts('');
    assert.deepEqual((none as (t: string[]) => unknown)(target), {
        kind: 'paragraph-composition',
        target,
        field: 'protrusion-amounts',
        inherit: false,
        value: 0,
    });
    assert.equal(typeof amountsValue('[(characters: ".")]'), 'string');
    const field = STYLE_FIELDS.find((f) => f.name === 'protrusion-amounts')!;
    assert.deepEqual(styleChange('Body', field, '[(characters: "-", left: 0%, right: 100%)]'), {
        kind: 'style-composition',
        style: 'Body',
        field: 'protrusion-amounts',
        inherit: false,
        value: [{ characters: '-', left: '0%', right: '100%' }],
    });
    assert.equal(
        (styleChange('Body', field, '[]') as { value: unknown }).value,
        0,
        'the empty list',
    );
});
