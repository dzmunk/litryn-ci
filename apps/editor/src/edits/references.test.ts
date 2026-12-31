import { test } from 'node:test';
import assert from 'node:assert/strict';
import { referenceTargets, referenceTo } from './references';

test('a reference asks the session to name a call only when it has no id', () => {
    const entry = {
        source: [5, 23] as const,
        label: '',
        title: '2 Résults',
        number: '1',
        kind: 'heading',
    };
    assert.deepEqual(referenceTo(entry), {
        kind: 'reference',
        name: 'results',
        call: entry.source,
        show: 'label',
    });
    assert.deepEqual(referenceTo({ ...entry, label: 'steps' }, 'page'), {
        kind: 'reference',
        name: 'steps',
        call: null,
        show: 'page',
    });
    assert.equal(
        referenceTo({ ...entry, kind: 'equation', number: '(1)', title: '' }).name,
        'equation-1',
    );
    assert.equal(referenceTo({ ...entry, title: '港' }).name, 'heading');
});

/** An element as the outline lists it. */
const element = (kind: string, given: object) => ({
    kind,
    label: '',
    number: '1',
    title: '',
    generated: false,
    source: [0, 9] as [number, number],
    ...given,
});

test('the targets with an id, or one that can take one, then the placed elements with an id', () => {
    const listed = referenceTargets(
        [
            element('heading', { title: 'Tides' }),
            element('equation', { label: 'mean', number: '(1)' }),
            element('heading', { title: 'Made', generated: true }),
            element('heading', { generated: true, label: 'house.made', title: 'Made' }),
            element('heading', { sourceFile: 'other.litryn', title: 'Elsewhere' }),
            element('table', { sourceFile: 'other.litryn', label: 'receipts' }),
            element('item', { number: '3.' }),
        ],
        {
            pages: [{ id: 'map' }, { id: '@@page1' }],
            frames: [
                { id: 'side', generated: false },
                { id: 'body2', generated: true },
            ],
            stories: [{ id: 'main' }],
            flows: [{ id: 'book' }],
        },
    );
    assert.deepEqual(
        listed.map((t) => [t.kind, t.label, t.shows.join(' ')]),
        [
            ['heading', '', 'label number title label-title page'],
            ['equation', 'mean', 'label number page'],
            ['heading', 'house.made', 'label number title label-title page'],
            ['table', 'receipts', 'label number page'],
            ['page', 'map', 'page'],
            ['frame', 'side', 'page'],
            ['story', 'main', 'page'],
            ['paginate', 'book', 'page'],
        ],
    );
});
