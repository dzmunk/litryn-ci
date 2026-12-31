import { assert, test } from '../../testing/browser_harness';
import {
    hooked,
    origin,
    settings,
    settle,
    setup,
    styleActions,
    supplier,
} from '../../testing/text_properties_fixture';
import { createTextProperties } from './text_properties';
import type { KitChoice } from '../kit/dropdown';
import { whyAt } from '../kit/barred';

/** The alignment's icons, holding its value as a control does (null when mixed). */
type Icons = HTMLElement & { value: string | null; disabled: boolean };
const icons = (root: HTMLElement) =>
    hooked<Icons>(root, 'paragraph.alignment', '[role=radiogroup]');

test('the caret’s paragraph shows its style, values and where each comes from', async (root) => {
    const { ui, caret, read } = setup();
    const text = createTextProperties(ui);
    root.append(text.root);
    const note = text.root.querySelector('[data-test="properties.text-state"]')!;
    assert.ok(/Put the caret/.test(note.textContent!), 'no page caret');
    caret();
    await settle();
    assert.ok((note as HTMLElement).hidden, 'no sentence while reading');
    const align = icons(text.root);
    assert.ok(align.disabled, 'nothing to edit before a reading');
    read();
    await settle();
    assert.ok(!align.disabled, 'read');
    assert.equal(align.value, '1', 'justified');
    const style = hooked<KitChoice>(text.root, 'style-bar.paragraph');
    assert.equal(style.value, 'Body', 'the paragraph style');
    const offered = style.choices.map((o) => o.value).join(',');
    assert.equal(offered, ',Body,Quote,house.callout', 'named styles only');
    assert.equal(origin(text.root, 'align').dataset.origin, 'inherited', 'from the style');
    assert.equal(origin(text.root, 'align').dataset.tooltip, 'From the style Body', 'named');
    assert.equal(origin(text.root, 'hyphenate').dataset.origin, 'overridden', 'written');
    const max = text.root.querySelector<HTMLElement>(
        '[data-test="paragraph.value"][data-test-key="word-spacing.max"] input',
    )!;
    assert.equal((max as HTMLInputElement).value, '150', 'a range part in percent');
    text.destroy();
});

test('typing keeps the last reading: no field empties, is disabled or is rebuilt', async (root) => {
    const { ui, caret, read, writers } = setup();
    const text = createTextProperties(ui);
    root.append(text.root);
    caret();
    read();
    await settle();
    const align = icons(text.root);
    const style = hooked<KitChoice>(text.root, 'style-bar.paragraph');
    const options = style.choices;
    const note = text.root.querySelector<HTMLElement>('[data-test="properties.text-state"]')!;
    const changed: string[] = [];
    const watch = new MutationObserver((records) =>
        records.forEach((r) => {
            if (r.type === 'childList') changed.push(r.target.nodeName);
            else if (r.attributeName === 'disabled' || r.attributeName === 'hidden')
                changed.push(`${r.attributeName} ${(r.target as HTMLElement).dataset.test ?? ''}`);
        }),
    );
    watch.observe(text.root, { subtree: true, childList: true, attributes: true });
    // Three keys: each a revision and a publication the paragraph is not yet read at.
    for (const revision of ['5', '6', '7']) {
        writers.session.set({ document: '1', revision });
        writers.publication.set({ id: `p${revision}`, generation: '1', revision, current: true });
        await settle();
        assert.equal(align.value, '1', 'the value stands');
        assert.ok(!align.disabled, 'still writable');
        assert.ok(note.hidden, 'no Reading… note');
    }
    await settle();
    watch.disconnect();
    assert.equal(changed.join(', '), '', 'nothing rebuilt, emptied or hidden');
    assert.ok(style.choices === options, 'the style list kept its choices');
    text.destroy();
});

