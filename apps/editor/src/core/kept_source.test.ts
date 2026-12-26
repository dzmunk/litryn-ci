// The edits as Source makes them, joined into the changes whose bytes Save writes when the session
// cannot answer (core/kept_source.ts). The bytes themselves are held to the real host's in
// tests/editor_kept_source_host.mjs.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { ChangeSet, Text } from '@codemirror/state';
import { keptSource } from './kept_source';

/** The session's snapshot of `source`, a Latin-1 string of its bytes, shown as `projection`. */
const held = (source: string, projection: string, atoms: number[]) => ({
    source: btoa(source),
    projection,
    atoms,
    eol: 'LF',
    bom: false,
});
const latin1 = (bytes: Uint8Array) => String.fromCharCode(...bytes);
/** The bytes written of `text`, which `edits` made of what `current` holds. */
function written(
    current: ReturnType<typeof held>,
    edits: readonly ChangeSet[],
    text: string,
    all = true,
) {
    const { data, exact } = keptSource({ current, edits, text });
    assert.equal(exact, all);
    return latin1(data);
}
const applied = (set: ChangeSet, text: string) => set.apply(Text.of(text.split('\n'))).toString();

// A CRLF line ending and a byte that is no UTF-8 (shown as one replacement character) the edits
// leave as they are.
const before = held('one\r\ntwo \xff three\n', 'one\ntwo � three\n', [8, 9, 1]);

test('edits made one after another are written as their one change', () => {
    const first = ChangeSet.of({ from: 0, insert: 'A ' }, before.projection.length),
        second = ChangeSet.of({ from: 12, to: 17, insert: 'end' }, first.newLength);
    const text = applied(second, applied(first, before.projection));
    const whole = 'A one\r\ntwo \xff end\n';
    assert.equal(written(before, [first, second], text), whole);
    assert.equal(written(before, [first.compose(second)], text), whole);
});

test('a letter typed that the page did not list is in the bytes too', () => {
    const typed = ChangeSet.of({ from: 6, insert: 'x' }, before.projection.length);
    const text = applied(typed, before.projection);
    assert.equal(written(before, [], text), written(before, [typed], text));
    assert.equal(written(before, [], text), 'one\r\ntwxo \xff three\n');
});

test('what no edit lists leaves the bytes between its changes as they are', () => {
    const unlisted = (
        source: string,
        projection: string,
        atoms: number[],
        text: string,
        all = true,
    ) => written(held(source, projection, atoms), [], text, all);
    const utf8 = (text: string) => latin1(new TextEncoder().encode(text));
    // Two characters that share the first half of their UTF-16.
    assert.equal(
        unlisted(utf8('a\u{1F600}b'), 'a\u{1F600}b', [], 'a\u{1F601}b'),
        utf8('a\u{1F601}b'),
    );
    // A byte that is no text, one of three in a row, and a CRLF among line feeds.
    assert.equal(unlisted('a\xffb', 'a\ufffdb', [1, 1, 1], 'A\ufffdB'), 'A\xffB');
    assert.equal(
        unlisted(
            'a\xff\xfe\xfdb',
            'a\ufffd\ufffd\ufffdb',
            [1, 1, 1, 2, 2, 1, 3, 3, 1],
            'A\ufffd\ufffd\ufffd',
        ),
        'A\xff\xfe\xfd',
    );
    assert.equal(unlisted('q\nA\r\nB\nC', 'q\nA\nB\nC', [], 'q\na\nb\nC'), 'q\na\r\nb\nC');
    // However long what changed on either side is.
    const [dots, marks] = ['.'.repeat(5000), '!'.repeat(5000)];
    assert.equal(
        unlisted(
            `${dots}\xff${dots}`,
            `${dots}\ufffd${dots}`,
            [5000, 5000, 1],
            `${marks}\ufffd${marks}`,
        ),
        `${marks}\xff${marks}`,
    );
    // A line more among them: the text is the one shown, its lines before and behind as they were,
    // and what may differ between them is said.
    assert.equal(
        unlisted('q\r\nA\r\nB\nC\r\n', 'q\nA\nB\nC\n', [], 'q\na\n\nb\nC\n', false),
        'q\r\na\n\nb\nC\r\n',
    );
});
