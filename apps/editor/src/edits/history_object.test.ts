import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { PublishingState } from '../protocol';
import type { TextObject } from '../state/slices';
import { restoredTarget } from './history_object';

// A page holding a frame (source 10..40), and a group (50..90) holding a rectangle (60..80) and an
// ellipse (82..88); and a story whose text holds a free ellipse (100..130) and an image in its line
// (140..160).
const node = (start: number, end: number, kind = 'graphic', parent: number | null = null) => ({
    kind,
    owner: 0,
    parent,
    end: kind === 'group' ? 4 : 0,
    reveal: { start, length: end - start },
});
const graph = {
    frames: [{ id: 'f', node: 0, page: 0 }],
    graphics: [
        { id: 'r', node: 2, page: 0 },
        { id: 'e', node: 3, page: 0 },
    ],
    images: [],
    owners: [{ kind: 'page' }],
    nodes: [
        node(10, 40),
        node(50, 90, 'group'),
        node(60, 80, 'graphic', 1),
        node(82, 88, 'graphic', 1),
    ],
    layers: [{ page: 0, node: 1 }],
} as unknown as PublishingState;
const inText = (figure: number, from: number, to: number) =>
    ({ story: 'text', figure, source: [from, to] }) as unknown as TextObject;
const objects = [inText(0, 100, 130), inText(1, 140, 160)];
const at = (from: number, to: number) => ({ from, to, revision: '2' });

test('an option written in an object selects that object, the smallest holding it', () => {
    assert.deepEqual(restoredTarget(graph, objects, at(62, 66), ''), { kind: 'object', key: 'r' });
    assert.deepEqual(restoredTarget(graph, objects, at(12, 12), ''), { kind: 'object', key: 'f' });
    assert.deepEqual(restoredTarget(graph, objects, at(110, 118), ''), {
        kind: 'in-text',
        key: 'text 0',
    });
});

test('a step moving objects past each other keeps the selected one, else takes the first', () => {
    assert.deepEqual(restoredTarget(graph, objects, at(95, 165), 'r'), {
        kind: 'in-text',
        key: 'text 0',
    });
    assert.deepEqual(restoredTarget(graph, objects, at(5, 85), 'r'), { kind: 'object', key: 'r' });
    assert.deepEqual(restoredTarget(graph, objects, at(5, 85), ''), { kind: 'object', key: 'f' });
});

test('a step on what a group holds selects the group when it changed more than one of them', () => {
    // Moved whole, the options of both written; stacked whole, while the group was selected.
    assert.deepEqual(restoredTarget(graph, objects, at(62, 86), ''), { kind: 'object', key: '#1' });
    assert.deepEqual(restoredTarget(graph, objects, at(45, 95), '#1'), {
        kind: 'object',
        key: '#1',
    });
    assert.deepEqual(restoredTarget(graph, objects, at(83, 85), '#1'), {
        kind: 'object',
        key: 'e',
    });
});

test('a step that removed its object selects nothing', () => {
    assert.equal(restoredTarget(graph, objects, at(42, 42), ''), null);
    assert.equal(restoredTarget(graph, null, at(110, 110), ''), null);
});
