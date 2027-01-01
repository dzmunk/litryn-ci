import type { TextObject } from '../../state/slices';
import { assert, test } from '../../testing/browser_harness';
import {
    control,
    field,
    figure,
    image,
    rect,
    sent,
    settle,
    setup,
} from '../../testing/in_text_fixture';
import { createInTextProperties } from './in_text_properties';

test('a figure shows its own placement and its picture fields in Properties', async (root) => {
    const { ui, ran, select, writers } = setup({ kind: 'ok' });
    const properties = createInTextProperties(ui);
    root.append(properties.root);
    const key = { document: '1', revision: '4', publication: 'p' };
    const holds = (...objects: TextObject[]) =>
        writers.model.set({ textObjects: { key, objects } });
    const { objects } = ui.store.get().model.textObjects!;
    select(figure);
    await settle();
    assert.equal(control(root, 'in-text.anchor').value, 'above', 'default anchor');
    assert.equal(control(root, 'in-text.align').value, 'end', 'written alignment');
    assert.equal(control(root, 'in-text.span').value, '', 'default column');
    holds({ ...figure, align: 'left', options: [] });
    await settle();
    const align = control(root, 'in-text.align') as unknown as HTMLSelectElement;
    assert.equal(align.value, '', 'no alignment of its own');
    assert.ok(field(root, 'in-text.align').textContent.includes('Default (Left)'), 'its place');
    holds(...objects);
    await settle();
    assert.equal(control(root, 'in-text.width').value, '2in', 'picture width');
    const alt = control(root, 'in-text.alt');
    assert.equal(alt.value, 'The river', 'decoded alternative text');
    assert.ok(field(root, 'in-text.paint').hidden, 'no shape paint');
    alt.value = 'The "Wren"';
    alt.dispatchEvent(new Event('change'));
    await settle();
    // The story index identifies the selected object.
    assert.equal(sent(ran).join(), 'body 6 alt: "The \\"Wren\\""', 'as Source writes it');
    select(rect);
    await settle();
    assert.ok(field(root, 'in-text.alt').hidden, 'no alternative text for a shape');
    assert.ok(field(root, 'in-text.align').hidden, 'nor an alignment for one standing free');
    assert.equal(control(root, 'in-text.anchor').value, 'free', 'the shape can still be free');
    properties.destroy();
});

test('a figure of a shape has its paints and no alternative text', async (root) => {
    const { ui, ran, select, writers } = setup({ kind: 'ok' });
    const properties = createInTextProperties(ui);
    root.append(properties.root);
    const shape: TextObject = {
        ...figure,
        picture: { command: 'rectangle', options: [['fill', 'rust', 40]] },
    };
    const key = { document: '1', revision: '4', publication: 'p' };
    writers.model.set({ textObjects: { key, objects: [shape] } });
    select(shape);
    await settle();
    assert.ok(!field(root, 'in-text.size').hidden, 'a size');
    assert.ok(field(root, 'in-text.alt').hidden, 'no alternative text');
    assert.ok(!field(root, 'in-text.paint').hidden, 'its paints');
    field(root, 'in-text.fill')
        .querySelector<HTMLButtonElement>('.kit-colour-well__button')!
        .click();
    field(root, 'in-text.fill')
        .querySelector<HTMLButtonElement>('.kit-colour-well__swatch[data-none]')!
        .click();
    await settle();
    assert.equal(sent(ran).join(), 'body 6 fill: none', 'written on the figure named');
    properties.destroy();
});

test('an image in its line has a size and alternative text, or is marked decoration', async (root) => {
    const { ui, ran, select, writers } = setup({ kind: 'ok' });
    const properties = createInTextProperties(ui);
    root.append(properties.root);
    select(image);
    await settle();
    const alt = control(root, 'in-text.alt') as HTMLInputElement;
    const decorative = field(root, 'in-text.decorative');
    const shown = () =>
        `${decorative.getAttribute('aria-checked')} “${alt.value}”${alt.disabled ? ' off' : ''}`;
    assert.equal(control(root, 'in-text.width').value, '2in', 'the length it writes');
    assert.equal(control(root, 'in-text.height').value, '', 'and none it does not');
    assert.equal(shown(), 'false “A "tug"”', 'the text, not its spelling; not decoration');
    assert.ok(field(root, 'in-text.align').hidden, 'nothing to align in a line');
    decorative.click();
    await settle();
    const key = { document: '1', revision: '4', publication: 'p' };
    const options: TextObject['options'] = [['alt', '""', 20]];
    writers.model.set({ textObjects: { key, objects: [{ ...image, options }] } });
    await settle();
    assert.equal(shown(), 'true “” off', 'decoration');
    decorative.click();
    await settle();
    writers.model.set({ textObjects: { key, objects: [{ ...image, options: [] }] } });
    await settle();
    assert.equal(shown(), 'false “”', 'none written');
    assert.equal(sent(ran).join(' | '), 'body 7 alt: "" | body 7 alt: ', 'marked, then taken out');
    properties.destroy();
});
