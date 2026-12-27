import { createEvents } from '../../state/events';
import { initialState, type ObjectSubject } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import { make } from '../kit/dom';
import { textField } from '../kit/field';
import { panelSection } from '../kit/section';
import type { UiContext } from '../shell/context';
import { createPropertiesFrame, lazyComponent } from './properties_frame';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));
const page = (id: string) => ({ id, flow: null, numbering: null, start: null });

function setup() {
    const { store, writers } = createStore(initialState());
    const ran: { id: string; arg: unknown }[] = [];
    const ui = {
        store,
        events: createEvents(),
        commands: {
            run: async (id: string, arg?: unknown) => {
                ran.push({ id, arg });
                if (id === 'properties.section') {
                    const { key, open, opens } = arg as {
                        key: string;
                        open: boolean;
                        opens: boolean;
                    };
                    const others = store.get().workspace.toggled.filter((k) => k !== key);
                    writers.workspace.set({ toggled: open === opens ? others : [...others, key] });
                }
                return { kind: 'ok' };
            },
        },
    } as unknown as UiContext;
    writers.session.set({ document: '1', revision: '1' });
    const graph = { version: 1, outcome: 0, pages: [page('cover'), page('back')], flows: [] };
    const key = { document: '1', revision: '1', publication: '1' };
    writers.model.set({ publishing: { key, graph: graph as never } });
    return { ui, ran, writers, store };
}

/** A component of two sections: Document (Title, Author) and Composition (Alignment). */
function sections() {
    const root = make('div');
    const document = panelSection({ title: 'Document' });
    document.body.append(
        textField({ label: 'Title' }).element,
        textField({ label: 'Author' }).element,
    );
    const composition = panelSection({ title: 'Composition' });
    composition.body.append(textField({ label: 'Alignment' }).element);
    root.append(document, composition);
    return { root, document, composition, destroy() {} };
}

test('the header names the subject’s kind and where it is', async (root) => {
    const { ui, writers, store } = setup();
    const page = sections();
    const frame = createPropertiesFrame(ui, [{ scopes: ['page'], component: page }]);
    root.append(frame.header, frame.root);
    const kind = frame.header.querySelector('[data-test="properties.title"]')!;
    const where = frame.header.querySelector('[data-test="properties.summary"]')!;
    writers.selection.set({ ...store.get().selection, page: 'back' });
    await settle();
    assert.equal(kind.textContent, 'Page', 'nothing selected');
    assert.equal(where.textContent, 'page 2 of 2', 'the page chosen');
    assert.ok(!page.root.hidden, 'the page’s sections show');
    const image: ObjectSubject = {
        kind: 'object',
        key: 'photo',
        what: 'Image',
        page: 1,
        publication: '1',
    };
    writers.selection.set({ ...store.get().selection, subject: image });
    await settle();
    assert.equal(kind.textContent, 'Image', 'an object');
    assert.equal(where.textContent, 'page 1', 'its page');
    assert.ok(page.root.hidden, 'the page’s sections do not apply to an object');
    writers.selection.set({ ...store.get().selection, subject: { kind: 'text', page: true } });
    await settle();
    assert.equal(kind.textContent, 'Text', 'text');
    frame.destroy();
});

test('Find a property shows the rows and sections that answer it', async (root) => {
    const { ui } = setup();
    const page = sections();
    const frame = createPropertiesFrame(ui, [{ scopes: ['page'], component: page }]);
    root.append(frame.header, frame.root);
    const find = frame.header.querySelector<HTMLInputElement>('[data-test="properties.find"]')!;
    const shown = (e: Element) => getComputedStyle(e).display !== 'none';
    const [title, author] = [...page.document.body.children];
    find.value = 'auth';
    find.dispatchEvent(new Event('input'));
    assert.ok(shown(author!), 'a row whose label answers');
    assert.ok(!shown(title!), 'a row whose label does not');
    assert.ok(!shown(page.composition), 'a section with nothing that answers');
    find.value = 'compo';
    find.dispatchEvent(new Event('input'));
    assert.ok(shown(page.composition), 'a section whose title answers shows whole');
    assert.ok(!shown(page.document), 'the other section');
    find.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape' }));
    assert.equal(find.value, '', 'Escape clears Find');
    assert.ok(shown(title!) && shown(page.document), 'everything shows again');
    frame.destroy();
});

