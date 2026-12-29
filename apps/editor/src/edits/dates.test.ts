import { test } from 'node:test';
import assert from 'node:assert/strict';
import { DATE_FORMATS, dateSource, dateText } from './dates';

const day = { year: 2026, month: 12, day: 4 };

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
    for (const [format, update, written] of [
        [null, false, 'December 4, 2026'],
        [null, true, '\\today'],
        ['{month} {year}', true, '\\today(format: "{month} {year}")'],
    ] as const)
        assert.equal(dateSource(format, 'December 4, 2026', update), written);
    assert.equal(dateSource(null, '{4} \\ Dec', false), '\\{4\\} \\\\ Dec');
});
