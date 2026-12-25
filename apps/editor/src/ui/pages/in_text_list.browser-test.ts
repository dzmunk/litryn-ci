import { createEvents } from '../../state/events';
import { initialState, type TextObject } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from '../shell/context';
import { createInTextList } from './in_text_list';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));

const object = (figure: number, page: number, command: string, anchor?: string): TextObject => ({
    story: 'body',
    figure,
    page,
    command,
    free: anchor === 'free',
    inLine: !anchor,
    sized: true,
    outlined: false,
    source: [figure * 10, figure * 10 + 8],
    options: anchor ? [['anchor', anchor, figure * 10 + 4]] : [],
});

function setup() {
    const { store, writers } = createStore(initialState());
    const ran: unknown[] = [];
    const ui = {
        store,
        events: createEvents(),
        commands: {
            run: async (id: string, arg?: unknown) => {
                ran.push([id, arg]);
                await settle();
                return { kind: 'ok' };
            },
        },
    } as unknown as UiContext;
    writers.session.set({ document: '1', revision: '4' });
    writers.publication.set({ id: 'p' });
    const key = { document: '1', revision: '4', publication: 'p' };
    const pages = [{ id: '@page1' }, { id: '@page2' }];
    writers.model.set({
        publishing: { key, graph: { pages } as never },
        textObjects: {
            key,
            objects: [
                object(0, 0, 'rectangle', 'free'),
                object(1, 0, 'mark'),
                object(2, 1, 'image', 'above'),
            ],
        },
    });
    return { ui, ran, writers };
}

test("Layers lists the page's objects in text, each choosing itself", async (root) => {
    const { ui, ran, writers } = setup();
    const list = createInTextList(ui);
    root.append(list.root);
    await settle();
    const rows = () => [
        ...list.root.querySelectorAll<HTMLElement>('[data-test="layers.in-text-select"]'),
    ];
    assert.equal(
        rows()
            .map((r) => r.textContent)
            .join('|'),
        'Rectangle · free|mark · in its line',
        'the first page: named by command and where each stands',
    );
    rows()[1]!.click();
    await settle();
    assert.equal(
        JSON.stringify(ran),
        JSON.stringify([
            ['object.read-in-text', null],
            ['object.select-in-text', 'body 1'],
        ]),
        'shown, it reads them; a row chooses its object',
    );
    writers.selection.set({
        page: '@page2',
        subject: { kind: 'in-text', key: 'body 2', what: 'Image', page: 2, publication: 'p' },
    });
    await settle();
    assert.equal(
        rows()
            .map((r) => r.textContent)
            .join(),
        'Image · above',
        'the page selected',
    );
    assert.equal(rows()[0]!.getAttribute('aria-pressed'), 'true', 'the subject pressed');
    writers.selection.set({
        page: '@page1',
        subject: { kind: 'in-text', key: 'body 2', what: 'Image', page: 2, publication: 'p' },
    });
    await settle();
    assert.equal(
        rows()
            .map((r) => `${r.textContent} ${r.getAttribute('aria-pressed')}`)
            .join(),
        'Image · above true',
        "the chosen object's page, another page selected",
    );
    writers.publication.set({ id: 'q' });
    await settle();
    assert.ok(list.root.hidden, 'none read for the publication shown');
    list.destroy();
});

test("a row's menu shows its command in Source", async (root) => {
    const { ui, ran } = setup();
    const list = createInTextList(ui);
    root.append(list.root);
    await settle();
    const pick = list.root.querySelector<HTMLElement>('[data-test="layers.in-text-select"]')!;
    pick.focus();
    pick.dispatchEvent(new KeyboardEvent('keydown', { key: 'F10', shiftKey: true, bubbles: true }));
    const menu = document.body.lastElementChild as HTMLElement;
    assert.equal(menu.dataset.test, 'layers.in-text-menu', 'Shift+F10 opens it');
    menu.querySelector<HTMLElement>('[data-test="layers.in-text-reveal"]')!.click();
    await settle();
    await settle();
    assert.equal(
        JSON.stringify(ran),
        JSON.stringify([
            ['object.read-in-text', null],
            ['object.select-in-text', 'body 0'],
            ['selection.show-in-source', null],
        ]),
        'chooses it, then Show in Source',
    );
    list.destroy();
});
