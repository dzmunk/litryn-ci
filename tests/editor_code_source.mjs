import assert from 'node:assert/strict';
import { codeChanges } from '../apps/editor/src/edits/code_source.ts';
const apply = (text, changes) =>
    changes
        .slice()
        .reverse()
        .reduce((s, c) => s.slice(0, c.from) + c.insert + s.slice(c.to), text);

// Text within one line becomes exact inline code; nothing is escaped. Balanced
// braces use a braced body; otherwise a literal group.
const line = 'Run tool --help \\strong{x} now.';
const from = line.indexOf('tool'),
    to = line.indexOf(' now');
assert.equal(apply(line, codeChanges(line, from, to)), 'Run \\verb{tool --help \\strong{x}} now.');
assert.equal(apply('a}b', codeChanges('a}b', 0, 3)), '\\verb[[a}b]]');
// The level is the smallest whose closer cannot occur inside the text.
assert.equal(apply('a]]b{', codeChanges('a]]b{', 0, 5)), '\\verb[=[a]]b{]=]');
assert.equal(apply('{a]', codeChanges('{a]', 0, 3)), '\\verb[=[{a]]=]');
assert.equal(apply('a]=]]]{', codeChanges('a]=]]]{', 0, 7)), '\\verb[==[a]=]]]{]==]');
assert.equal(apply('a]]b', codeChanges('a]]b', 0, 4)), '\\verb{a]]b}');
console.log('PASS inline code wraps exact text at the smallest safe level');

// Whole selected lines become a listing on its own lines; line endings are kept.
const block = 'Intro\n  if x:\n\n    y]]\nOutro';
const start = block.indexOf('  if'),
    end = block.indexOf('Outro');
assert.equal(
    apply(block, codeChanges(block, start, end)),
    'Intro\n\\verbatim{\n  if x:\n\n    y]]\n}\nOutro',
);
const crlf = 'a\r\nb\r\nc';
assert.equal(apply(crlf, codeChanges(crlf, 0, 6)), '\\verbatim{\r\na\r\nb\r\n}\r\nc');
const unbalanced = 'x}\ny]]\nz';
assert.equal(apply(unbalanced, codeChanges(unbalanced, 0, 6)), '\\verbatim[=[\nx}\ny]]\n]=]\nz');
console.log('PASS whole lines become a listing with exact line endings');

// Empty selections and partial multi-line selections refuse.
assert.throws(() => codeChanges('abc', 1, 1));
assert.throws(() => codeChanges('ab\ncd', 1, 4));
assert.throws(() => codeChanges('ab\ncd', 0, 4));
console.log('PASS code control refusals');
