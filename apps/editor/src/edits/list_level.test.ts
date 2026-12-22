import { test } from 'node:test';
import assert from 'node:assert/strict';
import { decreaseLevelChanges, increaseLevelChanges } from './list_level';

/** The source after the edit, with `|` where the caret is, given the caret at `|`. */
function apply(edit: typeof increaseLevelChanges, marked: string) {
    const at = marked.indexOf('|');
    const source = marked.replace('|', '');
    const { changes, caret } = edit(source, at, at);
    let out = source;
    for (const c of [...changes].sort((a, b) => b.from - a.from))
        out = out.slice(0, c.from) + c.insert + out.slice(c.to);
    return out.slice(0, caret) + '|' + out.slice(caret);
}

test('Increase level puts the item in a new list in the item above it, of its list’s kind', () => {
    assert.equal(
        apply(
            increaseLevelChanges,
            '\\list(kind: numbered){\n\\item{One}\n\\item{T|wo}\n\\item{Three}\n}',
        ),
        '\\list(kind: numbered){\n\\item{One\n\\list(kind: numbered){\\item{T|wo}}}\n\\item{Three}\n}',
    );
});

test('Increase level joins the list that ends the item above', () => {
    assert.equal(
        apply(increaseLevelChanges, '\\list{\n\\item{One\n\\list{\\item{A}}}\n\\item{|B}\n}'),
        '\\list{\n\\item{One\n\\list{\\item{A}\n\\item{|B}}}\n}',
    );
});

test('Decrease level undoes Increase level exactly', () => {
    const nested = '\\list{\n\\item{One\n\\list{\\item{T|wo}}}\n\\item{Three}\n}';
    assert.equal(
        apply(decreaseLevelChanges, nested),
        '\\list{\n\\item{One}\n\\item{T|wo}\n\\item{Three}\n}',
    );
});

test('Decrease level keeps the items after it after it, as its nested list', () => {
    assert.equal(
        apply(
            decreaseLevelChanges,
            '\\list{\n\\item{One\n\\list{\\item{A}\n\\item{|B}\n\\item{C}}}\n}',
        ),
        '\\list{\n\\item{One\n\\list{\\item{A}}}\n\\item{|B\n\\list{\n\\item{C}\n}}\n}',
    );
});

test('the first item, an outermost item and literal text are refused', () => {
    assert.throws(() => increaseLevelChanges('\\list{\\item{One}}', 13, 13), /no item above/);
    assert.throws(() => decreaseLevelChanges('\\list{\\item{One}}', 13, 13), /outermost/);
    assert.throws(() => increaseLevelChanges('Plain text', 3, 3), /list item/);
    const literal = '\\list{\\item{A}\\item{B [[}]] x}}';
    assert.throws(() => increaseLevelChanges(literal, 22, 22), /literal/);
});
