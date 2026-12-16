import { createEvents } from '../../state/events';
import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import type { KitSection } from '../kit/section';
import type { UiContext } from '../shell/context';
import { createHeaderFooterProperties } from './header_footer_properties';
import { createPropertiesFrame } from './properties_frame';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));
const same = (actual: unknown, expected: unknown, message = 'as written') =>
    assert.equal(JSON.stringify(actual), JSON.stringify(expected), message);
const slot = (kind: string, text = '') => ({ kind, start: 0, length: text.length, text });
const unset = slot('unset');
const graph = {
    version: 1 as const,
    outcome: 0,
    pages: [
        { id: 'cover', flow: null, side: null, opening: null },
        { id: '@guide/1', flow: 0, side: null, opening: null },
    ],
    flows: [{ id: 'guide' }],
    margins: [
        {
            owner: 'document',
            index: 0,
            field: 'header',
            start: 0,
            length: 0,
            slots: [slot('text', 'Book'), unset, unset, unset, unset],
        },
        {
            owner: 'flow',
            index: 0,
            field: 'footer',
            start: 0,
            length: 0,
            slots: [unset, slot('none'), unset, unset, slot('text', 'Page \\page-number')],
        },
    ],
};

type Ran = { id: string; arg: { owner: string; field: string; slots: unknown[] } };
function setup() {
    const { store, writers } = createStore(initialState());
    const ran: Ran[] = [];
    const events = createEvents();
    const ui = {
        store,
        events,
        commands: {
            run: async (id: string, arg?: unknown) => {
                ran.push({ id, arg: arg as Ran['arg'] });
                await settle();
                return { kind: 'ok' };
            },
        },
    } as unknown as UiContext;
    writers.session.set({ document: '1', revision: '1' });
    const key = { document: '1', revision: '1', publication: '1' };
    writers.model.set({ publishing: { key, graph: graph as never } });
    writers.selection.set({ ...store.get().selection, page: '@guide/1' });
    return { ui, ran, events };
}
const input = (root: HTMLElement, field: string, key: number) =>
    root.querySelector<HTMLInputElement>(
        `[data-test="header-footer.${field}"][data-test-key="${key}"] input`,
    )!;
/** Opens the section, whose fields then load as a part. */
async function opened(root: HTMLElement) {
    const section = root.querySelector<KitSection>('[data-test="properties.header-footer"]')!;
    assert.equal(section.expanded, false, 'the section stands closed at first');
    section.expanded = true;
    for (let i = 0; i < 100 && !root.querySelector('[data-test="header-footer.owner"]'); i++)
        await new Promise((resolve) => setTimeout(resolve, 10));
}
const commit = (control: HTMLInputElement, value: string) => {
    control.value = value;
    control.dispatchEvent(new Event('change'));
};

test('the document’s header and a paginate’s footer by page, each written as one value', async (root) => {
    const { ui, ran } = setup();
    const properties = createHeaderFooterProperties(ui);
    root.append(properties.root);
    await opened(root);
    const owner = root.querySelector<HTMLButtonElement>(
        '[data-test="header-footer.owner"] [role="combobox"]',
    )!;
    assert.equal(owner.textContent, 'Document', 'the current owner');
    owner.click();
    const items = [
        ...root.querySelectorAll<HTMLElement>(
            '[data-test="header-footer.owner"] [role="menuitemcheckbox"]',
        ),
    ];
    same(
        items.map((o) => o.textContent),
        ['Document', 'guide'],
        'the document, then the page’s paginate',
    );
    items[0]!.click();
    assert.equal(input(root, 'header', 0).value, 'Book', 'the document’s header');
    commit(input(root, 'footer', 0), '\\page-number');
    await settle();
    same(ran.at(-1), {
        id: 'page.set-margin-text',
        arg: {
            owner: '',
            field: 'footer',
            slots: [{ text: '\\page-number' }, null, null, null, null],
        },
    });
    owner.click();
    root.querySelectorAll<HTMLElement>(
        '[data-test="header-footer.owner"] [role="menuitemcheckbox"]',
    )[1]!.click();
    await settle();
    assert.equal(owner.textContent, 'guide', 'the selected owner');
    // The paginate's footer is by page: none on its first, its text on the rest.
    assert.ok(input(root, 'footer', 0).closest<HTMLElement>('.kit-field')!.hidden, 'no whole row');
    assert.equal(input(root, 'footer', 1).value, '', 'first page: none');
    assert.equal(input(root, 'footer', 4).value, 'Page \\page-number', 'the other pages');
    assert.equal(input(root, 'header', 0).placeholder, 'Book', 'the header inherited, greyed');
    commit(input(root, 'footer', 1), 'Opening');
    await settle();
    same(ran.at(-1)!.arg, {
        owner: 'guide',
        field: 'footer',
        slots: [null, { text: 'Opening' }, null, null, { text: 'Page \\page-number' }],
    });
    properties.destroy();
});

