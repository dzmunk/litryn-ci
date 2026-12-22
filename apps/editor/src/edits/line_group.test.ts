import { test } from 'node:test';
import assert from 'node:assert/strict';
import { lineInGroup, lineOptions } from './line_group';

const free = (to: string, more = '') => `\\line(anchor: free, x: 10mm, y: 2mm, to: ${to}${more})`;

test('a line dragged straight across is held in a group as wide as it and its stroke high', () => {
    // Its end moved 1 inch up from 1in x 1in: it runs straight across.
    assert.equal(
        lineInGroup(free('(x: 1in, y: 1in)', ', stroke: (width: 2pt)'), {
            sx: 0,
            sy: 0,
            ex: 0,
            ey: -1,
        }),
        '\\group(anchor: free, x: 10mm, y: 1.647mm, width: 1in, height: 0.028in){\\line(stroke: (width: 2pt), x: 0in, y: 0.014in, to: (x: 1in, y: 0in))}',
    );
});

test('a line turned up and right starts at the group’s foot, its look and wrap kept', () => {
    assert.equal(
        lineInGroup(free('(x: 72pt, y: 36pt)', ', wrap: around, id: rule'), {
            sx: 0,
            sy: 0,
            ex: 0,
            ey: -1,
        }),
        '\\group(anchor: free, x: 10mm, y: -10.7mm, wrap: around, width: 72pt, height: 36pt){\\line(id: rule, x: 0pt, y: 36pt, to: (x: 72pt, y: -36pt))}',
    );
});

test('a length the editor cannot read, or a line not standing free, is refused', () => {
    assert.throws(
        () => lineInGroup(free('(x: 2em, y: 1in)'), { sx: 0, sy: 0, ex: 0, ey: -1 }),
        /line/,
    );
    assert.throws(
        () => lineInGroup('\\line(to: (x: 1in, y: 0in))', { sx: 0, sy: 0, ex: 0, ey: 0 }),
        /line/,
    );
});

test('a line’s options are read as written, nested values and quoted text whole', () => {
    assert.deepEqual(
        lineOptions(
            '\\line(anchor: free, to: (x: 1in, y: 0in), alt: "a, (b)", stroke: (paint: (r: 1, g: 2, b: 3)))',
        ),
        [
            ['anchor', 'free'],
            ['to', '(x: 1in, y: 0in)'],
            ['alt', '"a, (b)"'],
            ['stroke', '(paint: (r: 1, g: 2, b: 3))'],
        ],
    );
    assert.equal(lineOptions('\\line(to: (x: 1in, y: 0in)) more'), null);
});
