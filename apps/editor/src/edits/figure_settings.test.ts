import assert from 'node:assert/strict';
import { test } from 'node:test';
import { altText, figureChanges, figureShown } from './figure_settings';

test("a figure's settings show what stands without them and write only what changes", () => {
    const shown = figureShown({ width: '2in', alt: '"The \\"Wren\\""' });
    assert.deepEqual(shown, {
        width: '2in',
        height: '',
        alt: 'The "Wren"',
        anchor: 'above',
        align: 'center',
        span: '',
    });
    const written = { width: '2in', alt: '"The \\"Wren\\""' };
    assert.deepEqual(figureChanges(written, shown), []);
    assert.deepEqual(figureChanges(written, { ...shown, height: '1in', alt: 'A "tug"' }), [
        { field: 'height', value: '1in' },
        { field: 'alt', value: '"A \\"tug\\""' },
    ]);
    assert.deepEqual(figureChanges(written, { ...shown, width: '', alt: '' }), [
        { field: 'width', value: '' },
        { field: 'alt', value: '' },
    ]);
    // A value that is no string stands as written; a decorative picture's text is empty.
    assert.equal(altText('title'), 'title');
    assert.equal(altText('""'), '');
});
