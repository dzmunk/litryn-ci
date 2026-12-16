import assert from 'node:assert/strict';
import { test } from 'node:test';
import type { BoxValues } from '../protocol';
import { boxRefusal, boxValue, CLEAR, styledOptions, styledPart } from './box_parts';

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

test('Clear and an emptied width or corner send empty; a paint shown as written sends nothing', () => {
    assert.equal(boxValue(CLEAR, 'fill'), '');
    assert.equal(boxValue('', 'stroke-width'), '');
    assert.equal(boxValue('', 'corner'), '');
    assert.equal(boxValue('', 'edge-width'), '');
    assert.equal(boxValue('', 'fill'), null);
    assert.equal(boxValue('', 'edge-paint'), null);
    assert.equal(boxValue('none', 'fill'), 'none');
    assert.equal(boxValue('0', 'corner'), '0');
});

test('a refused box change names its field’s rule, and a refused clear says nothing is written', () => {
    assert.equal(boxRefusal('stroke-width', ''), 'publishing.clear-refused');
    assert.equal(boxRefusal('stroke-width', '2'), 'publishing.stroke-width-refused');
    assert.equal(boxRefusal('edge-width', '2'), 'publishing.edge-refused');
    assert.equal(boxRefusal('path-align', 'center'), 'publishing.path-option-refused');
    assert.equal(boxRefusal('column-rule', 'rust'), 'publishing.column-rule-refused');
    assert.equal(boxRefusal('corner', '4'), 'publishing.corner-refused');
});
