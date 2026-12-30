import { createEvents } from '../../state/events';
import { initialState, type Outcome, type StyleReading } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import type { expressionAt } from '../properties/shared_links';
import type { UiContext } from '../shell/context';
import { createEditStyle } from './edit_style';
import type { KitChoice } from '../kit/dropdown';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));
const composition = {
    outcome: 0,
    alignment: 1,
    direction: 1,
    composer: 'paragraph',
    hyphenation: true,
    protrusion: false,
    scoring: [10, 50],
    language: { present: true, outcome: 0, text: 'en-us', revealable: false, from: 0, to: 0 },
    wordSpacing: { min: '75%', desired: '100%', max: '150%' },
    glyphScaling: { min: '99%', desired: '100%', max: '101%' },
    letterSpacing: { min: '-0.4%', desired: '0%', max: '0.8%' },
};

type Ran = { id: string; arg: Record<string, unknown> };
function setup(style = 'Quote', answer: (ran: Ran) => Outcome = () => ({ kind: 'ok' })) {
    const { store, writers } = createStore(initialState());
    const ran: Ran[] = [];
    const ui = {
        store,
        events: createEvents(),
        commands: {
            run: async (id: string, arg?: unknown) => {
                ran.push({ id, arg: arg as Record<string, unknown> });
                if (id === 'style.close-editor') writers.workspace.set({ editingStyle: '' });
                await settle();
                return answer({ id, arg: arg as Record<string, unknown> });
            },
        },
    } as unknown as UiContext;
    writers.session.set({ document: '1', revision: '4' });
    writers.model.set({
        publishing: {
            key: { document: '1', revision: '4', publication: 'p' },
            graph: {
                styles: [
                    { id: 'Body', base: null, for: null },
                    { id: 'Quote', base: 0, for: null },
                    { id: 'house.body', base: null, for: null },
                ],
                fonts: [{ family: 'Tinos' }, { family: 'Source Serif' }, { family: 'Tinos' }],
            } as never,
        },
    });
    const read = (more: Partial<StyleReading> = {}) =>
        writers.model.set({
            style: {
                document: '1',
                revision: '4',
                style,
                state: composition as never,
                fields: {
                    align: { supplier: 3, own: true },
                    hyphenate: { supplier: 1, own: false },
                },
                written: {
                    Quote: { 'start-indent': '1cm', stroke: '(top: (paint: rust, width: 1.5pt))' },
                    Body: { leading: '14pt' },
                },
                starts: {},
                given: {},
                maths: ['STIX Two Math'],
                refused: '',
                ...more,
            },
        });
    writers.workspace.set({ editingStyle: style });
    return { ui, ran, read, writers };
}
const control = <T extends HTMLElement>(root: HTMLElement, name: string, tag = 'input') =>
    root.querySelector<T>(`[data-test="edit-style.field"][data-test-key="${name}"] ${tag}`)!;
const origin = (root: HTMLElement, field: string) =>
    root.querySelector<HTMLElement>(`[data-test="edit-style.origin"][data-test-key="${field}"]`)!;

test('Edit Style shows the style’s own values, its base’s and where each comes from', async (root) => {
    const { ui, read } = setup();
    const dialog = createEditStyle(ui);
    root.append(dialog.root);
    assert.ok(dialog.root.open, 'opens on the style');
    const state = dialog.root.querySelector('[data-test="edit-style.state"]')!;
    assert.ok((state as HTMLElement).hidden, 'no sentence while reading');
    assert.ok(control<HTMLInputElement>(dialog.root, 'leading').disabled, 'nothing before');
    read();
    await settle();
    assert.equal(dialog.root.dataset.revision, '1:4:Quote', 'the reading shown');
    assert.equal(control<HTMLInputElement>(dialog.root, 'start-indent').value, '1cm', 'own');
    assert.equal(
        origin(dialog.root, 'start-indent').dataset.tooltip,
        'Written on this style',
        'mark',
    );
    assert.equal(control<HTMLInputElement>(dialog.root, 'leading').value, '14pt', 'its base’s');
    assert.equal(origin(dialog.root, 'leading').dataset.tooltip, 'From the style Body', 'mark');
    assert.equal(origin(dialog.root, 'align').dataset.origin, 'overridden', 'composition own');
    assert.equal(origin(dialog.root, 'hyphenate').dataset.tooltip, 'From the document', 'document');
    assert.equal(
        control<KitChoice>(dialog.root, 'align', '.kit-dropdown__trigger').value,
        '1',
        'justified',
    );
    assert.equal(control<HTMLInputElement>(dialog.root, 'rule-top').value, 'rust', 'the rule');
    assert.equal(control<HTMLInputElement>(dialog.root, 'rule-top-width').value, '1.5pt', 'width');
    assert.equal(origin(dialog.root, 'rule-top').dataset.origin, 'overridden', 'in its stroke');
    assert.equal(control<HTMLInputElement>(dialog.root, 'stroke-width').value, '', 'no line');
    const chooser = dialog.root.querySelector<KitChoice>(
        '[data-test="edit-style.style"] .kit-dropdown__trigger',
    )!;
    assert.equal(
        chooser.choices.map((o) => o.value).join(','),
        '#document,Body,Quote,house.body',
        'the document, then every style',
    );
    assert.equal(chooser.value, 'Quote', 'the style shown');
    const maths = control<HTMLInputElement>(dialog.root, 'math-font').list!;
    assert.equal([...maths.options].map((o) => o.value).join(','), 'STIX Two Math', 'maths faces');
    const list = control<HTMLInputElement>(dialog.root, 'font-family').list!;
    assert.equal([...list.options].map((o) => o.value).join(','), 'Tinos,Source Serif', 'families');
    dialog.destroy();
});

