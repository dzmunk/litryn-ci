import assert from 'node:assert/strict';
import { test } from 'node:test';
import { fitting, noteIn, offersIn } from './offers';

const range = { start: { character: 3 }, end: { character: 5 } };
const item = (label: string, more = {}) => ({
    label,
    sortText: '000000',
    textEdit: { range, newText: label },
    ...more,
});
const labels = (answer: unknown, word: string) =>
    fitting(offersIn(answer)!.offers, word).map(({ label }) => label);

test('an answer is one word and what can stand in its place', () => {
    const more = {
        labelDetails: { description: 'command' },
        detail: 'A heading.',
        documentation: { kind: 'markdown', value: 'Default: `1`.' },
    };
    assert.deepEqual(offersIn({ items: [item('heading', more), item('b')] }), {
        from: 3,
        to: 5,
        offers: [
            {
                label: 'heading',
                aside: 'command',
                means: 'A heading.',
                says: 'Default: `1`.',
                text: 'heading',
            },
            { label: 'b', aside: '', means: '', says: '', text: 'b' },
        ],
    });
    assert.equal(offersIn({ items: [] }), null, 'nothing can be written');
    assert.equal(offersIn(null), null, 'nor was anything told');
});

test('a word fits the names that begin with it, then those that hold it, in their order', () => {
    const answer = { items: ['margin', 'text-align', 'align', 'Align-last'].map((l) => item(l)) };
    assert.deepEqual(labels(answer, ''), ['margin', 'text-align', 'align', 'Align-last']);
    assert.deepEqual(labels(answer, 'AL'), ['align', 'Align-last', 'text-align']);
    assert.deepEqual(labels(answer, 'alignment'), []);
});

test("a command's backslash is part of its name once it is typed", () => {
    const answer = { items: [item('\\rgb'), item('gb')] };
    assert.deepEqual(labels(answer, 'gb'), ['gb', '\\rgb']);
    assert.deepEqual(labels(answer, 'r'), ['\\rgb']);
    assert.deepEqual(labels(answer, '\\r'), ['\\rgb']);
    assert.deepEqual(labels(answer, '\\g'), []);
});

test('a note is what is said of the name pointed at', () => {
    assert.deepEqual(noteIn({ contents: { kind: 'markdown', value: 'A colour.' }, range }), {
        from: 3,
        to: 5,
        says: 'A colour.',
    });
    assert.equal(noteIn(null), null);
});
