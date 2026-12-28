// Properties for text's component tests: a store, a recording command runner, a page caret and a
// paragraph reading to show.
import { createEvents } from '../state/events';
import { initialState, type Outcome, type ParagraphReading } from '../state/slices';
import { createStore } from '../state/store';
import type { UiContext } from '../ui/shell/context';
import type { CountedReading } from '../protocol';
import { assert } from './browser_harness';

export const settle = () => new Promise((resolve) => setTimeout(resolve, 0));
export const settings = {
    paragraphs: 1,
    outcome: 0,
    style: 1,
    styleMixed: false,
    alignment: 1,
    direction: 0,
    hyphenation: true,
    protrusion: false,
    scoring: [10, 50],
    language: { present: true, outcome: 0, text: 'en-us', revealable: false, from: 0, to: 0 },
    wordSpacing: { min: '75%', desired: '100%', max: '150%' },
    glyphScaling: { min: '99%', desired: '100%', max: '101%' },
    letterSpacing: { min: '-0.4%', desired: '0%', max: '0.8%' },
};
export const supplier = (n: number, mixed = false) => ({
    supplier: n,
    mixed,
    mixedSupplier: false,
});
/** The document's styles, one of them with a property in its source, and a library's. */
const styles = [
    { id: 'Body' },
    { id: '#2' },
    { id: 'Quote', written: { 'font-weight': { start: 12 } } },
    { id: 'house.callout' },
];

/** Paragraphs that are of no kind and can be made none. */
const NO_KINDS: ParagraphReading['kinds'] = {
    now: [],
    can: [],
    level: 0,
    problem: 0,
    named: false,
};

/** What the document and its pages are when they are read. */
const READ = { document: '1', revision: '4', publication: 'p' };

type Ran = { id: string; arg: Record<string, unknown> };
export function setup(answer: (ran: Ran) => Outcome = () => ({ kind: 'ok' })) {
    const { store, writers } = createStore(initialState());
    const ran: Ran[] = [];
    const ui = {
        store,
        events: createEvents(),
        commands: {
            run: async (id: string, arg?: unknown) => {
                const call = { id, arg: arg as Record<string, unknown> };
                ran.push(call);
                await settle();
                return answer(call);
            },
        },
    } as unknown as UiContext;
    const caret = () =>
        writers.selection.set({ ...store.get().selection, subject: { kind: 'text', page: true } });
    const read = (
        state: object = settings,
        fields: object = {},
        own: (readonly [string, string])[] = [['hyphenate', 'false']],
        list: (readonly [string, string])[] | null = null,
        counted: CountedReading | null = null,
        given: ParagraphReading['given'] = {},
        effective: ParagraphReading['effective'] = {},
        text: ParagraphReading['text'] = null,
        kinds: ParagraphReading['kinds'] = NO_KINDS,
    ) => {
        writers.session.set({ document: '1', revision: '4' });
        writers.publication.set({ id: 'p', generation: '1', revision: '4', current: true });
        writers.model.set({
            publishing: {
                key: READ,
                graph: { styles, fonts: [] } as never,
            },
            paragraph: {
                ...READ,
                target: ['t'],
                place: ['t'],
                state: state as never,
                fields: { align: supplier(3), hyphenate: supplier(4), ...fields },
                scopes: [{ own: true, cell: false, after: true, style: 'Body', fields: own }],
                indents: 2,
                list,
                kinds,
                link: null,
                table: null,
                counted,
                effective,
                differ: [],
                caret: null,
                text,
                given,
                refused: '',
            },
        });
    };
    return { ui, ran, caret, read, writers };
}
export const hooked = <T extends HTMLElement>(
    root: HTMLElement,
    hook: string,
    tag = '.kit-dropdown__trigger',
) => root.querySelector<T>(`[data-test="${hook}"] ${tag}`)!;
export const origin = (root: HTMLElement, field: string) =>
    root.querySelector<HTMLElement>(`[data-test="properties.origin"][data-test-key="${field}"]`)!;

/** The menu reads the paragraph as it opens. Every chosen item closes it again. */
export function styleActions(root: HTMLElement) {
    const trigger = root.querySelector<HTMLButtonElement>('[data-test="style-bar.menu"]')!;
    const item = (hook: string) => {
        if (trigger.getAttribute('aria-expanded') !== 'true') trigger.click();
        assert.equal(trigger.getAttribute('aria-expanded'), 'true', 'the style menu is open');
        return root.querySelector<HTMLButtonElement>(`[data-test="${hook}"]`)!;
    };
    return { item, close: () => trigger.click() };
}
