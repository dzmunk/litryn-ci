import { test } from 'node:test';
import assert from 'node:assert/strict';
import { DATE_FORMATS, dateChanges, dateText } from './dates';

const day = { year: 2026, month: 12, day: 4 };
const apply = (source: string, made: ReturnType<typeof dateChanges>) =>
    made.changes.reduce((s, c) => s.slice(0, c.from) + c.insert + s.slice(c.to), source);

test('each format shows the date as \\today prints it in the text language', () => {
    assert.deepEqual(
        DATE_FORMATS.map((f) => dateText(day, 'en-us', f)),
        ['December 4, 2026', 'December 2026', '2026-12-04'],
    );
    assert.equal(dateText(day, 'da', null), '4. december 2026');
    // A month alone is named as a month, with its day as a date names it.
    assert.equal(dateText(day, 'cs', '{month} {year}'), 'prosinec 2026');
    assert.equal(dateText(day, 'cs', '{day}. {month}'), '4. prosince');
    assert.equal(dateText(day, 'en-us', '{{{day:nn}}}'), '{04}');
    // A language the browser holds no names for prints the engine's numeric date.
    assert.equal(dateText(day, 'qaa', null), '2026-12-04');
    assert.equal(dateText(day, 'qaa', '{month} {year}'), '12 2026');
});

test('a date is written as text, or as \\today when it updates', () => {
    const source = 'On  we met.';
    const plain = dateChanges(source, 3, 3, null, 'December 4, 2026', false);
    assert.equal(apply(source, plain), 'On December 4, 2026 we met.');
    assert.equal(plain.caret, 3 + 'December 4, 2026'.length);
    assert.equal(apply(source, dateChanges(source, 3, 3, null, '', true)), 'On \\today we met.');
    // Before a letter the atom's name is ended.
    assert.equal(apply('Onwe', dateChanges('Onwe', 2, 2, null, '', true)), 'On\\today()we');
    assert.equal(
        apply(source, dateChanges(source, 3, 3, '{month} {year}', '', true)),
        'On \\today(format: "{month} {year}") we met.',
    );
    assert.throws(() => dateChanges(source, 4, 3, null, '', false));
});
