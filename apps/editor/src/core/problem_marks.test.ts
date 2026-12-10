import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { Problem } from '../protocol';
import { markBoxes, utf16Offset, utf8Offsets } from './problem_marks';

// The reference: each offset's UTF-8 offset by encoding the text up to it, as the browser does.
const encoder = new TextEncoder();
const reference = (problems: readonly Problem[], text: string) =>
    problems.flatMap((p) => {
        if (!p.mark || p.code >= 4000) return [];
        const utf8 = (at: number) => encoder.encode(text.slice(0, at)).length;
        const start = utf8(p.from);
        return [{ ...p.mark, invocation: [start, utf8(p.to) - start] }];
    });

const mark = (page: number) => ({
    page,
    frame: null,
    box: [1, 2, 3, 4] as [number, number, number, number],
});

// A small deterministic generator, so a failure names its seed.
function random(seed: number) {
    return () => {
        seed = (seed * 1103515245 + 12345) & 0x7fffffff;
        return seed / 0x80000000;
    };
}

const pieces = ['a', ' ', '\n', 'é', 'ß', '€', '中', '😀', '\u{10ffff}', '\ud800', '\udc00', '\0'];

test('one pass gives each offset what encoding the text up to it gives', () => {
    const text = 'a😀b𐀀\udc00\ud800€';
    const offsets = [...Array(text.length + 3).keys()].reverse();
    const one = utf8Offsets(text, offsets);
    for (const at of offsets)
        assert.equal(one.get(at), encoder.encode(text.slice(0, at)).length, `${at}`);
});

test('marked boxes equal the encoded ones over varied text, surrogates and unsorted boxes', () => {
    for (let seed = 1; seed <= 200; seed++) {
        const next = random(seed);
        const text = Array.from(
            { length: Math.floor(next() * 60) },
            () => pieces[Math.floor(next() * pieces.length)],
        ).join('');
        const problems: Problem[] = Array.from({ length: Math.floor(next() * 12) }, (_, i) => {
            const a = Math.floor(next() * (text.length + 2)),
                b = Math.floor(next() * (text.length + 2));
            return {
                code: next() < 0.2 ? 4001 : 3000 + i,
                from: Math.min(a, b),
                to: Math.max(a, b),
                ...(next() < 0.8 ? { mark: mark(i) } : {}),
            };
        });
        assert.deepEqual(markBoxes(problems, text), reference(problems, text), `seed ${seed}`);
    }
});

test('many boxes over a long source take one pass over it', () => {
    // A megabyte of mixed text and twenty thousand marked problems: encoding the text up to each
    // offset would encode gigabytes; one pass reads the text once.
    const text = 'Ünïcode 😀 text, '.repeat(64 * 1024);
    const problems: Problem[] = Array.from({ length: 20000 }, (_, i) => {
        const at = (i * 7919) % (text.length - 10);
        return { code: 3001, from: at, to: at + 9, mark: mark(i) };
    });
    const started = performance.now();
    const boxes = markBoxes(problems, text);
    const elapsed = performance.now() - started;
    assert.equal(boxes.length, problems.length);
    const sample = problems.filter((_, i) => i % 997 === 0);
    assert.deepEqual(
        markBoxes(sample, text),
        reference(sample, text),
        'a sample agrees with the encoded offsets',
    );
    assert(elapsed < 1500, `${elapsed.toFixed(0)} ms for ${problems.length} boxes`);
});

test('the UTF-8 byte offsets of a page range map to UTF-16', () => {
    const text = 'é😀\\x';
    assert.equal(utf16Offset(text, 2), 1);
    assert.equal(utf16Offset(text, 6), 3);
    assert.equal(utf16Offset(text, 99), text.length);
});

test('an atom counts its own bytes, both ways', () => {
    // Source bytes: a E9 b FF FE c, shown as a�b�c; a genuine U+FFFD counts three.
    const text = 'a�b�c�',
        atoms = [1, 1, 1, 3, 3, 2];
    const bytes = utf8Offsets(text, [0, 1, 2, 3, 4, 5, 6], atoms);
    assert.deepEqual([...bytes.values()], [0, 1, 2, 3, 5, 6, 9]);
    for (const [unit, byte] of bytes) assert.equal(utf16Offset(text, byte, atoms), unit);
    const problem = { code: 3380, from: 3, to: 4, mark: mark(0) };
    assert.deepEqual(markBoxes([problem], text, atoms)[0].invocation, [3, 2]);
});
