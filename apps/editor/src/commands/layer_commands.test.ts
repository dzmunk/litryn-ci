import { test } from 'node:test';
import assert from 'node:assert/strict';
import { initialState } from '../state/slices';
import { layerSpecs, printingLayers } from './layer_commands';
import type { CommandContext } from './registry';

// Bottom first, as the graph lists them.
const layers = [
    { name: 'art', nonPrinting: false },
    { name: 'notes', nonPrinting: true },
];

test('a layer is added to or taken from the non-printing ones, the others kept', () => {
    assert.deepEqual(printingLayers(layers, 'art', true), [0, 1]);
    assert.deepEqual(printingLayers(layers, 'notes', false), []);
    assert.deepEqual(printingLayers(layers, 'notes', true), [1]);
    assert.equal(printingLayers(layers, 'gone', true), null);
    // However many layers there are: the fortieth's index, past any fixed width.
    const many = Array.from({ length: 40 }, (_, k) => ({ name: `L${k}`, nonPrinting: k === 3 }));
    assert.deepEqual(printingLayers(many, 'L39', true), [3, 39]);
    assert.deepEqual(printingLayers(many, 'L3', false), []);
});

/** A context whose graph was read at `read` and whose session stands at revision 4. */
function setup(read = '4') {
    const changes: unknown[] = [];
    const state = initialState();
    const graph = { documentLayers: layers };
    const model = {
        ...state.model,
        publishing: { key: { document: '1', revision: read, publication: 'p' }, graph },
    };
    const context = {
        state: () => ({ ...state, model }),
        services: {
            session: {
                current: { document: '1', revision: '4' },
                pending: [],
                busy: false,
                wantedRender: false,
                renderSchedule: { pending: false },
                disconnected: false,
                waitSlot: async () => {},
                changePublishing: async (intent: unknown, document: string, revision: string) =>
                    void changes.push([intent, document, revision]),
            },
            input: { continuation: { active: false }, interrupt() {} },
            source: { composing: false },
            publication: { frame: {}, upToDate: () => true },
            onPage: () => false,
        },
    } as unknown as CommandContext;
    return { context, changes };
}
const run = (context: CommandContext, arg: unknown) => layerSpecs[0]!.run!(context, arg);

test('a layer’s printing is one edit of the whole list at the current revision', async () => {
    const { context, changes } = setup();
    const outcome = await run(context, { layer: 'notes', nonPrinting: false, document: '1' });
    assert.deepEqual(outcome, { kind: 'ok' });
    assert.deepEqual(changes, [[{ kind: 'non-printing', layers: [] }, '1', '4']]);
});

test('another document or a graph of another revision is refused, unchanged', async () => {
    const other = setup();
    const moved = await run(other.context, { layer: 'art', nonPrinting: true, document: '2' });
    assert.match((moved as { reason: string }).reason, /Another document/);
    const stale = setup('3');
    const unread = await run(stale.context, { layer: 'art', nonPrinting: true, document: '1' });
    assert.match((unread as { reason: string }).reason, /no layer art/);
    const swapped = setup();
    Object.assign(swapped.context.services.session.current!, { libraryGeneration: 1 });
    const changed = await run(swapped.context, { layer: 'art', nonPrinting: true, document: '1' });
    assert.equal((changed as { kind: string }).kind, 'refused');
    assert.equal(other.changes.length + stale.changes.length + swapped.changes.length, 0);
});
