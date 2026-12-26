import { test } from 'node:test';
import assert from 'node:assert/strict';
import { differences } from './differences';

const applied = (text: string, changes: readonly { from: number; to: number; insert: string }[]) =>
    changes.reduceRight((s, c) => s.slice(0, c.from) + c.insert + s.slice(c.to), text);
/** The changes as [text taken, text put in]. */
const changed = (before: string, after: string) => {
    const found = differences(before, after);
    assert.equal(applied(before, found), after);
    return found.map((c) => [before.slice(c.from, c.to), c.insert]);
};

test('separate changes stay separate, each as short as its characters allow', () => {
    assert.deepEqual(changed('one two', 'one two'), []);
    assert.deepEqual(changed('', 'one\ntwo'), [['', 'one\ntwo']]);
    assert.deepEqual(changed('one\ntwo', ''), [['one\ntwo', '']]);
    assert.deepEqual(changed('A\ufffdB', 'a\ufffdb'), [
        ['A', 'a'],
        ['B', 'b'],
    ]);
    assert.deepEqual(
        changed('One line.\nTwo\nA third one.\n', 'One line\nTwo\nNew.\n\nA third ones.\n'),
        [
            ['.', ''],
            ['', 'New.\n\n'],
            ['', 's'],
        ],
    );
});

test('no character is cut in two', () => {
    // The two share their first half, and the next two their second.
    assert.deepEqual(changed('a\u{1F600}b', 'a\u{1F601}b'), [['\u{1F600}', '\u{1F601}']]);
    assert.deepEqual(changed('a\u{1F600}b', 'a\u{1FA00}b'), [['\u{1F600}', '\u{1FA00}']]);
    assert.deepEqual(changed('\u{1D49C}\u{1D49E}', '\u{1D49C}\u{1D49F}'), [
        ['\u{1D49E}', '\u{1D49F}'],
    ]);
    assert.deepEqual(changed('\u{1F600}\u{1F600}', '\u{1F600}'), [['\u{1F600}', '']]);
});

test('two long texts with nothing in common between their ends are one change', () => {
    const words = (word: string) => Array.from({ length: 3000 }, (_, k) => word + k).join(' ');
    const [first, ...more] = differences(
        `Same ${words('a')} end`,
        `Same ${words('b').replaceAll(' ', '_')} end`,
    );
    assert.deepEqual(more, []);
    assert.equal(first?.from, 5);
});

test('texts made from one another at random', () => {
    let seed = 7;
    const random = (n: number) => ((seed = (seed * 1103515245 + 12345) & 0x7fffffff) % 65536) % n;
    const bits = ['a', 'b', 'word', ' ', '\n', '\n\n', '\ufffd', '\u{1F600}', '\u{1F601}', '.'];
    const some = (n: number) => Array.from({ length: n }, () => bits[random(bits.length)]!);
    for (let run = 0; run < 400; run++) {
        const before = some(random(60));
        const after = before.flatMap((b) => (random(6) ? [b] : some(random(3))));
        const found = differences(before.join(''), after.join(''));
        assert.equal(applied(before.join(''), found), after.join(''));
        found.forEach((c, k) => {
            const past = found[k - 1];
            // Something the same stands between two changes, and none is empty.
            assert.equal(!past || past.to < c.from, true);
            assert.equal(c.to > c.from || c.insert !== '', true);
        });
    }
});
