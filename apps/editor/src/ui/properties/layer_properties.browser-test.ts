import { createEvents } from '../../state/events';
import { initialState, type Outcome } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from '../shell/context';
import { createLayerProperties } from './layer_properties';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));

function setup(answer: Outcome) {
    const { store, writers } = createStore(initialState());
    const ran: unknown[] = [];
    const ui = {
        store,
        events: createEvents(),
        commands: {
            run: async (id: string, arg?: unknown) => {
                ran.push([id, arg]);
                await settle();
                return answer;
            },
        },
    } as unknown as UiContext;
    const read = (documentLayers: { name: string; nonPrinting: boolean }[]) => {
        writers.session.set({ document: '1', revision: '4' });
        const key = { document: '1', revision: '4', publication: 'p' };
        writers.model.set({ publishing: { key, graph: { documentLayers } as never } });
    };
    return { ui, ran, read, writers };
}

test('each layer, top first, with a switch that writes its printing', async (root) => {
    const { ui, ran, read } = setup({ kind: 'ok' });
    const layers = createLayerProperties(ui);
    root.append(layers.root);
    assert.ok(layers.root.hidden, 'no layers, no section');
    read([
        { name: 'art', nonPrinting: false },
        { name: 'notes', nonPrinting: true },
    ]);
    await settle();
    const rows = [...layers.root.querySelectorAll<HTMLElement>('[data-document-layer]')];
    assert.equal(rows.map((r) => r.dataset.documentLayer).join(), 'notes,art', 'top first');
    const notes = rows[0]!.querySelector<HTMLElement>(
        '[data-test="document-layers.non-printing"]',
    )!;
    assert.equal(notes.getAttribute('aria-checked'), 'true', 'notes does not print');
    notes.click();
    await settle();
    assert.equal(
        JSON.stringify(ran),
        JSON.stringify([
            ['document.set-layer-printing', { layer: 'notes', nonPrinting: false, document: '1' }],
        ]),
        'one command naming the layer',
    );
    layers.destroy();
});

test('a refusal says why and the switch shows the layer as it stands', async (root) => {
    const { ui, read } = setup({ kind: 'refused', reason: 'No.' });
    const layers = createLayerProperties(ui);
    root.append(layers.root);
    read([{ name: 'art', nonPrinting: false }]);
    await settle();
    const art = layers.root.querySelector<HTMLElement>(
        '[data-test="document-layers.non-printing"]',
    )!;
    art.click();
    await settle();
    await settle();
    assert.equal(art.getAttribute('aria-checked'), 'false', 'unchanged');
    const error = layers.root.querySelector('[data-test="document-layers.error"]')!;
    assert.equal(error.textContent, 'No.', 'the reason');
    layers.destroy();
});

test('the layers stand, the same rows, while the next revision is read', async (root) => {
    const { ui, read, writers } = setup({ kind: 'ok' });
    const layers = createLayerProperties(ui);
    root.append(layers.root);
    read([{ name: 'art', nonPrinting: false }]);
    await settle();
    const row = layers.root.querySelector('[data-document-layer]');
    writers.session.set({ revision: '5' });
    await settle();
    assert.ok(!layers.root.hidden, 'still shown');
    assert.equal(layers.root.querySelector('[data-document-layer]'), row, 'the same row');
    layers.destroy();
});
