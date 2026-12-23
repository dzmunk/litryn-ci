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

const flat = '\\list(kind: numbered){\n  \\item{One}\n  \\item{T|wo}\n  \\item{Three}\n}';
const nested =
    '\\list(kind: numbered){\n  \\item{One\n    \\list(kind: numbered){\n      \\item{T|wo}\n    }\n  }\n  \\item{Three}\n}';

test('Increase level puts the item in a new list in the item above it, of its list’s kind', () => {
    assert.equal(apply(increaseLevelChanges, flat), nested);
    // Items written without an indentation keep theirs; the nested list is as deep below them.
    assert.equal(
        apply(increaseLevelChanges, '\\list{\n\\item{One}\n\\item{T|wo}\n}'),
        '\\list{\n\\item{One\n  \\list{\n    \\item{T|wo}\n  }\n}\n}',
    );
});

test('Decrease level undoes Increase level exactly', () => {
    assert.equal(apply(decreaseLevelChanges, nested), flat);
    const lines = (source: string) => source.replaceAll('\n', '\r\n');
    assert.equal(apply(increaseLevelChanges, lines(flat)), lines(nested));
    assert.equal(apply(decreaseLevelChanges, lines(nested)), lines(flat));
});

test('Increase level joins the list that ends the item above, as its items stand', () => {
    assert.equal(
        apply(
            increaseLevelChanges,
            '\\list{\n  \\item{One\n    \\list{\n      \\item{A}\n    }\n  }\n  \\item{|B}\n}',
        ),
        '\\list{\n  \\item{One\n    \\list{\n      \\item{A}\n      \\item{|B}\n    }\n  }\n}',
    );
    assert.equal(
        apply(increaseLevelChanges, '\\list{\n\\item{One\n\\list{\\item{A}}}\n\\item{|B}\n}'),
        '\\list{\n\\item{One\n\\list{\\item{A}\\item{|B}}}\n}',
    );
});

test('an item’s own nested list moves with it', () => {
    const own =
        '\\list{\n  \\item{One}\n  \\item{Two\n    \\list{\n      \\item{A}\n    }\n    a|fter\n  }\n}';
    const moved =
        '\\list{\n  \\item{One\n    \\list{\n      \\item{Two\n        \\list{\n          \\item{A}\n        }\n        a|fter\n      }\n    }\n  }\n}';
    assert.equal(apply(increaseLevelChanges, own), moved);
    assert.equal(apply(decreaseLevelChanges, moved), own);
});

test('Decrease level keeps the items after it after it, as its nested list', () => {
    assert.equal(
        apply(
            decreaseLevelChanges,
            '\\list{\n  \\item{One\n    \\list{\n      \\item{A}\n      \\item{|B}\n      \\item{C}\n    }\n  }\n}',
        ),
        '\\list{\n  \\item{One\n    \\list{\n      \\item{A}\n    }\n  }\n  \\item{|B\n    \\list{\n      \\item{C}\n    }\n  }\n}',
    );
});

test('the first item, an outermost item and literal text are refused', () => {
    assert.throws(() => increaseLevelChanges('\\list{\\item{One}}', 13, 13), /no item above/);
    assert.throws(() => decreaseLevelChanges('\\list{\\item{One}}', 13, 13), /outermost/);
    assert.throws(() => increaseLevelChanges('Plain text', 3, 3), /list item/);
    const literal = '\\list{\\item{A}\\item{B [[}]] x}}';
    assert.throws(() => increaseLevelChanges(literal, 22, 22), /literal/);
});
