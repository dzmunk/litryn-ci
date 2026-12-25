import { test } from 'node:test';
import assert from 'node:assert/strict';
import { caretCandidates } from './caret_after_edit';

test('a paragraph made a heading keeps its caret after the words it stood after', () => {
    const old = '\\paginate(text){\\blankline\n\nWords 10}\n';
    const text = '\\paginate(text){\\blankline\n\n\\heading(level: 2){Words 10}}\n';
    const at = old.indexOf('}\n');
    const first = caretCandidates(old, text, at, at, undefined, at)[0];
    assert.equal(first, text.indexOf('10}') + 2, 'after "Words 10", inside the heading');
});

test("a caret at the paragraph's start goes before its words", () => {
    const old = 'x{\n\nWords here}';
    const text = 'x{\n\n\\list{\n\\item{Words here}\n}}';
    const at = old.indexOf('Words');
    assert.equal(
        caretCandidates(old, text, at, at, undefined, undefined)[0],
        text.indexOf('Words'),
    );
});

test("the edit's own caret comes first and no place is repeated", () => {
    const old = 'abc def';
    assert.deepEqual(caretCandidates(old, old, 3, 3, 5, 3), [5, 3]);
});

test('a caret before the first change stays where it is', () => {
    const old = 'one two three';
    const text = 'one two \\strong{three}';
    assert.equal(caretCandidates(old, text, 3, 3, undefined, undefined)[0], 3);
});

test("words repeated earlier are not taken for the caret's own", () => {
    const old = 'b x\n\nb';
    const text = 'b x\n\n\\heading{b}';
    const at = old.length;
    assert.equal(
        caretCandidates(old, text, at, at, undefined, undefined)[0],
        text.indexOf('b}') + 1,
    );
});

test('something put in at the caret leaves the caret after it, as typing does', () => {
    const old = 'x{Name}';
    const at = old.indexOf('}');
    const text = 'x{Name\\tab}';
    assert.equal(caretCandidates(old, text, at, at, undefined, at)[0], text.indexOf('}'));
    // A selection replaced is not an insertion at a caret.
    assert.notEqual(caretCandidates(old, 'x{\\tab}', 2, 6, undefined, undefined)[0], 6);
});
