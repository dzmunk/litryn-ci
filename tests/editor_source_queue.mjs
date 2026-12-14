import assert from 'node:assert/strict';
import { ChangeSet, Text } from '../apps/editor/node_modules/@codemirror/state/dist/index.js';
import { nativePatch, carrySourceTail } from '../apps/editor/src/core/source_queue.ts';
const base = 'Hello world.',
    after = 'XHello world.';
const patch = nativePatch(base, after, { from: 0, to: 0, inserted: 1, visits: 30 });
const a = ChangeSet.of({ from: 12, insert: '!' }, 12),
    b = ChangeSet.of({ from: 13, insert: '?' }, 13);
const carry = carrySourceTail(patch, [{ set: a }, { set: b }]);
let expected = Text.of([after]);
for (const { set } of carry.mapped) expected = set.apply(expected);
assert.equal(expected.toString(), 'XHello world.!?');
const local = b.apply(a.apply(Text.of([base])));
assert.equal(carry.visible.apply(local).toString(), expected.toString());
// A queued edit's places before and after it move with it.
const [placed] = carrySourceTail(patch, [
    { set: a, places: { before: { anchor: 2, head: 12 }, after: { anchor: 13, head: 13 } } },
]).mapped;
assert.deepEqual(placed.places, {
    before: { anchor: 3, head: 13 },
    after: { anchor: 14, head: 14 },
});
assert.throws(
    () => carrySourceTail(patch, [{ set: ChangeSet.of({ from: 0, insert: 'Q' }, 12) }]),
    /overlaps/,
);
assert.throws(
    () => nativePatch(base, after, { from: 1, to: 1, inserted: 1, visits: 0 }),
    /reproduce/,
);
assert.throws(
    () => nativePatch(base, after, { from: 20, to: 20, inserted: 1, visits: 0 }),
    /Invalid/,
);
assert.equal(
    nativePatch('A😀Z', 'A😁Z', { from: 1, to: 3, inserted: 2, visits: 10 })
        .apply(Text.of(['A😀Z']))
        .toString(),
    'A😁Z',
);
console.log(
    'PASS source presentation tail: native patch verification, ordered disjoint mapping, overlap refusal, Unicode',
);
