import assert from 'node:assert/strict';
import { VisualContinuation } from '../apps/editor/src/core/visual_continuation.ts';
const q = new VisualContinuation();
assert.equal(q.append('x'), false);
assert(q.begin('1', '2'));
assert(!q.begin('1', '2'));
// nextAction names what dispatch takes next: a deletion waits for an unplaced page.
assert.equal(q.nextAction(), -1);
assert(q.appendAction(2));
assert.equal(q.nextAction(), 2);
assert.deepEqual(q.takeCommand(), { text: '', action: 2 });
assert(q.append('a'));
assert.equal(q.nextAction(), 0);
q.take();
assert(q.append('a'));
assert(q.append('日本'));
assert.equal(q.take(), 'a日本');
assert.equal(q.pendingBytes, 0);
assert(q.active);
q.finish();
assert(q.begin('1', '3'));
for (const bad of ['', '\n', '\r', '\0', '\ud800']) assert(!q.append(bad));
// No payload ceiling (DEVELOPMENT "No artificial limits"): a value past 64 KiB is one command of its own.
assert(q.append('a'.repeat(65537)));
assert(q.append('a'.repeat(65536)));
assert.equal(q.take().length, 65537);
assert.equal(q.take().length, 65536);
assert(q.append('a'.repeat(65536)));
assert(q.append('é'));
assert.equal(q.take().length, 65536);
q.interrupt('uncertain:');
assert.equal(q.recovery, 'uncertain:é');
assert(!q.active);
assert(!q.begin('2', '0'));
q.recovery = '';
assert(q.begin('2', '0'));
// A slow update can have many independent pastes behind it. The contents carry
// no promise about whether the next paste will be the same.
const clips = Array.from({ length: 432 }, (_, i) => ({
    text: 'Here ' + i + ' ' + '波'.repeat(i % 11),
    source: '\\block{Here ' + i + ' ' + '波'.repeat(i % 11) + '}',
}));
for (const { text, source } of clips) assert(q.appendPaste(text, source));
assert(q.appendMove({ key: 'End', unit: false, shift: false }));
assert(q.append('c'));
assert.equal(q.pending, clips.length + 2);
for (const clip of clips) assert.deepEqual(q.takeCommand(), { ...clip, action: 0, paste: true });
assert.equal(q.takeCommand().move.key, 'End');
assert.equal(q.take(), 'c');
assert.equal(q.pendingBytes, 0);
for (let i = 0; i < 512; i++) assert(q.append('b'));
assert.equal(q.take(), 'b'.repeat(512));
q.finish();
assert(q.begin('2', '1'));
for (let i = 0; i < 16; i++) assert(q.append('a'.repeat(65536)));
q.interrupt();
assert.equal(q.recovery.length, 1048576);
console.log(
    'PASS bounded visual intentions: coalescing, Unicode/payload bounds, interruption and recovery',
);

q.recovery = '';
assert(q.begin('3', '1'));
assert(q.append('ab'));
assert(q.appendAction(2));
assert(q.appendAction(1));
assert(q.append('c'));
assert.deepEqual(q.takeCommand(), { text: 'ab', action: 0 });
assert.equal(q.takeCommand().action, 2);
assert.equal(q.takeCommand().action, 1);
assert.deepEqual(q.takeCommand(), { text: 'c', action: 0 });
q.finish();
assert(q.begin('3', '2'));
assert(!q.appendAction(4));
assert(!q.appendAction(1, true), 'Enter is no deletion by word');
assert(q.appendAction(2));
assert(q.append('d'));
q.interrupt();
assert.deepEqual(q.recoveryActions, [
    { text: '', action: 2 },
    { text: 'd', action: 0 },
]);
assert(!q.begin('3', '3'));

q.recovery = '';
q.recoveryActions = [];
assert(q.begin('4', '1'));
assert(q.appendAction(2));
assert(q.appendAction(2));
assert(q.append('x'));
const deletion = () => q.offer({ action: 2, text: '' });
assert.equal(deletion().following.count, 2);
deletion().accept(1);
assert.equal(deletion().following.count, 1);
assert.throws(() => deletion().accept(2));
assert.equal(deletion().following.count, 1);

const paste = new VisualContinuation();
assert(paste.begin('1', '1'));
assert(paste.append('before'));
assert(paste.appendPaste('é\n\\strong{x}\n'));
assert(paste.append('after'));
assert(paste.appendAction(2));
assert.deepEqual(paste.takeCommand(), { text: 'before', action: 0 });
assert.deepEqual(paste.takeCommand(), { text: 'é\n\\strong{x}\n', action: 0, paste: true });
assert.deepEqual(paste.takeCommand(), { text: 'after', action: 0 });
assert.equal(paste.takeCommand().action, 2);
assert.equal(paste.pendingBytes, 0);
paste.finish();
assert(!paste.appendPaste('late'));

