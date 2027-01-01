// What is made of a part and held for later wishes (`heldPart`): one promise while it is made and
// once it is, let go when the part could not load, so that the next wish makes it again.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { heldPart } from './code_parts';

test('a part that could not load is made again at the next wish, and one made is held', async () => {
    let made = 0;
    const part = heldPart(async () => {
        if (++made === 1) throw Error('connection dropped');
        return { made };
    });
    const first = part();
    assert.equal(part(), first, 'one promise while it is made');
    await assert.rejects(first, /connection dropped/);
    const second = part();
    assert.notEqual(second, first, 'let go once it failed');
    assert.deepEqual(await second, { made: 2 });
    assert.equal(part(), second, 'held once made');
    assert.equal(made, 2);
});
