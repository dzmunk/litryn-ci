import { createEvents } from '../../state/events';
import { initialState, type Outcome } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import { choose } from '../../testing/choose';
import type { UiContext } from '../shell/context';
import { createPageProperties } from './page_properties';
import type { KitChoice } from '../kit/dropdown';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));
const inches = (numerator: string, denominator = '1') => ({ numerator, denominator });
const page = (id: string, flow: number | null) => ({
    id,
    flow,
    numbering: flow === null ? null : 'roman',
    start: null,
});
const graph = {
    version: 1 as const,
    outcome: 0,
    pages: [page('cover', null), page('@guide/1', 0)],
    flows: [
        {
            id: 'guide',
            lengths: [
                inches('17', '2'),
                inches('11'),
                inches('1'),
                inches('1'),
                inches('1'),
                inches('1'),
                inches('1', '4'),
            ],
            bleed: [inches('0'), inches('1', '8'), inches('0'), inches('0')],
            columns: 2,
            columnBalance: true,
            occurrences: 1,
        },
    ],
};

type Ran = { id: string; arg: Record<string, string> };
function setup(answer: (ran: Ran) => Outcome | Promise<Outcome> = () => ({ kind: 'ok' })) {
    const { store, writers } = createStore(initialState());
    const ran: Ran[] = [];
    const ui = {
        store,
        events: createEvents(),
        commands: {
            run: async (id: string, arg?: unknown) => {
                const call = { id, arg: arg as Record<string, string> };
                ran.push(call);
                await settle();
                return answer(call);
            },
        },
    } as unknown as UiContext;
    /** The graph as read at `revision`, which the session holds. */
    const read = (revision: string, read: unknown = graph) => {
        writers.session.set({ document: '1', revision });
        const key = { document: '1', revision, publication: revision };
        writers.model.set({ publishing: { key, graph: read as never } });
    };
    read('1');
    const show = (id: string) => writers.selection.set({ ...store.get().selection, page: id });
    return { ui, ran, show, read };
}
const control = <T extends HTMLElement>(root: HTMLElement, selector: string) =>
    root.querySelector<T>(selector)!;

test("a paginate's page shows its page box; a designed page its numbering alone", async (root) => {
    const { ui, show } = setup();
    const properties = createPageProperties(ui);
    root.append(properties.root);
    const paginate = control(properties.root, '[data-test="properties.paginate"]');
    const numbering = control(properties.root, '[data-test="properties.page"]');
    show('@guide/1');
    await settle();
    assert.equal(numbering.dataset.owner, 'guide', 'the numbering is the paginate’s');
    assert.ok(!paginate.hidden, 'the paginate shows');
    const length = (key: string) =>
        control<HTMLInputElement>(paginate, `[data-test-key="${key}"] input`).value;
    assert.equal(length('width'), '8.5in', 'its width in inches');
    assert.equal(length('bleed.right'), '0.125in', 'a bleed edge');
    assert.equal(control<KitChoice>(paginate, '.kit-dropdown__trigger').value, '6', 'Letter');
    const style = control<KitChoice>(
        numbering,
        '[data-test="page-numbering.style"] .kit-dropdown__trigger',
    );
    assert.equal(style.value, 'roman', 'its numbering');
    show('cover');
    await settle();
    assert.ok(paginate.hidden, 'a designed page has no paginate');
    assert.equal(numbering.dataset.owner, 'cover', 'its own numbering');
    assert.equal(style.value, '', 'none written');
    properties.destroy();
});

