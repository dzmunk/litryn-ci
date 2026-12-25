import { createEvents } from '../../state/events';
import { initialState, type Outcome } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import type { KitChoice } from '../kit/dropdown';
import type { UiContext } from '../shell/context';
import { createPageProperties } from './page_properties';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));
/** The page `cover`, painting `painted`, in a document that declares `artworks`, each with one text
 * frame `head`. */
const graph = (artworks: string[], painted: string[] = []) => ({
    version: 1 as const,
    outcome: 0,
    pages: [{ id: 'cover', flow: null, written: null, inherits: false }],
    flows: [],
    owners: [{ kind: 'page', id: 'cover' }, ...artworks.map((id) => ({ kind: 'artwork', id }))],
    nodes: [
        ...painted.map((id) => ({
            owner: 0,
            kind: 'instance',
            id: '',
            depth: 0,
            on: 'all',
            artwork: artworks.indexOf(id) + 1,
        })),
        ...artworks.map((_, i) => ({ owner: i + 1, kind: 'frame', id: 'head', depth: 0 })),
    ],
});

type Ran = { id: string; arg: Record<string, unknown> };
function setup(answer: () => Outcome = () => ({ kind: 'ok' })) {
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
                return answer();
            },
        },
    } as unknown as UiContext;
    writers.session.set({ document: '1', revision: '1' });
    writers.selection.set({ ...store.get().selection, page: 'cover' });
    const read = (...of: Parameters<typeof graph>) => {
        const key = { document: '1', revision: '1', publication: '1' };
        writers.model.set({ publishing: { key, graph: graph(...of) as never } });
    };
    return { ui, ran, read, events };
}
const at = <T extends HTMLElement>(root: HTMLElement, name: string, inner = '') =>
    root.querySelector<T>(`[data-test="decoration.${name}"]${inner}`)!;
const chooser = (root: HTMLElement) => at<KitChoice>(root, 'artwork', ' .kit-dropdown__trigger');
const loaded = async (root: HTMLElement) => {
    for (let i = 0; i < 100 && !at(root, 'artwork'); i++)
        await new Promise((resolve) => setTimeout(resolve, 10));
    await settle();
};

test('a document with no artwork says what one is; the first with one loads its controls', async (root) => {
    let answer: Outcome = { kind: 'ok' };
    const { ui, ran, read } = setup(() => answer);
    const page = createPageProperties(ui);
    root.append(page.root);
    read([]);
    await settle();
    assert.ok(!at(root, 'none').hidden, 'what an artwork is');
    assert.ok(!at(root, 'artwork'), 'no control of one');
    read(['band', 'mark'], ['band']);
    await loaded(root);
    assert.ok(at(root, 'none').hidden, 'the document has one now');
    assert.equal(at(root, 'current').textContent, 'Paints band before its content.', 'said');
    assert.equal(chooser(root).value, 'band', 'the first artwork chosen');
    const add = at<HTMLButtonElement>(root, 'add');
    assert.ok(!add.disabled && !at<HTMLButtonElement>(root, 'remove-last').disabled, 'offered');
    add.click();
    await settle();
    const asked = { document: '1', page: 'cover', artwork: 'band', action: 'add' };
    assert.equal(JSON.stringify(ran), JSON.stringify([{ id: 'page.decorate', arg: asked }]), 'Add');
    answer = { kind: 'refused', reason: 'No.' };
    add.click();
    await settle();
    await settle();
    assert.equal(at(root, 'error').textContent, 'No.', 'a refusal on the section’s line');
    assert.equal(add.getAttribute('aria-invalid'), 'true', 'naming the button');
    read([]);
    await settle();
    assert.ok(at(root, 'artwork').hidden && !at(root, 'none').hidden, 'no artwork again');
    page.destroy();
});

test('Page › Decorations… puts the keyboard on the artwork once its controls have come', async (root) => {
    const { ui, read, events } = setup();
    const page = createPageProperties(ui);
    root.append(page.root);
    read(['band']);
    await settle();
    events.emit('show-decorations');
    await loaded(root);
    assert.equal(root.ownerDocument.activeElement, chooser(root), 'loaded, then focused');
    root.ownerDocument.body.focus();
    chooser(root).blur();
    events.emit('show-decorations');
    await settle();
    assert.equal(root.ownerDocument.activeElement, chooser(root), 'and again at once');
    page.destroy();
});