test('Different first page splits a value inherited, and Insert takes the field the page shows', async (root) => {
    const { ui, ran, events } = setup();
    const properties = createHeaderFooterProperties(ui);
    root.append(properties.root);
    await opened(root);
    const owner = root.querySelector<HTMLButtonElement>(
        '[data-test="header-footer.owner"] [role="combobox"]',
    )!;
    root.querySelector<HTMLButtonElement>('[data-test="header-footer.first-page"]')!.click();
    await settle();
    // The document's header splits; its footer, unwritten and inheriting none, stays unwritten.
    same(
        ran.map((r) => r.arg),
        [{ owner: '', field: 'header', slots: [null, 'none', null, null, { text: 'Book' }] }],
    );
    owner.click();
    root.querySelectorAll<HTMLElement>(
        '[data-test="header-footer.owner"] [role="menuitemcheckbox"]',
    )[1]!.click();
    await settle();
    assert.equal(owner.textContent, 'guide', 'the selected owner');
    events.emit('edit-margin-text', 'header');
    await settle();
    assert.equal(owner.value, '0', 'the document’s, the header the page shows');
    assert.equal(document.activeElement, input(root, 'header', 0), 'its header field');
    // The paginate writes the footer the page shows: Insert › Footer takes its field.
    events.emit('edit-margin-text', 'footer');
    await settle();
    assert.equal(owner.value, '1', 'the paginate’s');
    properties.destroy();
});

test('Find reads the closed section’s rows and, landing on one, loads its fields', async (root) => {
    const { ui } = setup();
    const frame = createPropertiesFrame(ui, [
        { scopes: ['page'], component: createHeaderFooterProperties(ui) },
    ]);
    root.append(frame.header, frame.root);
    await settle();
    const section = root.querySelector<KitSection>('[data-test="properties.header-footer"]')!;
    assert.equal(section.expanded, false, 'closed, its fields not loaded');
    assert.ok(!root.querySelector('[data-test="header-footer.first-page"]'), 'no switch yet');
    const find = root.querySelector<HTMLInputElement>('[data-test="properties.find"]')!;
    find.value = 'different first';
    find.dispatchEvent(new Event('input'));
    for (let i = 0; i < 100 && !root.querySelector('[data-test="header-footer.first-page"]'); i++)
        await new Promise((resolve) => setTimeout(resolve, 10));
    await settle();
    const first = root.querySelector<HTMLElement>('[data-test="header-footer.first-page"]')!;
    assert.ok(section.expanded && !section.hasAttribute('data-filtered'), 'found, and opened');
    assert.ok(!first.closest('[data-filtered]'), 'Different first page shown');
    assert.ok(
        input(root, 'header', 0).closest<HTMLElement>('[data-filtered]'),
        'the rows Find does not name stand aside',
    );
    frame.destroy();
});
