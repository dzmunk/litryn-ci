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
    const offered = queue.offer({ action: 1, text: '' })!;
    assert.equal(offered.following.count, 20);
    assert.throws(() => offered.accept(21));
    offered.accept(14);
    assert.equal(queue.offer({ action: 1, text: '' })!.following.count, 6);
    assert.equal(queue.pending, 9);
    queue.offer({ action: 1, text: '' })!.accept(6);
    assert.equal(queue.offer({ action: 2, text: '' })!.following.count, 1);
    assert.equal(queue.takeCommand()?.action, 2);
    assert.equal(queue.offer({ action: 2, text: '' }), null);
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
        const offered = queue.offer({ action: 2, text: '' })!;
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

test('a late receipt removes only committed text ahead of a held key', () => {
    const queue = new VisualContinuation();
    assert(queue.begin('document', '1'));
    assert(queue.appendPaste('💧', 'copy'));
    assert(queue.appendPaste('é', 'source'));
    assert(queue.appendAction(1));
    assert(queue.appendAction(1));
    assert(queue.append('later'));
    const offered = queue.offer({ action: 0, text: 'a', paste: true, source: 'a' })!;
    assert.equal(offered.following.count, 2);
    queue.interrupt('earlier');
    offered.accept(1);
    assert.throws(() => offered.accept(1));
    assert.equal(queue.recovery, 'earlierélater');
    assert.deepEqual(queue.recoveryActions, [
        { text: 'é', action: 0 },
        { text: '', action: 1, extra: 1 },
        { text: 'later', action: 0 },
    ]);
    assert.equal(queue.pending, 0);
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
            assert.equal(queue.offer({ action, text: '' })!.following.count, Math.min(left, 255));
            assert.deepEqual(queue.takeCommand(), { action, text: '' });
            left--;
            const receipt = queue.offer({ action: action, text: '' });
            if (receipt) {
                // A worker can take fewer repeats than it was offered.
                const taken = Math.min(9, receipt.following.count);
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
    const queue = new VisualContinuation(undefined, 8);
    assert(queue.begin('document', '1'));
    const presses = 100_000;
    for (let i = 0; i < presses; i++) assert(queue.appendAction(2));
    assert.equal(queue.takeCommand()?.action, 2);
    const receipt = queue.offer({ action: 2, text: '' })!;
    assert.equal(receipt.following.count, 255);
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
    const next = () => queue.offer({ action: 3, text: '' })!;
    assert.equal(next().following.count, 255);
    next().accept(255);
    assert.equal(next().following.count, 54);
    assert.throws(() => next().accept(55));
    next().accept(54);
    assert.equal(queue.takeCommand()?.word, true);
    assert.equal(next().following.count, 1);
    assert.equal(queue.takeCommand()?.action, 3);
    assert.equal(queue.takeCommand()?.move?.key, 'ArrowLeft');
    assert.equal(queue.takeCommand()?.action, 3);
    queue.finish();
});
