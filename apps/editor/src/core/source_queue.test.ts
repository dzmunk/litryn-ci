// A change the worker made moves the edits still queued after it, and the carets they return to.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { ChangeSet, Text } from '@codemirror/state';
import { carrySourceTail } from './source_queue';

test('queued edits keep their carets beside their own text under a change before them', () => {
    const text = 'one two three',
        at = (anchor: number, head = anchor) => ({ anchor, head });
    // "two" selected backward, "x" typed over it, then "y"; meanwhile "zero " came in front.
    const typed = ChangeSet.of({ from: 4, to: 7, insert: 'x' }, text.length);
    const more = ChangeSet.of({ from: 5, insert: 'y' }, text.length - 2);
    const { visible, mapped } = carrySourceTail(
        ChangeSet.of({ from: 0, insert: 'zero ' }, text.length),
        [
            { set: typed, places: { before: at(7, 4), after: at(5) } },
            { set: more, places: { before: at(5), after: at(6) } },
            { set: ChangeSet.empty(text.length - 1) },
        ],
    );
    assert.deepEqual(
        mapped.map((item) => item.places),
        [{ before: at(12, 9), after: at(10) }, { before: at(10), after: at(11) }, undefined],
    );
    let shown = Text.of(['zero ' + text]);
    for (const { set } of mapped) shown = set.apply(shown);
    assert.equal(shown.toString(), 'zero one xy three');
    assert.equal(visible.apply(Text.of(['one xy three'])).toString(), shown.toString());
});
