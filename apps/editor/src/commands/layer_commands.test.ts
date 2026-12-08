import { test } from 'node:test';
import assert from 'node:assert/strict';
import { initialState } from '../state/slices';
import { layerSpecs, printingMask } from './layer_commands';
import type { CommandContext } from './registry';

// Bottom first, as the graph lists them.
const layers = [
    { name: 'art', nonPrinting: false },
    { name: 'notes', nonPrinting: true },
];

test('a layer sets or clears only its own bit', () => {
    assert.equal(printingMask(layers, 'art', true), 3);
    assert.equal(printingMask(layers, 'notes', false), 0);
    assert.equal(printingMask(layers, 'notes', true), 2);
    assert.equal(printingMask(layers, 'gone', true), null);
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

test('a layer’s printing is one edit of the whole mask at the current revision', async () => {
    const { context, changes } = setup();
    const outcome = await run(context, { layer: 'notes', nonPrinting: false, document: '1' });
    assert.deepEqual(outcome, { kind: 'ok' });
    assert.deepEqual(changes, [[{ kind: 'non-printing', value: 0 }, '1', '4']]);
});

test('another document or a graph of another revision is refused, unchanged', async () => {
    const other = setup();
    const moved = await run(other.context, { layer: 'art', nonPrinting: true, document: '2' });
    assert.match((moved as { reason: string }).reason, /Another document/);
    const stale = setup('3');
    const unread = await run(stale.context, { layer: 'art', nonPrinting: true, document: '1' });
    assert.match((unread as { reason: string }).reason, /no layer art/);
    assert.equal(other.changes.length + stale.changes.length, 0);
});