// Separate text events can be offered together. Their bytes and order are retained until
// the worker answers, even across a move into recovery. Only a receipt can retire them.
for (const state of ['active', 'kept', 'dismissed', 'alone']) {
    const queue = new VisualContinuation();
    assert(queue.begin('1', '1'));
    assert(queue.appendPaste('first'));
    assert(queue.appendPaste('é'));
    assert(queue.appendPaste('longer'));
    assert(queue.appendPaste('another'));
    if (state !== 'alone') assert(queue.appendAction(2));
    assert(queue.appendPaste('tail'));
    assert.equal(queue.take(), 'first');
    const before = queue.pendingBytes;
    const offer = queue.offer({ action: 0, text: 'first', paste: true });
    assert.deepEqual(
        offer.following.inputs.map((part) => part.text),
        state === 'alone' ? ['é', 'longer', 'another', 'tail'] : ['é', 'longer', 'another'],
    );
    assert.equal(queue.pendingBytes, before);
    assert.throws(() => offer.accept(5));
    if (state !== 'active') queue.interrupt('old');
    if (state === 'dismissed') {
        queue.forgetKept();
        assert(queue.begin('2', '1'));
        assert(queue.appendPaste('é'));
        assert(queue.appendPaste('longer'));
        queue.interrupt();
    }
    offer.accept(2);
    assert.throws(() => offer.accept(1));
    if (state === 'active') {
        assert.equal(queue.pendingBytes, before - 8);
        assert.equal(queue.take(), 'another');
        assert.equal(queue.takeCommand().action, 2);
        assert.equal(queue.take(), 'tail');
        queue.finish();
    } else if (state === 'dismissed') {
        assert.equal(queue.recovery, 'élonger');
    } else {
        assert.equal(queue.recovery, 'oldanothertail');
        assert.deepEqual(
            queue.recoveryActions,
            state === 'alone'
                ? []
                : [
                      { text: 'another', action: 0 },
                      { text: '', action: 2 },
                      { text: 'tail', action: 0 },
                  ],
        );
    }
}
for (const stop of [
    (q) => q.appendPaste('copy', '\\strong{copy}'),
    (q) => q.append('type'),
    (q) => q.appendAction(1),
    (q) => q.appendMove({ key: 'Home', shift: false, unit: false }),
    (q) => q.appendTurn({ run() {}, dropped() {} }),
    (q) => q.appendPaste('é'.repeat(65537)),
]) {
    const queue = new VisualContinuation();
    assert(queue.begin('1', '1') && stop(queue));
    assert(queue.appendPaste('tail'));
    assert.equal(queue.offer({ action: 0, text: 'word', paste: true }), null);
    assert.equal(queue.pending, 2);
}
console.log('PASS ordered text offers, byte counts and receipt ownership through interruption');

{
    const queue = new VisualContinuation();
    assert(queue.begin('1', '1'));
    const next = { text: 'One\u2029Two', source: '\\strong{One}\n\nTwo' };
    assert(queue.appendPaste(next.text, next.source));
    assert(queue.appendPaste('three'));
    assert(queue.appendPaste('four', '\\emph{four}'));
    const offer = queue.offer({ action: 0, text: 'zero', source: '\\strike{zero}', paste: true });
    assert.deepEqual(offer.following, { count: 1, inputs: [next] });
    offer.accept(1);
    assert.equal(queue.take(), 'three');
    assert.equal(queue.takeCommand().source, '\\emph{four}');
    assert.equal(queue.pendingBytes, 0);
    queue.finish();
}

// Shift+Enter while an edit lands: a line break, a command of its own between the typing.
const broken = new VisualContinuation();
assert(broken.begin('1', '1'));
assert(broken.append('ab'));
assert(broken.appendBreak());
assert(broken.append('cd'));
assert(!broken.append('\n'), 'a typed newline is no line break');
assert.deepEqual(broken.takeCommand(), { text: 'ab', action: 0 });
assert.deepEqual(broken.takeCommand(), { text: '\n', action: 0, paste: true });
assert.deepEqual(broken.takeCommand(), { text: 'cd', action: 0 });
broken.finish();
assert(!broken.appendBreak());
assert(paste.begin('1', '2'));
for (const invalid of ['', '\r', '\0', '\x01', '\x0b', '\x7f', '\ud800'])
    assert(!paste.appendPaste(invalid));
