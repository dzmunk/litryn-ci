import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { PublishingState } from '../protocol';
import { deletedKey, inches } from './geometry';

const node = (kind: string, parent: number | null, id = '') => ({ id, kind, parent });
const graphOf = (nodes: ReturnType<typeof node>[]) => ({ nodes }) as unknown as PublishingState;
const picture = (n: number, id = '') => ({ id, node: n, digest: 'a'.repeat(64) });

test('a picture is deleted with the group that holds it alone', () => {
    // A fit's group round the picture: the group goes, by its key.
    assert.equal(deletedKey(graphOf([node('group', null), node('image', 0)]), picture(1)), '#0');
    assert.equal(
        deletedKey(graphOf([node('group', null, 'cover'), node('image', 0)]), picture(1)),
        'cover',
    );
    // A group holding more, a picture on the page and any other object: the object alone.
    const shared = graphOf([node('group', null), node('image', 0), node('graphic', 0)]);
    assert.equal(deletedKey(shared, picture(1)), '#1');
    assert.equal(deletedKey(graphOf([node('image', null)]), picture(0, 'logo')), 'logo');
    const frame = graphOf([node('group', null), node('frame', 0, 'text')]);
    assert.equal(deletedKey(frame, { id: 'text', node: 1 }), 'text');
});

test('a number is read as the decimal or the fraction it is typed as', () => {
    assert.deepEqual(inches('1.50'), { numerator: '3', denominator: '2' });
    assert.deepEqual(inches('2 / 6'), { numerator: '1', denominator: '3' });
    assert.throws(() => inches('1/0'));
});
