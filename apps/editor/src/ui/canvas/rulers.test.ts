import { test } from 'node:test';
import assert from 'node:assert/strict';
import { cutLabels } from './rulers';

test("a label a ruler's end cuts is covered there, and no whole one", () => {
    // Labels 50 pixels apart, 16 long, on a ruler that shows 90 of them.
    const labels = [0, 50, 100, 150, 200, 250].map((at) => ({ from: at + 2, to: at + 18 }));
    const cut = (by: number) => Object.values(cutLabels(labels, by, 90));
    assert.deepEqual(cut(-90), [0, 0], 'the labels at 12 and 62 stand whole');
    assert.deepEqual(cut(-110), [8, 0], 'the first cut at the start, 8 of it left');
    assert.deepEqual(cut(-118), [0, 6], 'the first gone, the third cut at the end, 6 of it shown');
});