test('Document has the fields of the options \\document takes, a style every one', async (root) => {
    for (const [style, hidden] of [
        ['#document', true],
        ['Quote', false],
    ] as const) {
        const { ui, read } = setup(style);
        const dialog = createEditStyle(ui);
        root.append(dialog.root);
        read();
        await settle();
        const shows = (test: string, key: string) =>
            !dialog.root.querySelector<HTMLElement>(
                `[data-test="edit-style.${test}"][data-test-key="${key}"]`,
            )!.hidden;
        for (const own of ['indent-after', 'first-line-style', 'fill', 'inset', 'box-width'])
            assert.equal(shows('field', own), !hidden, `${style}: ${own}`);
        for (const own of ['First line', 'Paragraph rules and box'])
            assert.equal(shows('section', own), !hidden, `${style}: ${own}`);
        for (const inherited of ['font-size', 'leading', 'word-spacing.min', 'keep-with-next'])
            assert.ok(shows('field', inherited), `${style}: ${inherited}`);
        assert.ok(shows('section', 'Keeps and breaks'), `${style}: its other keeps`);
        dialog.destroy();
    }
});

test('a field and Reset run their commands; a refusal shows under the field', async (root) => {
    const { ui, ran, read } = setup('Quote', (call) =>
        call.arg.field === 'leading' ? { kind: 'refused', reason: 'No.' } : { kind: 'ok' },
    );
    const dialog = createEditStyle(ui);
    root.append(dialog.root);
    read();
    await settle();
    const leading = control<HTMLInputElement>(dialog.root, 'leading');
    leading.value = '12';
    leading.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter' }));
    const align = control<KitChoice>(dialog.root, 'align', '.kit-dropdown__trigger');
    align.value = '0';
    align.dispatchEvent(new Event('change'));
    origin(dialog.root, 'start-indent').click();
    dialog.root.ownerDocument
        .querySelector<HTMLButtonElement>('[data-test="edit-style.reset"]')!
        .click();
    for (let i = 0; i < 5; i++) await settle();
    assert.equal(
        JSON.stringify(
            ran.map((r) => [r.id, r.arg.style, r.arg.field, r.arg.value ?? null]).sort(),
        ),
        JSON.stringify([
            ['style.reset', 'Quote', 'start-indent', null],
            ['style.set', 'Quote', 'align', '0'],
            ['style.set', 'Quote', 'leading', '12'],
        ]),
        'each commits its command for the style shown',
    );
    const lines = [...dialog.root.querySelectorAll<HTMLElement>('[data-test="edit-style.error"]')];
    const line = lines.find((l) => l.textContent)!;
    assert.equal(line.textContent, 'No.', 'the refusal');
    assert.equal(line.dataset.testKey, 'leading', 'keyed by the field');
    dialog.destroy();
});

