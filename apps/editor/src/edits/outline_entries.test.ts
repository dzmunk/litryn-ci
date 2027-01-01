import { test } from 'node:test';
import assert from 'node:assert/strict';
import { Text } from '@codemirror/state';
import { type Outline, type OutlineEntry, entryNow } from './outline_entries';

/** The outline of `source`: each `\heading` with its id and title, and the two entries each
 * `\section` makes. */
function read(source: string): [Outline, Text] {
    const entries: OutlineEntry[] = [];
    const add = (at: number, length: number, label: string, title: string, generated: boolean) =>
        entries.push({
            kind: 'heading',
            level: 1,
            number: '',
            title,
            label,
            story: 's',
            reading: true,
            numbered: false,
            generated,
            source: [at, at + length],
            reveal: [at, at + length],
        });
    for (const m of source.matchAll(/\\(heading|section)(?:\((\w+)\))?\{([^}]*)\}/g)) {
        const id = m[2] ?? '';
        add(m.index, m[0].length, id, m[3]!, m[1] === 'section');
        if (m[1] === 'section') add(m.index, m[0].length, '', `${m[3]} notes`, true);
    }
    return [{ available: true, entries, references: [] }, Text.of(source.split('\n'))];
}

/** The title of entry `index` of `before` in the outline of `after`. */
function found(before: string, after: string, index: number) {
    const seen = read(before);
    return entryNow(seen[0].entries[index]!, seen, read(after))?.title;
}

const TWO = 'One.\n\n\\heading{Same}\n\nTwo.\n\n\\heading{Same}\n\nThree.';

test('an entry is found where the text typed meanwhile moved its call', () => {
    const typed = (from: string, to: string, last = false) => {
        const at = last ? TWO.lastIndexOf(from) : TWO.indexOf(from);
        return TWO.slice(0, at) + to + TWO.slice(at + from.length);
    };
    assert.equal(found(TWO, typed('One.', 'One and more.'), 1), 'Same');
    const second = typed('Same', 'Same and more', true);
    assert.equal(found(TWO, second, 1), 'Same and more', 'typed in it');
    assert.equal(found(TWO, second, 0), 'Same', 'typed in one like it');
    assert.equal(found(TWO, typed('One.', '\\heading{New}\n\nOne.'), 0), 'Same');
    assert.equal(found(TWO, typed('\\heading', 'New.\n\n\\heading'), 0), 'Same', 'just before it');
    const seen = read(TWO);
    assert.equal(entryNow(seen[0].entries[1]!, seen, seen), seen[0].entries[1], 'the same reading');
});

test('an entry whose call the change took is found by its id, or not at all', () => {
    assert.equal(found(TWO, TWO.replace('\\heading{Same}', 'Same'), 0), undefined);
    assert.equal(found(TWO, TWO.replace('\\heading{Same}', 'Same'), 1), 'Same');
    const sections = '\\heading(a){A}\n\nOne.\n\n\\heading(b){B}\n\nTwo.';
    const swapped = '\\heading(b){B}\n\nTwo.\n\n\\heading(a){A}\n\nOne.';
    assert.equal(found(sections, swapped, 0), 'A');
    assert.equal(found(sections, swapped, 1), 'B');
});

test('of the entries one command makes, the one pressed', () => {
    const made = 'One.\n\n\\section{Weir}\n\nTwo.';
    assert.equal(found(made, made.replace('One.', 'One and.'), 0), 'Weir');
    assert.equal(found(made, made.replace('One.', 'One and.'), 1), 'Weir notes');
});
