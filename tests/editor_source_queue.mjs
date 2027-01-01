import assert from 'node:assert/strict';
import { Text } from '../apps/editor/node_modules/@codemirror/state/dist/index.js';
import { nativePatch } from '../apps/editor/src/core/source_queue.ts';
const base = 'Hello world.',
    after = 'XHello world.';
const text = (t) => Text.of(t.split('\n'));
const patch = nativePatch(text(base), text(after), { from: 0, to: 0, inserted: 1, visits: 30 });
assert.equal(patch.apply(Text.of([base])).toString(), after);
assert.throws(
    () => nativePatch(text(base), text(after), { from: 1, to: 1, inserted: 1, visits: 0 }),
    /reproduce/,
);
assert.throws(
    () => nativePatch(text(base), text(after), { from: 20, to: 20, inserted: 1, visits: 0 }),
    /Invalid/,
);
assert.equal(
    nativePatch(text('A😀Z'), text('A😁Z'), { from: 1, to: 3, inserted: 2, visits: 10 })
        .apply(Text.of(['A😀Z']))
        .toString(),
    'A😁Z',
);
// A name written at several places of one change: what stands between them keeps its place.
{
    const was = '\\ref(at) one\n\\heading(at){Two}\n\\ref(at)\n',
        now = was.replaceAll('(at)', '(place)');
    const from = was.indexOf('at'),
        to = was.lastIndexOf('at') + 2;
    const inserted = to - from + 3 * 'place'.length - 3 * 'at'.length;
    const set = nativePatch(text(was), text(now), { from, to, inserted, visits: 0 });
    assert.equal(set.apply(Text.of(was.split('\n'))).toString(), now);
    for (const stays of ['one', 'Two'])
        for (const end of [0, stays.length])
            assert.equal(
                set.mapPos(was.indexOf(stays) + end, end ? -1 : 1),
                now.indexOf(stays) + end,
                `${stays} stays where it is written`,
            );
}
console.log('PASS source projection: native patch verification, bounds, Unicode, places kept');