test('a mixed field is empty and writes every paragraph selected, as a style and Clear Overrides do', async (root) => {
    const { ui, caret, read } = setup();
    const text = createTextProperties(ui);
    root.append(text.root);
    caret();
    read({ ...settings, paragraphs: 2 }, { align: supplier(3, true) });
    await settle();
    const align = icons(text.root);
    assert.equal(align.value, null, 'mixed');
    assert.ok(!align.disabled, 'a field writes several paragraphs');
    const style = hooked<KitChoice>(text.root, 'style-bar.paragraph');
    assert.ok(!style.disabled, 'a style, or None, is given to every paragraph');
    const { item, close } = styleActions(text.root);
    assert.ok(!item('style-bar.clear-overrides').disabled, 'any of them may write its own fields');
    // Negative controls: the style one paragraph's own fields make, or go into, is one at a time.
    for (const hook of ['style-bar.update-style', 'style-bar.new-from-selection']) {
        assert.ok(item(hook).disabled, hook);
        assert.equal(whyAt(item(hook)), 'Select one paragraph to write its settings.', hook);
    }
    const note = text.root.querySelector('[data-test="properties.text-state"]')!;
    assert.equal(note.textContent, '', 'nothing to say');
    close();
    text.destroy();
});

test('a choice, a part and Reset each run their command; a refusal shows under the field', async (root) => {
    const { ui, ran, caret, read } = setup((call) =>
        call.arg.field === 'direction' ? { kind: 'refused', reason: 'No.' } : { kind: 'ok' },
    );
    const text = createTextProperties(ui);
    root.append(text.root);
    caret();
    read();
    await settle();
    const direction = hooked<KitChoice>(text.root, 'paragraph.direction');
    direction.value = '2';
    direction.dispatchEvent(new Event('change'));
    const max = text.root.querySelector<HTMLInputElement>(
        '[data-test="paragraph.value"][data-test-key="word-spacing.max"] input',
    )!;
    max.value = '140';
    max.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter' }));
    const style = hooked<KitChoice>(text.root, 'style-bar.paragraph');
    style.value = 'Quote';
    style.dispatchEvent(new Event('change'));
    origin(text.root, 'hyphenate').click();
    text.root.ownerDocument
        .querySelector<HTMLButtonElement>('[data-test="properties.reset"]')!
        .click();
    for (let i = 0; i < 5; i++) await settle();
    assert.equal(
        JSON.stringify(
            ran.map((r) => [r.id, r.arg.field ?? r.arg.style, r.arg.value ?? null]).sort(),
        ),
        JSON.stringify([
            ['paragraph.reset', 'hyphenate', null],
            ['paragraph.set', 'direction', '2'],
            ['paragraph.set', 'word-spacing.max', '140'],
            ['paragraph.set-style', 'Quote', null],
        ]),
        'each commits its command',
    );
    const line = [...text.root.querySelectorAll<HTMLElement>('[data-test="paragraph.error"]')].find(
        (e) => e.textContent,
    )!;
    assert.equal(line.textContent, 'No.', 'the refusal');
    assert.equal(line.dataset.testKey, 'direction', 'keyed by the field');
    assert.equal(direction.getAttribute('aria-describedby'), line.id, 'tied to the field');
    text.destroy();
});

test('the style bar counts the paragraph’s own fields and gives its style to the story or the selection', async (root) => {
    const { ui, ran, caret, read } = setup((call) =>
        call.id === 'text.set-style' ? { kind: 'refused', reason: 'Select text.' } : { kind: 'ok' },
    );
    const text = createTextProperties(ui);
    root.append(text.root);
    caret();
    read(settings, { align: supplier(4), direction: supplier(4) }, [
        ['align', 'center'],
        ['direction', 'rtl'],
        ['hyphenate', 'false'],
        ['keep-together', 'true'],
    ]);
    await settle();
    const count = text.root.querySelector<HTMLButtonElement>('[data-test="style-bar.overrides"]')!;
    assert.ok(!count.hidden, 'shown');
    assert.equal(count.textContent, '+4', 'every field it writes, keeping its lines together too');
    const { item, close } = styleActions(text.root);
    for (const hook of [
        'style-bar.apply-story',
        'style-bar.apply-selection',
        'style-bar.edit-style',
        'style-bar.new-style',
        'style-bar.update-style',
        'style-bar.clear-overrides',
        'style-bar.new-from-selection',
    ])
        assert.ok(!item(hook).disabled, hook);
    item('style-bar.apply-story').click();
    item('style-bar.edit-style').click();
    item('style-bar.update-style').click();
    item('style-bar.clear-overrides').click();
    item('style-bar.new-from-selection').click();
    item('style-bar.apply-selection').click();
    for (let i = 0; i < 10; i++) await settle();
    assert.equal(
        JSON.stringify(ran.map((r) => [r.id, r.arg])),
        JSON.stringify([
            ['story.set-style', { style: 'Body', document: '1' }],
            ['style.edit', 'Body'],
            ['paragraph.update-style', { document: '1' }],
            ['paragraph.clear-overrides', { document: '1' }],
            ['paragraph.new-style-dialog', null],
            ['text.set-style', { style: 'Body', document: '1' }],
        ]),
        'each with the paragraph’s style',
    );
    const line = text.root.querySelector('[data-test="style-bar.error"]')!;
    assert.equal(line.textContent, 'Select text.', 'the refusal');
    read({ ...settings, style: 0 }, { hyphenate: supplier(3) }, []);
    await settle();
    assert.ok(count.hidden, 'nothing written on the paragraph');
    assert.ok(item('style-bar.clear-overrides').disabled, 'nothing to clear');
    assert.ok(item('style-bar.update-style').disabled, 'no style to update');
    assert.ok(item('style-bar.apply-story').disabled, 'no style to give');
    assert.equal(whyAt(item('style-bar.apply-story')), 'The paragraph has no style.', 'says why');
    assert.ok(!item('style-bar.new-style').disabled, 'a new style needs none');
    close();
    text.destroy();
});