test('a section’s open state is remembered for its kind of subject', async (root) => {
    const { ui, ran } = setup();
    const page = sections();
    const frame = createPropertiesFrame(ui, [{ scopes: ['page'], component: page }]);
    root.append(frame.header, frame.root);
    page.composition.querySelector('button')!.click();
    await settle();
    assert.equal(
        JSON.stringify(ran.at(-1)),
        JSON.stringify({
            id: 'properties.section',
            arg: { key: 'Page:Composition', open: false, opens: true },
        }),
        'closing a section is remembered',
    );
    page.composition.expanded = true;
    const find = frame.header.querySelector<HTMLInputElement>('[data-test="properties.find"]')!;
    find.value = 'title';
    find.dispatchEvent(new Event('input'));
    find.value = '';
    find.dispatchEvent(new Event('input'));
    assert.ok(!page.composition.expanded, 'clearing Find restores the remembered state');
    assert.ok(page.document.expanded, 'the others stay open');
    frame.destroy();
});

test('a lazy component loads when its scope is first shown, then its sections open as left', async (root) => {
    const { ui, writers, store } = setup();
    let loads = 0;
    const text = sections();
    const lazy = lazyComponent(async () => {
        loads++;
        return text;
    });
    const frame = createPropertiesFrame(ui, [
        { scopes: ['page'], component: sections() },
        { scopes: ['text'], component: lazy },
    ]);
    root.append(frame.header, frame.root);
    await settle();
    assert.equal(loads, 0, 'not loaded while its scope is hidden');
    writers.selection.set({ ...store.get().selection, subject: { kind: 'text', page: true } });
    for (let i = 0; i < 3; i++) await settle();
    assert.equal(loads, 1, 'loaded when shown');
    assert.ok(lazy.root.contains(text.root), 'stands in the frame');
    assert.ok(text.document.expanded, 'its sections open as remembered');
    writers.selection.set({ ...store.get().selection, subject: { kind: 'nothing' } });
    writers.selection.set({ ...store.get().selection, subject: { kind: 'text', page: true } });
    for (let i = 0; i < 3; i++) await settle();
    assert.equal(loads, 1, 'loaded once');
    frame.destroy();
});

test('a lazy component loads once the shell shows, not for a subject the start passes by', async (root) => {
    let loads = 0;
    const part = () =>
        lazyComponent(async () => {
            loads++;
            return { root: make('div', '', 'loaded'), destroy() {} };
        });
    const [passed, first] = [part(), part()];
    root.append(passed.root, first.root);
    const shell = document.documentElement;
    try {
        shell.dataset.starting = '';
        passed.root.hidden = false;
        await settle();
        passed.root.hidden = true;
        first.root.hidden = false;
        await settle();
        assert.equal(loads, 0, 'nothing loads before the shell shows');
    } finally {
        delete shell.dataset.starting;
    }
    await settle();
    assert.equal(loads, 1, 'then what it shows');
    assert.equal(first.root.textContent, 'loaded', 'and that stands');
});

test('a lazy component whose part could not load loads it the next time it shows', async (root) => {
    let tries = 0;
    const lazy = lazyComponent(async () => {
        if (++tries === 1) throw Error('connection dropped');
        return { root: make('div', '', 'loaded'), destroy() {} };
    });
    root.append(lazy.root);
    const show = async (shown: boolean) => {
        lazy.root.hidden = !shown;
        await settle();
    };
    await show(true);
    assert.equal(tries, 1, 'loaded once shown');
    assert.equal(lazy.root.textContent, '', 'nothing stands of a part that could not load');
    await show(false);
    await show(true);
    assert.equal(tries, 2, 'loaded again the next time it shows');
    assert.equal(lazy.root.textContent, 'loaded', 'and stands');
    await show(false);
    await show(true);
    assert.equal(tries, 2, 'and once it has loaded, never again');
});
