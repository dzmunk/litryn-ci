import assert from 'node:assert/strict';
import { test } from 'node:test';
import { onceATask } from './once_a_task';

test('what several ask for in one task runs once, after all of it', async () => {
    let state = 0;
    const seen: number[] = [];
    const show = onceATask(() => void seen.push(state));
    for (state = 1; state < 4; ++state) show();
    assert.deepEqual(seen, [], 'not before the task is over');
    await Promise.resolve();
    assert.deepEqual(seen, [4], 'once, with what the task left');
    show();
    await Promise.resolve();
    assert.deepEqual(seen, [4, 4], 'asked again later, again');
});

test('one that asks for itself runs again', async () => {
    let runs = 0;
    const show = onceATask(() => void (++runs < 3 && show()));
    show();
    await new Promise((done) => setTimeout(done));
    assert.equal(runs, 3);
});
