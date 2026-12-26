import { test } from 'node:test';
import assert from 'node:assert/strict';
import { evenGap, gapAt, gapEdges, readGap, typedGap } from './text_wrap';

test('a gap reads as one length, as its edges, or as the name it is written by', () => {
    assert.equal(readGap(''), '');
    assert.equal(readGap(' 3mm '), '3mm');
    assert.equal(readGap('space'), 'space');
    assert.deepEqual(readGap('(top: 3mm, outside: 1in)'), { top: '3mm', outside: '1in' });
    // An edge's own value may hold commas, and a comment is none of it.
    assert.deepEqual(readGap('(\n  top: max(2pt, 1mm), -- above\n  left: 4pt\n)'), {
        top: 'max(2pt, 1mm)',
        left: '4pt',
    });
    // A sum in parentheses is a length, not a record.
    assert.equal(readGap('(2pt + 1mm)'), '(2pt + 1mm)');
});

test('a gap is even where its four edges are one length, and an edge unnamed keeps none', () => {
    assert.equal(evenGap('3mm', false), '3mm');
    assert.equal(evenGap('', true), '');
    const sides = { top: '3mm', bottom: '3mm', left: '3mm', right: '3mm' };
    assert.equal(evenGap(sides, false), '3mm');
    assert.equal(evenGap({ ...sides, left: '4mm' }, false), null);
    assert.equal(evenGap({ top: '3mm' }, false), null);
    const spine = { top: '1pt', bottom: '1pt', inside: '1pt', outside: '1pt' };
    assert.equal(evenGap(spine, true), '1pt');
    assert.deepEqual(gapEdges(true), ['top', 'bottom', 'inside', 'outside']);
    assert.equal(gapAt('3mm', 'left'), '3mm');
    assert.equal(gapAt({ top: '3mm' }, 'left'), '');
});

test("a bare number typed is in the gap's own unit, or in points", () => {
    assert.equal(typedGap('12', ''), '12pt');
    assert.equal(typedGap(' 4.5 ', '3mm'), '4.5mm');
    assert.equal(typedGap('2', { left: '1in', top: '3mm' }), '2in');
    assert.equal(typedGap('0', '3mm'), '0mm');
    assert.equal(typedGap('2cm', '3mm'), '2cm');
    assert.equal(typedGap('space', '3mm'), 'space');
    assert.equal(typedGap('', '3mm'), '');
});