test('after a change the fields stay open on the last reading, and one committed before the next is written', async (root) => {
    const { ui, ran, read, writers } = setup();
    const dialog = createEditStyle(ui);
    root.append(dialog.root);
    read();
    await settle();
    const commit = (name: string, value: string) => {
        const field = control<HTMLInputElement>(dialog.root, name);
        field.focus();
        field.value = value;
        field.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter' }));
    };
    commit('leading', '12pt');
    // The change lands: the style is not yet read at its revision.
    writers.session.set({ revision: '5' });
    await settle();
    const indent = control<HTMLInputElement>(dialog.root, 'start-indent');
    assert.ok(!indent.disabled && indent.value === '1cm', 'another field, open on its value');
    commit('start-indent', '2cm');
    // The same field again.
    commit('start-indent', '3cm');
    for (let i = 0; i < 8; i++) await settle();
    assert.equal(
        JSON.stringify(ran.map((r) => [r.id, r.arg.style, r.arg.field, r.arg.value])),
        JSON.stringify([
            ['style.set', 'Quote', 'leading', '12pt'],
            ['style.set', 'Quote', 'start-indent', '2cm'],
            ['style.set', 'Quote', 'start-indent', '3cm'],
        ]),
        'each committed value written',
    );
    assert.equal(indent.value, '3cm', 'as typed until it is read');
    dialog.destroy();
});

/** Edit Style on Quote, which writes `space-after: gap * 2` at byte 200 (UTF-16 80 to 87), its
 * base Body `leading: lead`, each a shared value's reader. */
function linked(root: HTMLElement) {
    const { ui, ran, read, writers } = setup();
    const dialog = createEditStyle(ui);
    root.append(dialog.root);
    writers.model.set({
        publishing: {
            key: { document: '1', revision: '4', publication: 'p' },
            graph: {
                styles: [
                    { id: 'Body', base: null, for: null },
                    { id: 'Quote', base: 0, for: null },
                ],
                fonts: [],
                values: [{ id: 'lead' }, { id: 'gap' }],
            } as never,
        },
    });
    read({
        written: { Quote: { 'space-after': 'gap * 2' }, Body: { leading: 'lead' } },
        starts: { Quote: { 'space-after': 200 }, Body: { leading: 120 } },
        given: {
            200: { value: '12pt', from: 80, to: 87 },
            120: { value: '15pt', from: 50, to: 54 },
        },
    });
    return { dialog, ran };
}

test('a field written as an expression has the link Properties has: its value, then what a commit changes', async (root) => {
    const { dialog, ran } = linked(root);
    await settle();
    const link = (name: string) =>
        dialog.root.querySelector<HTMLElement>(
            `[data-test="properties.link"][data-test-key="${name}"]`,
        )!;
    assert.equal(link('leading').dataset.tooltip, 'Reads the shared value lead', 'its base’s');
    assert.equal(link('space-after').dataset.tooltip, 'Reads the shared value gap', 'own');
    assert.ok(link('start-indent').hidden, 'a literal has none');
    const space = control<HTMLInputElement>(dialog.root, 'space-after');
    assert.equal(space.value, '12pt', 'the value it gives');
    const body = dialog.root.ownerDocument.body;
    const menu = (test: string) =>
        body.querySelector<HTMLButtonElement>(`[data-test="properties.${test}"]`)!;
    link('space-after').click();
    await settle();
    assert.ok(menu('link-replace').textContent?.includes('(12pt)'), 'names the value');
    menu('link-replace').click();
    await settle();
    space.value = '10pt';
    space.dispatchEvent(new Event('change'));
    await settle();
    assert.equal(space.value, '12pt', 'shows its value while asking');
    assert.ok(menu('link-all').disabled, 'computed from the value');
    menu('link-fixed').click();
    await settle();
    const leading = control<HTMLInputElement>(dialog.root, 'leading');
    leading.value = '16pt';
    leading.dispatchEvent(new Event('change'));
    await settle();
    menu('link-all').click();
    await settle();
    assert.equal(
        JSON.stringify(ran.map((r) => [r.id, r.arg])),
        JSON.stringify([
            ['value.fix', { document: '1' }],
            ['style.set', { style: 'Quote', field: 'space-after', document: '1', value: '10pt' }],
            ['value.set', { document: '1', value: 'lead', expression: '16pt' }],
        ]),
        'Replace with Fixed Value, a fixed value on this style, and the value for all readers',
    );
    const at = ran[0]!.arg.at as ReturnType<typeof expressionAt>;
    assert.equal((await at('4'))?.start, 200, 'where this style writes it');
    dialog.destroy();
});