test('a length commits as typed; a refusal shows under its field', async (root) => {
    const { ui, ran, show } = setup((call) =>
        call.arg.field === 'gutter' ? { kind: 'refused', reason: 'No.' } : { kind: 'ok' },
    );
    const properties = createPageProperties(ui);
    root.append(properties.root);
    show('@guide/1');
    await settle();
    const field = (key: string) =>
        control<HTMLInputElement>(properties.root, `[data-test-key="${key}"] input`);
    field('margin.top').value = '4in';
    field('margin.top').dispatchEvent(new Event('change'));
    field('gutter').value = '6mm';
    field('gutter').dispatchEvent(new Event('change'));
    await settle();
    await settle();
    await settle();
    assert.equal(
        JSON.stringify(ran.map((r) => [r.id, r.arg.paginate, r.arg.field, r.arg.value])),
        JSON.stringify([
            ['paginate.set', 'guide', 'margin.top', '4in'],
            ['paginate.set', 'guide', 'gutter', '6mm'],
        ]),
        'one command per field, in order',
    );
    const error = control(properties.root, '[data-test="paginate.error"]');
    assert.equal(error.textContent, 'No.', 'the reason');
    assert.equal(field('gutter').closest('.kit-field')!.nextElementSibling, error, 'under it');
    const style = control<KitChoice>(
        properties.root,
        '[data-test="page-numbering.style"] .kit-dropdown__trigger',
    );
    style.value = 'alpha';
    style.dispatchEvent(new Event('change'));
    await settle();
    assert.equal(
        JSON.stringify(ran.at(-1)),
        JSON.stringify({
            id: 'page.set-numbering',
            arg: { owner: 'guide', field: 'numbering', value: 'alpha' },
        }),
        'a style commits when chosen',
    );
    style.value = '';
    style.dispatchEvent(new Event('change'));
    await settle();
    assert.equal(
        JSON.stringify(ran.at(-1)),
        JSON.stringify({
            id: 'page.set-numbering',
            arg: { owner: 'guide', field: 'numbering', value: '' },
        }),
        'As before it removes the numbering',
    );
    properties.destroy();
});

test('a choice and a switch stand until they are written, whatever is read meanwhile', async (root) => {
    let answer = (_: Outcome) => {};
    const { ui, show, read } = setup(() => new Promise((resolve) => (answer = resolve)));
    const properties = createPageProperties(ui);
    root.append(properties.root);
    show('@guide/1');
    await settle();
    const size = control<KitChoice>(
        properties.root,
        '[data-test="properties.paginate"] .kit-dropdown__trigger',
    );
    const balance = control<HTMLElement & { checked: boolean }>(
        properties.root,
        '[data-test="paginate.balance"]',
    );
    const columns = control<HTMLInputElement>(
        properties.root,
        '[data-test="paginate.columns"] input',
    );
    const shown = () => JSON.stringify([size.value, balance.checked]);
    assert.equal(shown(), JSON.stringify(['6', true]), 'Letter, balanced');
    choose(size, '0');
    balance.click();
    await settle();
    // Another change's publication is read while these two wait.
    read('2', { ...graph, flows: [{ ...graph.flows[0], columns: 3 }] });
    await settle();
    assert.equal(columns.value, '3', 'the reading shows');
    assert.equal(shown(), JSON.stringify(['0', false]), 'what was given stands');
    answer({ kind: 'refused', reason: 'No.' });
    for (let i = 0; i < 3; i++) await settle();
    assert.equal(shown(), JSON.stringify(['6', false]), 'the size refused is as before');
    answer({ kind: 'refused', reason: 'No.' });
    for (let i = 0; i < 3; i++) await settle();
    assert.equal(shown(), JSON.stringify(['6', true]), 'and the switch');
    properties.destroy();
});

test('the page box stands while the page selected is not yet in the graph read', async (root) => {
    const { ui, show } = setup();
    const properties = createPageProperties(ui);
    root.append(properties.root);
    const paginate = control(properties.root, '[data-test="properties.paginate"]');
    show('@guide/1');
    await settle();
    const width = control<HTMLInputElement>(paginate, '[data-test-key="width"] input');
    // A page the next publication names before its graph is read.
    show('@guide/2');
    await settle();
    assert.ok(!paginate.hidden, 'still shown');
    assert.equal(width.value, '8.5in', 'as last read');
    assert.equal(
        control<HTMLInputElement>(paginate, '[data-test-key="width"] input'),
        width,
        'the same field',
    );
    properties.destroy();
});
