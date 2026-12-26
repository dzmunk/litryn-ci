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
const applied = (set: ChangeSet, text: string) => set.apply(Text.of(text.split('\n'))).toString();

// A CRLF line ending and a byte that is no UTF-8 (shown as one replacement character) the edits
// leave as they are.
const before = held('one\r\ntwo \xff three\n', 'one\ntwo � three\n', [8, 9, 1]);

test('edits made one after another are written as their one change', () => {
    const first = ChangeSet.of({ from: 0, insert: 'A ' }, before.projection.length),
        second = ChangeSet.of({ from: 12, to: 17, insert: 'end' }, first.newLength);
    const text = applied(second, applied(first, before.projection));
    const whole = keptSource({ current: before, edits: [first, second], text });
    assert.equal(latin1(whole), 'A one\r\ntwo \xff end\n');
    const joined = first.compose(second);
    assert.equal(latin1(keptSource({ current: before, edits: [joined], text })), latin1(whole));
});

test('a letter typed that the page did not list is in the bytes too', () => {
    const typed = ChangeSet.of({ from: 6, insert: 'x' }, before.projection.length);
    const text = applied(typed, before.projection);
    assert.equal(
        latin1(keptSource({ current: before, edits: [], text })),
        latin1(keptSource({ current: before, edits: [typed], text })),
    );
    assert.equal(
        latin1(keptSource({ current: before, edits: [], text })),
        'one\r\ntwxo \xff three\n',
    );
});

test('a command’s change and the person’s, met where neither joins the other, are both written', () => {
    // The session took "twenty" for "two" (units 5 to 7); the page, still showing "two", typed
    // "TWO" over units 4 to 7.
    const current = held('one\r\ntwenty \xff three\n', 'one\ntwenty � three\n', [11, 12, 1]);
    const typed = ChangeSet.of({ from: 4, to: 7, insert: 'TWO' }, before.projection.length);
    const text = applied(typed, before.projection);
    const both = keptSource({ current, shown: before, edits: [typed], text });
    assert.equal(latin1(both), 'one\r\nTWOenty \xff three\n');
});

test('what no edit lists leaves the bytes between its changes as they are', () => {
    const unlisted = (source: string, projection: string, atoms: number[], text: string) =>
        latin1(keptSource({ current: held(source, projection, atoms), edits: [], text }));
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
});

test('a letter typed between two changes of the session is written between them', () => {
    const current = held('ONE\r\ntwo \xff THREE\n', 'ONE\ntwo \ufffd THREE\n', [8, 9, 1]);
    const typed = ChangeSet.of({ from: 6, insert: 'x' }, before.projection.length);
    const text = applied(typed, before.projection);
    assert.equal(
        latin1(keptSource({ current, shown: before, edits: [typed], text })),
        'ONE\r\ntwxo \xff THREE\n',
    );
});