/** Body (based on #2) and the options each writes, with the graph. */
function styled(writers: ReturnType<typeof setup>['writers']) {
    const graph = {
        styles: [
            { id: 'Body', base: 1 },
            { id: '#2', base: null },
            { id: 'Quote', base: null },
        ],
    };
    writers.model.set({
        publishing: {
            key: { document: '1', revision: '4', publication: 'p' },
            graph: graph as never,
            written: {
                Body: { 'keep-together': 'true', italic: 'true', inset: '4pt' },
                '#2': { color: 'rust', italic: 'false', corner: '2pt' },
            },
        },
    });
}

test('Character, Keeps and Paragraph box show each option where it is written', async (root) => {
    const { ui, ran, caret, read, writers } = setup();
    const text = createTextProperties(ui);
    root.append(text.root);
    caret();
    read(settings, {}, [
        ['hyphenate', 'false'],
        ['font-size', '14pt'],
        ['fill', 'linen'],
    ]);
    styled(writers);
    await settle();
    const T = '.kit-dropdown__trigger';
    const field = (name: string, tag = 'input') =>
        text.root.querySelector<HTMLInputElement & KitChoice>(
            `[data-test="paragraph.field"][data-test-key="${name}"] ${tag}`,
        )!;
    const where = (name: string) =>
        [origin(text.root, name).dataset.origin, origin(text.root, name).dataset.tooltip].join(
            ': ',
        );
    assert.equal(field('font-size').value, '14', 'the paragraph’s own size, in points');
    assert.equal(where('font-size'), 'overridden: Written on this paragraph', 'written here');
    assert.equal(field('italic', T).value, 'true', 'the nearest style’s italic');
    assert.equal(where('italic'), 'inherited: From the style Body', 'its style');
    assert.equal(field('color').value, 'rust', 'its base style’s colour');
    assert.equal(where('color'), 'inherited: From the style #2', 'the base');
    assert.equal(field('keep-together', T).value, 'true', 'a keep from its style');
    assert.equal(field('fill').value, 'linen', 'its own fill');
    assert.equal(field('inset').value, '4', 'its style’s inset');
    assert.equal(field('corner').value, '2', 'a box part merges through the style’s bases');
    assert.equal(where('corner'), 'inherited: From the style #2', 'its base');
    const section = (title: string) =>
        text.root.querySelector<HTMLElement>(
            `[data-test="paragraph.section"][data-test-key="${title}"]`,
        )!;
    const keeps = section('Keeps and breaks');
    assert.ok(keeps.textContent!.includes('Keep lines together'), 'Keeps and breaks');
    const character = section('Character');
    assert.equal(
        character.querySelector<HTMLElement>('.kit-section__count')?.textContent,
        '1',
        'Character counts the paragraph’s own size',
    );
    // A typed value runs the paragraph's command with its field.
    const size = field('font-size');
    size.value = '16pt';
    size.dispatchEvent(new Event('change'));
    await settle();
    assert.equal(
        JSON.stringify(ran.map((r) => [r.id, r.arg.field, r.arg.value])),
        JSON.stringify([['paragraph.set', 'font-size', '16pt']]),
        'one set',
    );
    text.destroy();
});