test('a library’s style is shown read-only; closing clears the style', async (root) => {
    const { ui, ran, read, writers } = setup('house.body');
    const dialog = createEditStyle(ui);
    root.append(dialog.root);
    const written = { 'house.body': {} };
    read({ written });
    await settle();
    const tracking = () => origin(dialog.root, 'tracking').dataset.origin;
    assert.equal(tracking(), 'default', 'absent from the library');
    const graph = ui.store.get().model.publishing!;
    writers.model.set({ publishing: { ...graph, key: { ...graph.key, libraryGeneration: 1 } } });
    read({ written, external: { 'house.body': ['tracking'] }, libraryGeneration: 1 });
    await settle();
    assert.equal(tracking(), 'overridden', 'added in a library edit');
    assert.ok(control<HTMLInputElement>(dialog.root, 'leading').disabled, 'read-only');
    const state = dialog.root.querySelector('[data-test="edit-style.state"]')!;
    assert.ok(/library house/.test(state.textContent!), 'says why');
    dialog.root.querySelector<HTMLButtonElement>('[data-test="edit-style.close"]')!.click();
    // The dialog's close event is a task of its own.
    for (let i = 0; i < 5 && !ran.some((r) => r.id === 'style.close-editor'); i++)
        await new Promise((resolve) => setTimeout(resolve, 20));
    assert.ok(
        ran.some((r) => r.id === 'style.close-editor'),
        'closes',
    );
    assert.ok(!dialog.root.open, 'closed');
    writers.workspace.set({ editingStyle: 'Body' });
    await settle();
    assert.ok(dialog.root.open, 'opens again on another style');
    dialog.destroy();
});

test('reopened on another style before the last one’s reading arrives, it shows that style', async (root) => {
    const { ui, read, writers } = setup('Quote');
    const dialog = createEditStyle(ui);
    root.append(dialog.root);
    read();
    await settle();
    const chooser = dialog.root.querySelector<KitChoice>(
        '[data-test="edit-style.style"] .kit-dropdown__trigger',
    )!;
    assert.equal(chooser.value, 'Quote', 'the style shown');
    // An edit lands: the style is read again at its revision, and the dialog closes first.
    writers.session.set({ document: '1', revision: '5' });
    writers.workspace.set({ editingStyle: '' });
    await settle();
    writers.workspace.set({ editingStyle: 'Body' });
    await settle();
    assert.ok(dialog.root.open, 'open');
    assert.equal(chooser.value, 'Body', 'the style chosen, before its reading');
    assert.equal((dialog.root as HTMLElement).dataset.revision, '', 'nothing read for it yet');
    dialog.destroy();
});

test('the inset shows by side: each side from its nearest writer, written alone', async (root) => {
    const { ui, ran, read } = setup();
    const dialog = createEditStyle(ui);
    root.append(dialog.root);
    read({ written: { Quote: { inset: '(top: 2pt)' }, Body: { inset: '6pt' } } });
    await settle();
    const field = (name: string) =>
        dialog.root.querySelector<HTMLElement>(
            `[data-test="edit-style.field"][data-test-key="${name}"]`,
        )!;
    const side = dialog.root.querySelector<HTMLButtonElement>(
        '[data-test="edit-style.inset-side"]',
    )!;
    assert.ok(!field('inset').hidden && field('inset-top').hidden, 'All shows the inset whole');
    assert.ok(field('inset').contains(side), 'the choice beside it');
    side.value = 'inset-top';
    side.dispatchEvent(new Event('change'));
    assert.ok(field('inset').hidden && !field('inset-top').hidden, 'Top shows the top side');
    assert.ok(field('inset-top').contains(side), 'the choice moves with it');
    assert.equal(control<HTMLInputElement>(dialog.root, 'inset-top').value, '2pt', 'its own side');
    assert.equal(origin(dialog.root, 'inset-top').dataset.origin, 'overridden', 'this style');
    assert.equal(control<HTMLInputElement>(dialog.root, 'inset-left').value, '6pt', 'its base’s');
    assert.equal(origin(dialog.root, 'inset-left').dataset.tooltip, 'From the style Body', 'Body');
    // A reading again keeps the side chosen.
    read({ written: { Quote: { inset: '(top: 3pt)' }, Body: { inset: '6pt' } } });
    await settle();
    assert.ok(field('inset').hidden && !field('inset-top').hidden, 'Top stays chosen');
    side.value = 'inset-left';
    side.dispatchEvent(new Event('change'));
    const left = control<HTMLInputElement>(dialog.root, 'inset-left');
    left.value = '1';
    left.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter' }));
    for (let i = 0; i < 3; i++) await settle();
    assert.equal(
        JSON.stringify(ran.map((r) => [r.id, r.arg.field, r.arg.value])),
        JSON.stringify([['style.set', 'inset-left', '1']]),
        'the side written alone',
    );
    dialog.destroy();
});
