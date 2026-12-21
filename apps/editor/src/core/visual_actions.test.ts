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
    assert.equal(offered.count, 15);
    assert.throws(() => offered.accept(16));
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