test('an empty field shows, muted, what the paragraph resolves to, or what holds unwritten', async (root) => {
    const { ui, caret, read } = setup();
    const text = createTextProperties(ui);
    root.append(text.root);
    caret();
    read(
        settings,
        {},
        [['font-size', '14pt']],
        null,
        null,
        {},
        {
            'font-size': '14pt',
            'font-weight': '700',
            'space-before': '6pt',
            'start-indent': '0pt',
        },
    );
    await settle();
    const field = (name: string) =>
        text.root.querySelector<HTMLInputElement>(
            `[data-test="paragraph.field"][data-test-key="${name}"] input`,
        )!;
    assert.equal(field('font-size').value, '14', 'written here: its value');
    assert.equal(field('space-before').value, '', 'written nowhere: empty');
    assert.equal(field('space-before').placeholder, '6', 'its resolved space, in points');
    assert.equal(field('start-indent').placeholder, '0', 'a resolved zero, never a value');
    const list = (name: string) =>
        text.root.querySelector<HTMLButtonElement>(
            `[data-test="paragraph.field"][data-test-key="${name}"] .kit-dropdown__trigger`,
        )!;
    assert.equal(list('font-weight').value, '', 'a weight written nowhere: no value');
    assert.equal(list('font-weight').textContent, '700 Bold', 'its resolved weight, by its name');
    assert.equal(list('italic').value, '', 'italic written nowhere: no value');
    assert.equal(list('italic').textContent, 'Off', 'as the language has it');
    assert.equal(field('color').placeholder, 'black', 'the colour of text no one colours');
    const well = text.root.querySelector<HTMLElement>(
        '[data-test="paragraph.field"][data-test-key="color"] .kit-colour-well',
    )!;
    assert.ok(well.hasAttribute('data-in-force'), 'its well shows it too');
    assert.equal(field('horizontal-scale').placeholder, '100%', 'letters not scaled');
    assert.equal(field('orphans').placeholder, '2', 'a count');
    text.destroy();
});

test('the sections are named for the task: Character and Paragraph open, Hyphenation and Drop cap switch on or off', async (root) => {
    const { ui, ran, caret, read } = setup(() => ({ kind: 'ok' }));
    const text = createTextProperties(ui);
    root.append(text.root);
    caret();
    read({ ...settings, hyphenation: false }, { hyphenate: supplier(4) }, [['hyphenate', 'false']]);
    await settle();
    const sections = [
        ...text.root.querySelectorAll<HTMLElement>('[data-test="paragraph.section"]'),
    ];
    assert.equal(
        sections.map((s) => s.dataset.testKey).join(', '),
        'Character, Underline and strike, Scale and slant, OpenType, Language, Paragraph, Keeps and breaks, Columns: span and split, Drop cap, First line, Hyphenation, Justification, Paragraph rules and box, Baseline grid',
        'in the design’s order',
    );
    const open = sections.filter(
        (s) => !s.querySelector<HTMLElement>('.kit-section__body')!.hidden,
    );
    assert.equal(open.map((s) => s.dataset.testKey).join(', '), 'Character, Paragraph', 'open');
    const hyphenation = text.root.querySelector<HTMLButtonElement>(
        '[data-test="paragraph.hyphenation"]',
    )!;
    assert.equal(hyphenation.getAttribute('aria-checked'), 'false', 'off as written');
    assert.equal(origin(text.root, 'hyphenate').dataset.origin, 'overridden', 'its mark');
    hyphenation.click();
    const dropCap = text.root.querySelector<HTMLButtonElement>('[data-test="paragraph.drop-cap"]')!;
    assert.equal(dropCap.getAttribute('aria-checked'), 'false', 'no drop cap');
    dropCap.click();
    // Each commit runs after the one before it.
    for (let i = 0; i < 5; i++) await settle();
    assert.equal(
        JSON.stringify(ran.map((r) => [r.id, r.arg.field, r.arg.value])),
        JSON.stringify([
            ['paragraph.set', 'hyphenate', '1'],
            ['paragraph.set', 'drop-cap', '3'],
        ]),
        'each switch writes its field',
    );
    text.destroy();
});
