import { test } from 'node:test';
import assert from 'node:assert/strict';
import { asDiagnostics, fixesIn } from './problem_fixes';

const place = (character: number) => ({ line: 0, character });
const edit = (from: number, to: number, newText = '') => ({
    range: { start: place(from), end: place(to) },
    newText,
});
type Edit = ReturnType<typeof edit>;
/** An answer's fix of problem `data`, with its edits of each file. */
const action = (data: number, changes: Record<string, Edit[]>) => ({
    title: 'Mend it',
    kind: 'quickfix.mend-it',
    diagnostics: [{ data }],
    edit: { changes },
});

test('problems are asked about by where they stand, each known by its place among them', () => {
    const problems = [
        { code: 2005, from: 4, to: 9, note: 'a note' },
        { code: 3018, from: 12, to: 12 },
    ];
    assert.deepEqual(asDiagnostics(problems), {
        context: {
            diagnostics: [
                { range: { start: place(4), end: place(9) }, code: 2005, data: 0 },
                { range: { start: place(12), end: place(12) }, code: 3018, data: 1 },
            ],
        },
    });
});

test('each fix goes to its problem, one of another file to none', () => {
    const problems = [
        { code: 2006, from: 10, to: 20 },
        { code: 2005, from: 30, to: 40 },
    ];
    const answer = [
        action(1, { '': [edit(31, 35, 'ab')] }),
        action(0, { 'parts/one.litryn': [edit(4, 4, 'x')] }),
        action(0, { '': [edit(2, 2, 'x')], 'parts/one.litryn': [edit(4, 4, 'x')] }),
        action(0, { '': [edit(2, 2, 'x')] }),
        action(1, { '': [edit(30, 40)] }),
    ];
    const fixes = fixesIn(answer, problems);
    assert.deepEqual(
        fixes.map((of) => of.map(({ changes }) => changes)),
        [
            [[{ from: 2, to: 2, insert: 'x' }]],
            [[{ from: 31, to: 35, insert: 'ab' }], [{ from: 30, to: 40, insert: '' }]],
        ],
    );
    assert.deepEqual([fixes[0]![0]!.kind, fixes[0]![0]!.label], ['mend-it', 'Mend it']);
    assert.deepEqual(fixesIn(null, problems), [[], []]);
    assert.deepEqual(fixesIn([], []), []);
});

test('the caret goes behind what was changed at the problem, or stays with it', () => {
    const caret = (from: number, to: number, ...edits: Edit[]) =>
        fixesIn([action(0, { '': edits })], [{ code: 1, from, to }])[0]![0]!.caret;
    // A name in place of another, behind it.
    assert.equal(caret(10, 30, edit(11, 17, 'strong')), 17);
    assert.equal(caret(10, 30, edit(11, 17, 'emph')), 15);
    // A command gone from round its text, behind that.
    assert.equal(caret(10, 30, edit(10, 18), edit(29, 30)), 21);
    // An option gone with the comma before it, or all of its line.
    assert.equal(caret(10, 15, edit(8, 20)), 8);
    // An option added within the problem.
    assert.equal(caret(10, 20, edit(19, 19, ', show: title')), 32);
    // Changes elsewhere: before it, after it and on both sides.
    assert.equal(caret(10, 20, edit(2, 4, 'abcdef')), 14);
    assert.equal(caret(10, 20, edit(25, 25, 'abcdef')), 10);
    assert.equal(caret(10, 20, edit(2, 2, 'ab'), edit(12, 12, 'c'), edit(25, 25, 'd')), 15);
});
