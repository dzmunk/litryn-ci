import { test } from 'node:test';
import assert from 'node:assert/strict';
import { VisualContinuation } from './visual_continuation';

test('a visual receipt takes the acknowledged keys and leaves the next intention alone', () => {
    const queue = new VisualContinuation();
    assert(queue.begin('document', '1'));
    for (let i = 0; i < 20; ++i) assert(queue.appendAction(1));
    assert(queue.appendAction(2));
    assert(queue.appendAction(2, true));
    assert(queue.append('a'));
    const offered = queue.offerActions(1)!;
    assert.equal(offered.count, 20);
    assert.throws(() => offered.accept(21));
    offered.accept(14);
    assert.equal(queue.offerActions(1)!.count, 6);
    assert.equal(queue.pending, 9);
    queue.consumeActions(1, 6);
    assert.equal(queue.offerActions(2)!.count, 1);
    assert.equal(queue.takeCommand()?.action, 2);
    assert.equal(queue.offerActions(2), null);
    assert(queue.takeCommand()?.word);
    assert.equal(queue.take(), 'a');
    queue.finish();
});

test('a late receipt follows interrupted actions to recovery but never into a new chain', () => {
    const queue = new VisualContinuation();
    for (const dismiss of [false, true]) {
        assert(queue.begin('document', '1'));
        assert(queue.appendAction(2));
        assert(queue.appendAction(2));
        assert(queue.append('b'));
        const offered = queue.offerActions(2)!;
        queue.interrupt();
        if (dismiss) {
            queue.forgetKept();
            assert(queue.begin('document', '2'));
            assert(queue.appendAction(2));
        }
        offered.accept(1);
        if (dismiss) {
            assert.equal(queue.pending, 1);
            assert.equal(queue.takeCommand()?.action, 2);
            queue.finish();
        } else {
            assert.deepEqual(queue.recoveryActions, [
                { text: '', action: 2 },
                { text: 'b', action: 0 },
            ]);
            queue.forgetKept();
        }
    }
});

test('repeated keys share bounded entries without losing the order at a reversal', () => {
    const queue = new VisualContinuation();
    assert(queue.begin('document', '1'));
    const presses = 1050;
    for (let i = 0; i < presses; i++) assert(queue.appendAction(1));
    for (let i = 0; i < presses + 96; i++) assert(queue.appendAction(2));
    assert(queue.appendAction(1));
    assert(queue.append('Z'));
    assert.equal(queue.pending, 2 * presses + 98);
    for (const [action, length] of [
        [1, presses],
        [2, presses + 96],
        [1, 1],
    ]) {
        let left = length;
        while (left) {
            assert.equal(queue.countAction(action), left);
            assert.deepEqual(queue.takeCommand(), { action, text: '' });
            left--;
            const receipt = queue.offerActions(action);
            if (receipt) {
                // A worker can take fewer repeats than it was offered.
                const taken = Math.min(9, receipt.count);
                receipt.accept(taken);
                assert.throws(() => receipt.accept(taken));
                left -= taken;
            }
        }
    }
    assert.equal(queue.pending, 1);
    assert.equal(queue.take(), 'Z');
    queue.finish();
});

test('a long hold keeps one entry through interruption and a late partial receipt', () => {
    const queue = new VisualContinuation();
    assert(queue.begin('document', '1'));
    const presses = 100_000;
    for (let i = 0; i < presses; i++) assert(queue.appendAction(2));
    assert.equal(queue.takeCommand()?.action, 2);
    const receipt = queue.offerActions(2)!;
    assert.equal(receipt.count, 255);
    assert(queue.appendAction(2));
    assert(queue.appendAction(1));
    assert.equal(queue.pending, presses + 1);
    queue.interrupt();
    receipt.accept(12);
    assert.deepEqual(queue.recoveryActions, [
        { text: '', action: 2, extra: presses - 13 },
        { text: '', action: 1 },
    ]);
    assert.equal(queue.pending, 0);
    queue.forgetKept();
    assert(queue.begin('document', '2'));
    for (let i = 0; i < queue.maxEntries; i++) assert(queue.appendAction((i % 2) + 1));
    assert(queue.appendAction(2));
    assert(!queue.appendAction(1));
});

test('a range deletion ends inside a run and leaves later keys and turns intact', () => {
    const queue = new VisualContinuation();
    assert(queue.begin('document', '1'));
    for (let i = 0; i < 309; i++) assert(queue.appendAction(3));
    assert(queue.appendAction(3, true));
    assert(queue.appendAction(3));
    assert(queue.appendMove({ key: 'ArrowLeft', unit: false, shift: false }));
    assert(queue.appendAction(3));
    assert.equal(queue.countAction(3), 309);
    queue.consumeActions(3, 256);
    assert.equal(queue.countAction(3), 53);
    assert.throws(() => queue.consumeActions(3, 54));
    queue.consumeActions(3, 53);
    assert.equal(queue.takeCommand()?.word, true);
    assert.equal(queue.countAction(3), 1);
    assert.equal(queue.takeCommand()?.action, 3);
    assert.equal(queue.takeCommand()?.move?.key, 'ArrowLeft');
    assert.equal(queue.takeCommand()?.action, 3);
    queue.finish();
});
