import { test } from 'node:test';
import assert from 'node:assert/strict';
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
type Read = { key: { document: string; revision: string }; graph: unknown };

/** A context at revision 4 of document 1, whose session records each change, with `publishing`
 * read and the selection's subject in `read`; `ask` is a reading asked. */
function setup(publishing: Read, ask: (read: { publishing: Read }) => Promise<void>) {
    const changes: [Record<string, unknown>, string, string][] = [];
    const read = { subject: null as unknown, publishing };
    const session = {
        current: { document: '1', revision: '4' },
        pending: [],
        busy: false,
        wantedRender: false,
        renderSchedule: { pending: false },
        disconnected: false,
        waitSlot: async () => {},
        changePublishing: async (
            intent: Record<string, unknown>,
            document: string,
            revision: string,
        ) => {
            changes.push([intent, document, revision]);
        },
    };
    const context = {
        state: () => ({
            selection: { subject: read.subject },
            model: { publishing: read.publishing },
        }),
        events: { emit() {} },
        services: {
            session,
            input: { continuation: { active: false }, interrupt() {} },
            source: { composing: false },
            publication: { frame: {}, upToDate: () => true },
            onPage: () => false,
            queries: { publishing: () => ask(read) },
        },
    } as unknown as CommandContext;
    return { context, changes, read };
}
const set = (field: string, value: string, key = 'lead') => ({ key, document: '1', field, value });
const run = (context: CommandContext, arg: unknown) =>
    objectPropertySpecs.find((spec) => spec.id === 'object.set')!.run!(context, arg);
const stale = { key: { document: '1', revision: '3' }, graph };

test('a value chosen while its object is read again is written on it once the reading lands', async () => {
    // A choice (Path side) and a number (Height), each chosen while the session's revision is not
    // yet read: the reading is held open while a new copy of the selection and then another object
    // are chosen, and released.
    for (const [field, value] of [
        ['path-side', 'bottom'],
        ['height', '2in'],
    ] as const) {
        let asked = () => {};
        const reading = new Promise<void>((resolve) => (asked = resolve));
        let land = () => {};
        const { context, changes, read } = setup(stale, (read) => {
            asked();
            return new Promise<void>((resolve) => {
                land = () => {
                    read.publishing = { key: { document: '1', revision: '4' }, graph };
                    resolve();
                };
            });
        });
        read.subject = { key: 'lead' };
        const pending = run(context, set(field, value));
        const first = await Promise.race([reading.then(() => 'read'), pending]);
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
    const { context, changes } = setup(
        { key: { document: '1', revision: '3' }, graph: shaped('a') },
        async (read) => {
            read.publishing = { key: { document: '1', revision: '4' }, graph: shaped('b') };
        },
    );
    const outcome = (await run(context, set('fill', 'black', '#0'))) as { kind: string };
    assert.equal(outcome.kind, 'refused');
    assert.equal(changes.length, 0);
});
