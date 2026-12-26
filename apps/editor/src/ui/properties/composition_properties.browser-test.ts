import { createEvents } from '../../state/events';
import { initialState, type Outcome } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import { choose } from '../../testing/choose';
import type { UiContext } from '../shell/context';
import { createCompositionProperties } from './composition_properties';
import type { KitChoice } from '../kit/dropdown';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));
const settings = {
    capabilities: 3,
    outcome: 0,
    alignment: 1,
    composer: 'line',
    hyphenation: false,
    protrusion: true,
    scoring: [10, 50],
    language: { present: true, outcome: 0, text: 'en-us', revealable: false, from: 0, to: 0 },
    wordSpacing: { min: '75%', desired: '100%', max: '150%' },
    glyphScaling: { min: '99%', desired: '100%', max: '101%' },
    letterSpacing: { min: '-0.4%', desired: '0%', max: '0.8%' },
};

type Ran = { id: string; arg: Record<string, unknown> };
function setup(answer: (ran: Ran) => Outcome | Promise<Outcome> = () => ({ kind: 'ok' })) {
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
    const read = (revision: string, state: unknown = settings, refused = '') => {
        writers.session.set({ document: '1', revision });
        writers.model.set({
            composition: { document: '1', revision, state: state as never, refused },
        });
    };
    return { ui, ran, read, writers };
}
const control = <T extends HTMLElement>(root: HTMLElement, hook: string, tag = 'input') =>
    root.querySelector<T>(`[data-test="${hook}"] ${tag}`)!;
/** A choice, and a number typed. */
const fieldsOf = (root: HTMLElement) => ({
    align: control<KitChoice>(root, 'typography.alignment', '.kit-dropdown__trigger'),
    max: root.querySelector<HTMLInputElement>('[aria-label="Word spacing max (%)"]')!,
});

test('the fields show the settings read at the current revision', async (root) => {
    const { ui, read } = setup();
    const section = createCompositionProperties(ui);
    root.append(section.root);
    const form = section.root.querySelector<HTMLElement>('[data-test="composition.form"]')!;
    const align = control<KitChoice>(form, 'typography.alignment', '.kit-dropdown__trigger');
    assert.ok(align.disabled, 'nothing to edit before a reading');
    read('4');
    await settle();
    assert.equal(form.dataset.revision, '1:4', 'the revision shown');
    assert.equal(align.value, '1', 'justified');
    const composer = control<KitChoice>(form, 'typography.composer', '.kit-dropdown__trigger');
    assert.equal(composer.value, '1', 'line composer');
    assert.ok(!composer.disabled, 'can choose either composer');
    assert.equal(control<HTMLInputElement>(form, 'typography.language').value, 'en-us', 'language');
    const max = form.querySelector<HTMLInputElement>('[aria-label="Word spacing max (%)"]')!;
    assert.equal(max.value, '150', 'a range part in percent');
    const desired = form.querySelector('[data-test="typography.glyph-scaling-desired"]')!;
    assert.equal(desired.textContent, '100%', 'desired glyph scaling is shown');
    const hyphenation = control<KitChoice>(
        form,
        'typography.hyphenation',
        '.kit-dropdown__trigger',
    );
    assert.ok(hyphenation.choices[1]!.disabled, 'Auto is unavailable in this engine');
    section.destroy();
});

test('a field commits once with its document; a refusal stays under it through readings', async (root) => {
    const { ui, ran, read } = setup((call) =>
        call.arg.field === 'word-spacing.max' ? { kind: 'refused', reason: 'No.' } : { kind: 'ok' },
    );
    const section = createCompositionProperties(ui);
    root.append(section.root);
    read('4');
    await settle();
    const max = section.root.querySelector<HTMLInputElement>(
        '[aria-label="Word spacing max (%)"]',
    )!;
    max.value = '160';
    max.dispatchEvent(new Event('change'));
    await settle();
    await settle();
    assert.equal(
        JSON.stringify(ran.map((r) => r.arg)),
        JSON.stringify([{ field: 'word-spacing.max', value: '160', document: '1' }]),
        'one command with the value and document',
    );
    const line = section.root.querySelector<HTMLElement>('[data-test="typography.setting-error"]')!;
    assert.equal(line.textContent, 'No.', 'the reason');
    assert.equal(line.dataset.testKey, 'word-spacing.max', 'it names its field');
    assert.equal(max.getAttribute('aria-invalid'), 'true', 'the field is marked');
    read('5');
    await settle();
    assert.equal(line.textContent, 'No.', 'a new reading never erases a refusal');
    section.destroy();
});

