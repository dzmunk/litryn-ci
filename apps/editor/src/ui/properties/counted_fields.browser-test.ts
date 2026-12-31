import { assert, test } from '../../testing/browser_harness';
import { origin, settings, settle, setup } from '../../testing/text_properties_fixture';
import type { CountedReading } from '../../protocol';
import { createTextProperties } from './text_properties';
import type { KitChoice } from '../kit/dropdown';

const PLATE: CountedReading = {
    element: 'figure',
    kind: 'plate',
    number: 'Plate II',
    own: [
        ['start', '2'],
        ['style', 'Quote'],
    ],
    style: [['numbering', '"Plate {n:I}"']],
    caption: null,
};

/** The text properties at a caret outside any numbered element, then in a numbered figure. */
async function numbered(root: HTMLElement) {
    const { ui, ran, caret, read } = setup();
    const text = createTextProperties(ui);
    root.append(text.root);
    caret();
    read();
    await settle();
    const section = text.root.querySelector<HTMLElement>('[data-test="paragraph.numbering"]')!;
    assert.ok(section.hidden, 'no Numbering outside a numbered element');
    read(settings, {}, [], null, PLATE);
    await settle();
    const field = (name: string) =>
        section.querySelector<HTMLElement>(
            `[data-test="paragraph.numbering-field"][data-test-key="${name}"]`,
        )!;
    const input = (name: string) => field(name).querySelector('input')!;
    return { text, ran, read, section, field, input };
}

test('in a numbered element, Numbering shows its kind’s options and its own', async (root) => {
    const { text, section, field, input } = await numbered(root);
    assert.ok(!section.hidden, 'Numbering in a numbered element');
    assert.equal(
        section.querySelector('[data-test="paragraph.numbering-of"]')!.textContent,
        'Plate II · numbering of plates',
        'what the kind’s fields number',
    );
    assert.equal(input('numbering').value, 'Plate {n:I}', 'the kind’s numbering, as its text');
    assert.equal(origin(text.root, 'counted.numbering').dataset.origin, 'overridden', 'written');
    assert.equal(input('start').value, '2', 'its own start');
    assert.equal(
        origin(text.root, 'counted.start').dataset.tooltip,
        'Written on this one',
        'on the element',
    );
    assert.ok(field('mark-style').hidden, 'a mark style is a note’s');
    assert.ok(!field('label-style').hidden, 'every numbered kind has a label style');
    assert.ok(field('label-separator').hidden, 'a label separator is a caption’s');
    const style = field('style').querySelector<KitChoice>('.kit-dropdown__trigger')!;
    assert.equal(
        style.choices.map((o) => o.label).join(', '),
        'None, Body, Quote, house.callout',
        'the document’s named styles',
    );
    assert.equal(style.value, 'Quote', 'its own style');
    assert.equal(origin(text.root, 'counted.style').dataset.origin, 'overridden', 'written');
    text.destroy();
});

test('in a numbered element, Numbering writes each of its own options', async (root) => {
    const { text, ran, field, input } = await numbered(root);
    const style = field('style').querySelector<KitChoice>('.kit-dropdown__trigger')!;
    input('own-numbering').value = 'roman';
    input('own-numbering').dispatchEvent(new Event('change'));
    await settle();
    style.value = '';
    style.dispatchEvent(new Event('change'));
    await settle();
    assert.equal(
        JSON.stringify(ran.map((r) => [r.id, r.arg.field, r.arg.value])),
        JSON.stringify([
            ['paragraph.set', 'counted.own-numbering', 'roman'],
            ['paragraph.set', 'counted.style', ''],
        ]),
        'a set each',
    );
    text.destroy();
});

test('in a heading, Numbering names the headings of its level', async (root) => {
    const { text, read, section } = await numbered(root);
    const heading = { ...PLATE, element: 'heading' as const, kind: '', number: '2.1' };
    const kinds = {
        now: ['heading'] as const,
        can: ['heading'] as const,
        level: 2,
        problem: 0,
        named: false,
    };
    read(settings, {}, [], null, heading, {}, {}, null, kinds);
    await settle();
    assert.equal(
        section.querySelector('[data-test="paragraph.numbering-of"]')!.textContent,
        '2.1 · numbering of level 2 headings',
        'the level the kinds say',
    );
    text.destroy();
});

test('in a caption, Label separator shows and writes its captions’ separator', async (root) => {
    const { text, ran, read, field, input } = await numbered(root);
    read(settings, {}, [], null, { ...PLATE, caption: [['label-separator', '": "', 40]] });
    await settle();
    assert.ok(!field('label-separator').hidden, 'a caption’s separator');
    assert.equal(input('label-separator').value, ': ', 'as its text');
    assert.equal(
        origin(text.root, 'counted.label-separator').dataset.origin,
        'overridden',
        'written in the style for captions',
    );
    input('label-separator').value = ' — ';
    input('label-separator').dispatchEvent(new Event('change'));
    await settle();
    assert.equal(
        JSON.stringify(ran.map((r) => [r.id, r.arg.field, r.arg.value])),
        JSON.stringify([['paragraph.set', 'counted.label-separator', ' — ']]),
        'set as typed',
    );
    text.destroy();
});
