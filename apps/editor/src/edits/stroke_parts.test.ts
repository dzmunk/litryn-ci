import assert from 'node:assert/strict';
import { test } from 'node:test';
import { boxPart, insetSide, strokePart } from './stroke_parts';

test('a stroke part is read in its edge, and a stroke of one line is each edge’s line', () => {
    // An edge record: each edge's own line; an edge not written gives nothing.
    const edged = '(top: rust, bottom: (paint: black, width: 2pt))';
    assert.equal(strokePart(edged, 'rule-top'), 'rust');
    assert.equal(strokePart(edged, 'rule-top-width'), '');
    assert.equal(strokePart(edged, 'rule-bottom'), 'black');
    assert.equal(strokePart(edged, 'rule-bottom-width'), '2pt');
    assert.equal(strokePart('(left: rust)', 'rule-top'), '');
    // An edge record has no width of its own.
    assert.equal(strokePart(edged, 'stroke-width'), '');
    // One line: its parts are each edge's (LANGUAGE "Records and lines").
    const line = '(paint: rust, width: 3pt)';
    assert.equal(strokePart(line, 'stroke-width'), '3pt');
    assert.equal(strokePart(line, 'rule-top'), 'rust');
    assert.equal(strokePart(line, 'rule-bottom-width'), '3pt');
    assert.equal(strokePart('rust', 'rule-bottom'), 'rust');
    assert.equal(strokePart('rust', 'rule-bottom-width'), '');
    assert.equal(strokePart('(width: 2pt)', 'rule-top'), '');
    assert.equal(strokePart(undefined, 'rule-top'), '');
});

test('an inset side is read in its record, and one length is every side', () => {
    assert.equal(insetSide('(top: 2pt, left: 0pt)', 'inset-top'), '2pt');
    assert.equal(insetSide('(top: 2pt, left: 0pt)', 'inset-left'), '0pt');
    assert.equal(insetSide('(top: 2pt, left: 0pt)', 'inset-right'), '');
    assert.equal(insetSide(' 6pt', 'inset-bottom'), '6pt');
    assert.equal(insetSide(undefined, 'inset-top'), '');
    // A box part reads the option it belongs to.
    const options = { inset: '(right: 3pt)', stroke: '(paint: rust, width: 2pt)' };
    assert.equal(boxPart(options, 'inset-right'), '3pt');
    assert.equal(boxPart(options, 'stroke-width'), '2pt');
});