test('a starting set runs as one command; a refused reading says why', async (root) => {
    const { ui, ran, read, writers } = setup((call) =>
        call.id === 'composition.preset'
            ? { kind: 'refused', reason: 'Edit it in Source.' }
            : { kind: 'ok' },
    );
    const section = createCompositionProperties(ui);
    root.append(section.root);
    read('4');
    await settle();
    section.root.querySelector<HTMLButtonElement>('[data-test="typography.preset-book"]')!.click();
    await settle();
    await settle();
    assert.equal(
        JSON.stringify(ran.at(-1)),
        JSON.stringify({ id: 'composition.preset', arg: { preset: 1, document: '1' } }),
        'Book',
    );
    const action = section.root.querySelector('[data-test="typography.action-error"]')!;
    assert.equal(action.textContent, 'Edit it in Source.', 'its refusal');
    writers.session.set({ document: '2' });
    await settle();
    assert.equal(action.textContent, '', 'another document clears it');
    read('6', null, 'The composition settings could not be read.');
    await settle();
    const error = section.root.querySelector('[data-test="typography.error"]')!;
    assert.equal(error.textContent, 'The composition settings could not be read.', 'why');
    assert.ok(
        control<KitChoice>(section.root, 'typography.alignment', '.kit-dropdown__trigger').disabled,
        'nothing to edit',
    );
    section.destroy();
});

test('while the next reading is on its way every field keeps its value and commits', async (root) => {
    const { ui, ran, read, writers } = setup();
    const section = createCompositionProperties(ui);
    root.append(section.root);
    read('4');
    await settle();
    const form = section.root.querySelector<HTMLElement>('[data-test="composition.form"]')!;
    const { align, max } = fieldsOf(section.root);
    // An edit lands: the composition is not yet read at its revision.
    writers.session.set({ revision: '5' });
    await settle();
    const controls = [
        ...form.querySelectorAll<HTMLButtonElement | HTMLInputElement>(
            '.kit-field input, .kit-dropdown__trigger',
        ),
    ];
    assert.ok(controls.length > 10 && controls.every((c) => !c.disabled), 'in use');
    assert.equal(
        JSON.stringify([form.dataset.revision, align.value, max.value]),
        JSON.stringify(['1:4', '1', '150']),
        'as last read',
    );
    max.focus();
    max.value = '140';
    max.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter' }));
    choose(align, '0');
    section.root.querySelector<HTMLButtonElement>('[data-test="typography.preset-book"]')!.click();
    for (let i = 0; i < 4; i++) await settle();
    const set = (field: string, value: string) => ({
        id: 'composition.set',
        arg: { field, value, document: '1' },
    });
    assert.equal(
        JSON.stringify(ran.sort((a, b) => a.id.localeCompare(b.id))),
        JSON.stringify([
            { id: 'composition.preset', arg: { preset: 1, document: '1' } },
            set('word-spacing.max', '140'),
            set('align', '0'),
        ]),
        'all sent',
    );
    section.destroy();
});

test('what a field was given stands until it is written, whatever is read meanwhile', async (root) => {
    let answer = (_: Outcome) => {};
    const { ui, read, writers } = setup(() => new Promise((resolve) => (answer = resolve)));
    const section = createCompositionProperties(ui);
    root.append(section.root);
    read('4');
    await settle();
    const { align, max } = fieldsOf(section.root);
    const shown = () => JSON.stringify([align.value, max.value]);
    writers.session.set({ revision: '5' });
    choose(align, '0');
    max.value = '140';
    max.dispatchEvent(new Event('change'));
    await settle();
    // What stood there before is read while the changes wait for it.
    const wider = { ...settings, wordSpacing: { ...settings.wordSpacing, max: '160%' } };
    read('5', wider);
    await settle();
    assert.equal(shown(), JSON.stringify(['0', '140']), 'as given');
    writers.session.set({ revision: '6' });
    answer({ kind: 'ok' });
    for (let i = 0; i < 3; i++) await settle();
    assert.equal(shown(), JSON.stringify(['0', '140']), 'written, not yet read');
    read('6', { ...wider, alignment: 3 });
    await settle();
    assert.equal(shown(), JSON.stringify(['3', '140']), 'the one answered follows the reading');
    answer({ kind: 'refused', reason: 'No.' });
    for (let i = 0; i < 3; i++) await settle();
    assert.equal(shown(), JSON.stringify(['3', '160']), 'a refused one shows what was read last');
    const line = section.root.querySelector('[data-test="typography.setting-error"]')!;
    assert.equal(line.textContent, 'No.', 'and why');
    section.destroy();
});

test('the section fits a narrow panel: nothing scrolls sideways', async (root) => {
    const { ui, read } = setup();
    const section = createCompositionProperties(ui);
    const panel = document.createElement('div');
    panel.style.width = '250px';
    panel.style.overflow = 'auto';
    panel.append(section.root);
    root.append(panel);
    read('4');
    await settle();
    assert.ok(
        panel.scrollWidth <= panel.clientWidth,
        `${panel.scrollWidth} ≤ ${panel.clientWidth}`,
    );
    section.destroy();
});
