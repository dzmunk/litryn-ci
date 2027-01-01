import { createEvents } from '../../state/events';
import { initialState, type Outcome } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import { whyAt } from '../kit/barred';
import type { UiContext } from '../shell/context';
import { createDocumentProperties } from './document_properties';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));
const graph = (title: string) => ({
    version: 1 as const,
    outcome: 0,
    origin: { start: 0, length: 0 },
    identity: {
        title,
        author: 'A. Writer',
        description: '',
        keywords: 'river',
        cmykProfile: '',
        exceptions: [{ language: 'en-us', words: ['harbour-master', 'light-house'] }],
    },
    documentLayers: [],
    baselineGrid: {
        increment: { numerator: '1', denominator: '6' },
        start: { numerator: '0', denominator: '1' },
    },
});

function setup(answer: (arg: { field: string; value: string }) => Outcome) {
    const { store, writers } = createStore(initialState());
    const ran: { field: string; value: string }[] = [];
    const ui = {
        store,
        events: createEvents(),
        commands: {
            run: async (_id: string, arg?: unknown) => {
                ran.push(arg as { field: string; value: string });
                await settle();
                return answer(arg as { field: string; value: string });
            },
        },
    } as unknown as UiContext;
    const key = { document: '1', revision: '1', publication: '1' };
    const read = (title: string) => {
        writers.session.set({ document: '1', revision: '1' });
        writers.model.set({ publishing: { key, graph: graph(title) as never } });
    };
    // A reading of the same document that gives none (its graph refused).
    const unread = () =>
        writers.model.set({ publishing: { key, graph: { ...graph(''), outcome: 1 } as never } });
    return { ui, ran, read, unread };
}

test('Properties shows the document and commits each field once, in order', async (root) => {
    const { ui, ran, read } = setup(() => ({ kind: 'ok' }));
    const properties = createDocumentProperties(ui);
    root.append(properties.root);
    const field = (name: string) =>
        properties.root.querySelector<HTMLInputElement>(`[data-test="${name}"] input`)!;
    await settle();
    assert.ok(field('identity.title').disabled, 'no document: the fields wait');
    assert.ok(whyAt(field('identity.title')), 'and say for what');
    read('Lower Reach');
    await settle();
    assert.equal(field('identity.title').value, 'Lower Reach', 'the title read');
    assert.equal(field('baseline-grid.increment').value, '12', 'the grid in points');
    assert.equal(field('baseline-grid.start').value, '', 'a zero start reads empty');
    const title = field('identity.title');
    title.focus();
    title.value = 'Upper Reach';
    title.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter' }));
    title.dispatchEvent(new Event('change'));
    const keywords = field('identity.keywords');
    keywords.value = 'river, survey';
    keywords.dispatchEvent(new Event('change'));
    await settle();
    await settle();
    assert.equal(ran.length, 2, 'Enter and leaving the field commit once');
    assert.equal(ran[0].field, 'title', 'the title first');
    assert.equal(ran[1].value, 'river, survey', 'then the keywords as typed');
    title.focus();
    title.value = 'Typing';
    read('Lower Reach');
    await settle();
    assert.equal(title.value, 'Typing', 'a field being edited keeps what is typed');
    properties.destroy();
});

test('a refusal shows under the field that failed', async (root) => {
    const { ui, read } = setup(() => ({ kind: 'refused', reason: 'Too long.' }));
    const properties = createDocumentProperties(ui);
    root.append(properties.root);
    read('Lower Reach');
    await settle();
    const author = properties.root.querySelector<HTMLElement>('[data-test="identity.author"]')!;
    const input = author.querySelector('input')!;
    input.value = 'Someone';
    input.dispatchEvent(new Event('change'));
    await settle();
    await settle();
    const error = properties.root.querySelector<HTMLElement>('[data-test="identity.error"]')!;
    assert.equal(error.textContent, 'Too long.', 'the reason');
    assert.equal(author.nextElementSibling, error, 'under the author');
    assert.equal(input.getAttribute('aria-invalid'), 'true', 'the field is marked');
    properties.destroy();
});

test('each language listed has a field of its words, and Add language gives one more', async (root) => {
    const { ui, ran, read } = setup(() => ({ kind: 'ok' }));
    const properties = createDocumentProperties(ui);
    root.append(properties.root);
    read('Lower Reach');
    await settle();
    const words = (language: string) =>
        properties.root.querySelector<HTMLInputElement>(
            `[data-test="exceptions.words"][data-test-key="${language}"] input`,
        );
    assert.equal(words('en-us')?.value, 'harbour-master, light-house', 'the words as written');
    words('en-us')!.value = 'harbour-master';
    words('en-us')!.dispatchEvent(new Event('change'));
    await settle();
    await settle();
    assert.equal(
        JSON.stringify(ran.at(-1)),
        JSON.stringify({ language: 'en-us', words: 'harbour-master' }),
        'its list',
    );
    const add = properties.root.querySelector<HTMLInputElement>(
        '[data-test="exceptions.language"] input',
    )!;
    add.value = 'de';
    add.dispatchEvent(new Event('change'));
    await settle();
    assert.equal(document.activeElement, words('de'), 'the new language takes the focus');
    assert.equal(add.value, '', 'Add language empties');
    add.value = 'not a tag';
    add.dispatchEvent(new Event('change'));
    await settle();
    const error = properties.root.querySelector<HTMLElement>('[data-test="exceptions.error"]')!;
    assert.ok(!error.hidden && !words('not a tag'), 'a tag that is no name is refused');
    properties.destroy();
});

test('the sections fit a narrow panel: nothing scrolls sideways', async (root) => {
    const { ui, read } = setup(() => ({ kind: 'ok' }));
    const properties = createDocumentProperties(ui);
    const panel = document.createElement('div');
    panel.style.width = '250px';
    panel.style.overflow = 'auto';
    panel.append(properties.root);
    root.append(panel);
    read('A title long enough to fill the field and more');
    await settle();
    assert.ok(
        panel.scrollWidth <= panel.clientWidth,
        `${panel.scrollWidth} ≤ ${panel.clientWidth}`,
    );
    properties.destroy();
});

test('a field being typed in keeps its node, focus and text while the reading goes and comes back', async (root) => {
    const { ui, read, unread } = setup(() => ({ kind: 'ok' }));
    const properties = createDocumentProperties(ui);
    root.append(properties.root);
    const input = (selector: string) => properties.root.querySelector<HTMLInputElement>(selector)!;
    read('Lower Reach');
    await settle();
    for (const [name, selector] of [
        ['title', '[data-test="identity.title"] input'],
        ['exceptions', '[data-test="exceptions.words"][data-test-key="en-us"] input'],
    ] as const) {
        const node = input(selector);
        node.focus();
        node.value = 'Upper';
        node.dispatchEvent(new Event('input', { bubbles: true }));
        unread();
        await settle();
        assert.equal(input(selector), node, `${name}: the same node`);
        assert.equal(document.activeElement, node, `${name}: still focused`);
        assert.ok(!node.disabled, `${name}: never disabled under the person`);
        assert.equal(node.value, 'Upper', `${name}: the text typed stays`);
        read('Lower Reach');
        await settle();
        assert.equal(input(selector), node, `${name}: the same node when the reading is back`);
        assert.equal(document.activeElement, node, `${name}: still focused when it is back`);
        assert.equal(node.value, 'Upper', `${name}: still the text typed`);
        node.blur();
        unread();
        await settle();
        assert.ok(input(selector).disabled, `${name}: left, it waits for a reading`);
        read('Lower Reach');
        await settle();
    }
    properties.destroy();
});
