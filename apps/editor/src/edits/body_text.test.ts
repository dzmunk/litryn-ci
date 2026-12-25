import { test } from 'node:test';
import assert from 'node:assert/strict';
import { bodyTextChanges } from './body_text.ts';

const apply = (source: string, c: { from: number; to: number; insert: string }[]) =>
    source.slice(0, c[0]!.from) + c[0]!.insert + source.slice(c[0]!.to);

test('a heading made body text keeps its text and the caret among the same words', () => {
    const s = 'A.\n\n\\heading(level: 2){Works \\strong{done}}\n\nB.';
    const at = s.indexOf('done');
    const made = bodyTextChanges(s, at, at);
    const out = apply(s, made.changes);
    assert.equal(out, 'A.\n\nWorks \\strong{done}\n\nB.');
    assert.equal(out.slice(made.caret, made.caret + 4), 'done');
});

test('a quote of two paragraphs becomes the two paragraphs', () => {
    const s = '\\quote{One.\n\nTwo.}';
    const made = bodyTextChanges(s, s.indexOf('Two'), s.indexOf('Two'));
    assert.equal(apply(s, made.changes), 'One.\n\nTwo.');
});

test('body text already, or a named heading, is refused with the reason', () => {
    assert.throws(() => bodyTextChanges('Plain words.', 3, 3), /body text already/);
    const named = '\\heading(intro, level: 2){Intro}';
    assert.throws(
        () => bodyTextChanges(named, named.indexOf('Intro}'), named.indexOf('Intro}')),
        /named intro/,
    );
});