// A paste past the former 64 KiB is admitted whole.
assert(paste.appendPaste('é'.repeat(65536)));
assert(paste.appendAction(2));
paste.interrupt();
assert.equal(paste.recovery, 'é'.repeat(65536));
assert.deepEqual(paste.recoveryActions, [
    { text: 'é'.repeat(65536), action: 0 },
    { text: '', action: 2 },
]);
assert(!paste.begin('2', '1'));
console.log(
    'PASS pending literal paste: independent command boundary, normalized multiline admission, exact limits and interrupted recovery',
);

// A caret key pressed while an edit lands is carried in order, between the text around it: it
// joins no typing, deletes nothing counted with Backspace, and moves nothing in recovered text.
const moves = new VisualContinuation();
assert(!moves.appendMove({ key: 'ArrowLeft', shift: false, unit: false }));
assert(moves.begin('4', '1'));
assert(moves.append('ab'));
assert(moves.appendMove({ key: 'ArrowLeft', shift: true, unit: true }));
assert(moves.append('c'));
assert(moves.appendAction(2));
assert(moves.appendMove({ key: 'End', shift: false, unit: false }));
assert(moves.appendAction(2));
for (const invalid of [
    { key: 'PageUp', shift: false, unit: true },
    { key: 'a', shift: false, unit: false },
    null,
])
    assert(!moves.appendMove(invalid));
// PageDown and PageUp, and Ctrl+Home and Ctrl+End to the story's edges, are carried too.
{
    const pages = new VisualContinuation();
    assert(pages.begin('4', '1'));
    for (const move of [
        { key: 'PageDown', shift: true, unit: false },
        { key: 'End', shift: false, unit: true },
    ]) {
        assert(pages.appendMove(move));
        assert.deepEqual(pages.takeCommand().move, move);
    }
}
assert.deepEqual(moves.takeCommand(), { text: 'ab', action: 0 });
assert.deepEqual(moves.takeCommand().move, { key: 'ArrowLeft', shift: true, unit: true });
assert.deepEqual(moves.takeCommand(), { text: 'c', action: 0 });
assert.equal(moves.offer({ action: 2, text: '' }).following.count, 1);
assert.equal(moves.takeCommand().action, 2);
assert.equal(moves.nextAction(), 0);
assert.equal(moves.takeCommand().move.key, 'End');
assert(moves.appendMove({ key: 'ArrowDown', shift: false, unit: false }));
assert(moves.append('d'));
moves.moved = true;
// What waits is told before it is interrupted and after, for a Save without the session.
const unsent = { text: 'd', keys: true };
assert.deepEqual(moves.unsent, unsent);
assert.equal(moves.kept, null);
moves.interrupt();
assert.deepEqual(moves.unsent, unsent);
// Kept until it is dismissed, which lets typing be carried again.
assert.deepEqual(moves.kept, unsent);
assert(!moves.begin('1', '2'));
assert.equal(moves.recovery, 'd');
assert.deepEqual(moves.recoveryActions, [
    { text: '', action: 2 },
    { text: 'd', action: 0 },
]);
assert(!moves.moved);
moves.forgetKept();
assert.equal(moves.kept, null);
assert.deepEqual(moves.unsent, { text: '', keys: false });
assert(moves.begin('1', '2'));
console.log(
    'PASS caret keys and line breaks carried in order between typing and deletions, never recovered as text',
);

// What a Save left out while the engine might still answer: shown, not yet in the document, until
// it lands; replaced by the text kept once the session is lost; gone in another document.
{
    const save = new VisualContinuation();
    const sent = { unanswered: { text: 'Q' }, document: '1' };
    assert.equal(save.shown(sent), null);
    save.leftOut({ text: 'Q', keys: false }, '1');
    assert.deepEqual(save.shown(sent), { text: 'Q', keys: false, notYet: true });
    assert.deepEqual(save.shown(sent), { text: 'Q', keys: false, notYet: true });
    assert.equal(save.shown({ unanswered: null, document: '1' }), null, 'it landed');
    assert.equal(save.shown(sent), null, 'and stays gone');

    save.leftOut({ text: 'Q', keys: false }, '1');
    save.recovery = 'Q';
    assert.deepEqual(save.shown({ unanswered: null, document: '1' }), {
        text: 'Q',
        keys: false,
        notYet: false,
    });
    save.forgetKept();
    assert.equal(save.shown(sent), null, 'the session was lost: the text kept took its place');

    save.leftOut({ text: 'Q', keys: false }, '1');
    assert.equal(save.shown({ ...sent, document: '2' }), null, 'another document');
    save.leftOut({ text: 'Q', keys: false }, '1');
    save.forgetKept();
    assert.equal(save.shown(sent), null, 'dismissed');
    save.leftOut({ text: '', keys: false }, '1');
    assert.equal(save.shown(sent), null, 'nothing left out');
    console.log(
        'PASS what a Save left out while the engine may answer is shown until it lands, the session is lost, it is dismissed or another document opens',
    );
}
