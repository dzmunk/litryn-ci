import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { PublishingState } from '../protocol';
import { artworkFrames, decorationsOf, decorationsText } from './decorations';
import { decorationChange, decorationFieldChange } from './decoration_changes';

// Page `cover` paints band; paginate `body` makes page `@page2` and paints nothing; page `notes`
// decorates by page (`first:`); artwork `band` has one text frame with no id.
const graph = {
    outcome: 0,
    pages: [
        { id: 'cover', flow: null, inherits: false, written: null },
        { id: '@page2', flow: 0, inherits: false, written: null },
        { id: 'notes', flow: null, inherits: false, written: null },
    ],
    flows: [{ id: 'body' }],
    owners: [
        { kind: 'page', id: 'cover' },
        { kind: 'flow', id: 'body' },
        { kind: 'page', id: 'notes' },
        { kind: 'artwork', id: 'band' },
        { kind: 'artwork', id: '@artwork1' },
    ],
    nodes: [
        { owner: 0, kind: 'instance', id: '', depth: 0, on: 'all', artwork: 3 },
        { owner: 2, kind: 'instance', id: '', depth: 0, on: 'first', artwork: 3 },
        { owner: 3, kind: 'frame', id: '' },
    ],
} as unknown as PublishingState;

test("a page's decorations are its own, or its paginate's", () => {
    assert.match(decorationsText(graph, 'cover'), /band/);
    assert.match(decorationsText(graph, '@page2'), /No decorations/);
    assert.match(decorationsText(graph, 'notes'), /Source/);
    assert.deepEqual(artworkFrames(graph, 'band'), [{ value: '*', label: 'First text frame' }]);
});

test("Add and Remove last rewrite the owner's list; one by page is refused", () => {
    assert.deepEqual(decorationChange(graph, '@page2', 'add', 'band'), {
        kind: 'owner-decorations',
        owner: 'body',
        decorations: ['band'],
    });
    assert.deepEqual(decorationChange(graph, 'cover', 'remove-last', ''), {
        kind: 'owner-decorations',
        owner: 'cover',
        decorations: [],
    });
    assert.match(decorationChange(graph, '@page2', 'remove-last', '') as string, /No decorations/);
    assert.match(decorationChange(graph, 'notes', 'add', 'band') as string, /Source/);
    // An artwork with no id cannot be named.
    assert.match(decorationChange(graph, 'cover', 'add', '@artwork1') as string, /artwork/);
});

test('a copy detaches into a page you designed, of an artwork it paints', () => {
    assert.deepEqual(decorationChange(graph, 'cover', 'detach', 'band'), {
        kind: 'page-tree',
        action: 'detach',
        ids: [],
        target: 'cover',
        name: 'band',
    });
    assert.match(decorationChange(graph, '@page2', 'detach', 'band') as string, /designed/);
});

test('a running head or the page count goes in an artwork frame', () => {
    assert.deepEqual(
        decorationFieldChange(graph, {
            artwork: 'band',
            frame: '*',
            field: 'running-head',
            level: 2,
            which: 'first',
            show: 'label-title',
        }),
        {
            kind: 'decoration-field',
            artwork: 'band',
            frame: '',
            field: 'running-head',
            level: 2,
            which: 'first',
            show: 'label-title',
        },
    );
    assert.deepEqual(
        decorationFieldChange(graph, { artwork: 'band', frame: '*', field: 'page-count' }),
        { kind: 'decoration-field', artwork: 'band', frame: '', field: 'page-count' },
    );
    assert.equal(
        typeof decorationFieldChange(graph, {
            artwork: 'band',
            frame: 'gone',
            field: 'page-count',
        }),
        'string',
    );
});

test('a page owner’s decorations leave out its headers and footers', () => {
    const owners = [
        { kind: 'flow', id: 'guide' },
        { kind: 'artwork', id: 'mark' },
        { kind: 'artwork', id: '@footer1' },
    ];
    const instance = (artwork: number) => ({
        kind: 'instance',
        owner: 0,
        id: '',
        depth: 0,
        on: 'all',
        artwork,
    });
    const graph = {
        outcome: 0,
        owners,
        nodes: [instance(2), instance(1)],
    } as unknown as PublishingState;
    assert.deepEqual(decorationsOf(graph, 'guide'), ['mark']);
});
