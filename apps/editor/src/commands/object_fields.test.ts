import { test } from 'node:test';
import assert from 'node:assert/strict';
import { say } from '../messages/say';
import { heldReading, reading } from '../testing/held_reading';
import { objectPropertySpecs } from './object_property_commands';
import type { CommandContext } from './registry';

const graph = {
    outcome: 0,
    values: [],
    images: [],
    graphics: [],
    nodes: [],
    frames: [{ generated: false, id: 'lead', node: 2, columns: 1, columnBalance: false }],
};
const set = (field: string, value: string, key = 'lead') => ({ key, document: '1', field, value });
const run = (context: CommandContext, arg: unknown) =>
    objectPropertySpecs.find((spec) => spec.id === 'object.set')!.run!(context, arg);

test('a value chosen while its object is read again is written on it once the reading lands', async () => {
    // A choice (Path side) and a number (Height), each chosen while the session's revision is not
    // yet read: the reading is held open while a new copy of the selection and then another object
    // are chosen, and released.
    for (const [field, value] of [
        ['path-side', 'bottom'],
        ['height', '2in'],
    ] as const) {
        const { context, changes, read, asked, land } = heldReading(
            reading('3', graph),
            reading('4', graph),
        );
        read.subject = { key: 'lead' };
        const pending = run(context, set(field, value));
        const first = await Promise.race([asked.then(() => 'read'), pending]);
        assert.equal(first, 'read', `${field}: it waits for the reading`);
        read.subject = { key: 'lead' };
        read.subject = { key: 'next' };
        assert.equal(changes.length, 0, `${field}: nothing is written while it is read`);
        land();
        assert.deepEqual(await pending, { kind: 'ok' }, field);
        const [[written, document, revision]] = changes as [(typeof changes)[0]];
        assert.equal(written.box ?? written.frame, 'lead', `${field}: on the object it showed`);
        assert.match(JSON.stringify(written), new RegExp(field), JSON.stringify(written));
        assert.deepEqual([document, revision], ['1', '4'], `${field}: at the revision read`);
    }
});

test('a key that holds for one tree shape is refused once the tree changed shape', async () => {
    const shaped = (id: string) => ({ ...graph, nodes: [{ kind: 1, parent: -1, owner: 0, id }] });
    const { context, changes, asked, land } = heldReading(
        reading('3', shaped('a')),
        reading('4', shaped('b')),
    );
    const pending = run(context, set('fill', 'black', '#0'));
    void asked.then(land);
    assert.deepEqual(await pending, { kind: 'refused', reason: say('canvas.select-again') });
    assert.equal(changes.length, 0);
});
