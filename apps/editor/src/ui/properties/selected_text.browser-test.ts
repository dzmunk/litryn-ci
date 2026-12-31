// What Properties for text shows of selected words (EDITOR_APP "Values of selected text").
import { assert, test } from '../../testing/browser_harness';
import { origin, settings, settle, setup } from '../../testing/text_properties_fixture';
import type { SelectedText } from '../../protocol';
import { createTextProperties } from './text_properties';
import type { KitChoice } from '../kit/dropdown';

const OWN = [
    ['font-size', '12pt'],
    ['tracking', '0.02em'],
    ['color', 'blue'],
] as const;
const PARAGRAPH = { 'font-family': 'Tinos', 'font-size': '12pt', 'font-weight': '400' };
const WORDS: SelectedText = {
    mixed: ['color'],
    given: [
        ['font-family', null, null, false],
        ['font-size', '20pt', 40, true],
        ['font-weight', '700', 12, false],
        ['italic', null, null, false],
    ],
    effective: { 'font-family': 'JetBrains Mono', 'font-size': '20pt', 'font-weight': '700' },
};

const field = (root: HTMLElement, name: string) =>
    root.querySelector<HTMLElement>(`[data-test="paragraph.field"][data-test-key="${name}"]`)!;
const input = (root: HTMLElement, name: string) => field(root, name).querySelector('input')!;
const from = (root: HTMLElement, name: string) => origin(root, name).dataset.tooltip;

test('selected words show their own values and what gives them', async (root) => {
    const { ui, caret, read } = setup();
    const text = createTextProperties(ui);
    root.append(text.root);
    caret();
    read(settings, {}, [...OWN], null, null, {}, PARAGRAPH, WORDS);
    await settle();
    assert.equal(input(root, 'font-size').value, '20', 'a command round the words');
    assert.equal(from(root, 'font-size'), 'Written on the selected text', 'which is told');
    assert.equal(origin(root, 'font-size').dataset.origin, 'overridden', 'and can be reset');
    const weight = field(root, 'font-weight').querySelector<KitChoice>('.kit-dropdown__trigger')!;
    assert.equal(weight.value, '700', 'a style round them');
    assert.equal(from(root, 'font-weight'), 'From the style Quote', 'by its name');
    assert.equal(input(root, 'font-family').value, '', 'a built-in look writes nothing');
    assert.equal(input(root, 'font-family').placeholder, 'JetBrains Mono', 'and shows muted');
    const italic = field(root, 'italic').querySelector<KitChoice>('.kit-dropdown__trigger')!;
    assert.equal(italic.textContent, '', 'an emphasis is not said to be Off');
    assert.equal(input(root, 'tracking').value, '0.02', 'what the paragraph gives them');
    assert.equal(from(root, 'tracking'), 'Written on this paragraph', 'is said to be its');
    assert.ok(field(root, 'color').hasAttribute('data-mixed'), 'they differ in colour');
    assert.equal(from(root, 'color'), 'From several places', 'so no one place gives it');
    text.destroy();
});

test('at a caret the same paragraph shows its own values', async (root) => {
    const { ui, caret, read } = setup();
    const text = createTextProperties(ui);
    root.append(text.root);
    caret();
    read(settings, {}, [...OWN], null, null, {}, PARAGRAPH);
    await settle();
    assert.equal(input(root, 'font-size').value, '12', 'its size');
    assert.equal(from(root, 'font-size'), 'Written on this paragraph', 'its own');
    assert.equal(input(root, 'font-family').placeholder, 'Tinos', 'its family, muted');
    assert.ok(!field(root, 'color').hasAttribute('data-mixed'), 'one colour');
    text.destroy();
});
