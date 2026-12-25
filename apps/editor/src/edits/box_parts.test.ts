import assert from 'node:assert/strict';
import { test } from 'node:test';
import type { BoxValues } from '../protocol';
import { boxRefusal, clearablePart, styledOptions, styledPart } from './box_parts';

const box = (fromStyle: Partial<BoxValues['fromStyle']>) =>
    ({
        fromStyle: {
            fill: false,
            paint: false,
            width: false,
            edgePaint: [false, false, false, false],
            edgeWidth: [false, false, false, false],
            corners: [false, false, false, false],
            ...fromStyle,
        },
    }) as BoxValues;

test('each box control reads whether its own part is the object style’s', () => {
    const merged = box({
        paint: true,
        edgeWidth: [false, false, true, false],
        corners: [false, true, true, true],
    });
    assert.equal(styledPart(merged, 'stroke'), true);
    assert.equal(styledPart(merged, 'stroke-width'), false);
    assert.equal(styledPart(merged, 'edge-width', 'bottom'), true);
    assert.equal(styledPart(merged, 'edge-width', 'top'), false);
    assert.equal(styledPart(merged, 'corner', undefined, 'top-right'), true);
    // All corners are the style's only when every one is.
    assert.equal(styledPart(merged, 'corner', undefined, 'all'), false);
    assert.equal(styledPart(box({ corners: [true, true, true, true] }), 'corner'), true);
    assert.equal(styledPart(undefined, 'fill'), false);
    assert.deepEqual(styledOptions(merged), ['stroke', 'corner']);
    assert.deepEqual(styledOptions(box({ fill: true })), ['fill']);
    assert.deepEqual(styledOptions(undefined), []);
});

test('only paint, width and corner parts take an empty value', () => {
    assert.equal(clearablePart('edge-width') && clearablePart('edge-paint'), true);
    assert.equal(clearablePart('stroke') && clearablePart('stroke-width'), true);
    assert.equal(clearablePart('corner') && clearablePart('fill'), true);
    assert.equal(!clearablePart('column-rule') && !clearablePart('shape'), true);
});

test('a refused box change names its field’s rule, and a refused clear says nothing is written', () => {
    assert.equal(boxRefusal('stroke-width', ''), 'publishing.clear-refused');
    assert.equal(boxRefusal('stroke-width', '2'), 'publishing.stroke-width-refused');
    assert.equal(boxRefusal('edge-width', '2'), 'publishing.edge-refused');
    assert.equal(boxRefusal('path-align', 'center'), 'publishing.path-option-refused');
    assert.equal(boxRefusal('column-rule', 'rust'), 'publishing.column-rule-refused');
    assert.equal(boxRefusal('corner', '4'), 'publishing.corner-refused');
});
