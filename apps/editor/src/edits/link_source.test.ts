import { test } from 'node:test';
import assert from 'node:assert/strict';
import { linkAt, relinkChanges, unlinkChanges } from './link_source';

const apply = (source: string, c: { from: number; to: number; insert: string }[]) =>
    source.slice(0, c[0]!.from) + c[0]!.insert + source.slice(c[0]!.to);

test('the link a caret stands in is found, nested ones innermost', () => {
    const s = 'See \\link("https://a.example/\\"q"){the {big} site} now.';
    const at = s.indexOf('big');
    assert.equal(linkAt(s, at, at)?.target, 'https://a.example/"q');
    assert.equal(linkAt(s, 0, 0), null);
    assert.equal(linkAt(s, s.indexOf('now'), s.indexOf('now')), null);
    const n = 'x \\link(intro){a \\link(b){c} d}';
    assert.equal(linkAt(n, n.indexOf('c}'), n.indexOf('c}'))?.target, 'b');
    assert.equal(linkAt(n, n.indexOf('a '), n.indexOf('a '))?.target, 'intro');
});

test('Remove Link keeps the text as written; Edit Link changes only the target', () => {
    const s = 'See \\link("https://a.example"){the \\strong{site}} now.';
    const at = s.indexOf('site');
    assert.equal(apply(s, unlinkChanges(s, at, at)), 'See the \\strong{site} now.');
    assert.equal(
        apply(s, relinkChanges(s, at, at, 'https://b.example')),
        'See \\link("https://b.example"){the \\strong{site}} now.',
    );
    assert.equal(
        apply(s, relinkChanges(s, at, at, 'intro')),
        'See \\link(intro){the \\strong{site}} now.',
    );
    const l = 'A \\link("u")[[a{b]] z';
    const c = l.indexOf('a{');
    assert.equal(apply(l, unlinkChanges(l, c, c)), 'A [[a{b]] z');
    assert.equal(apply(l, relinkChanges(l, c, c, 'v')), 'A \\link(v)[[a{b]] z');
    assert.throws(() => unlinkChanges(l, 0, 0), /link/i);
});
