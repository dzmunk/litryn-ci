import { assert, test } from '../../testing/browser_harness';
import { settings, settle, setup } from '../../testing/text_properties_fixture';
import { createTextProperties } from './text_properties';

/** Properties for text on a paragraph whose size is `body-size` and whose space after is computed
 * from it. */
async function linked(root: HTMLElement) {
    const { ui, ran, caret, read, writers } = setup();
    const text = createTextProperties(ui);
    root.append(text.root);
    caret();
    read(settings, {}, [
        ['font-size', 'body-size'],
        ['space-after', 'body-size / 2'],
    ]);
    writers.model.set({
        publishing: {
            key: { document: '1', revision: '4', publication: 'p' },
            graph: { styles: [{ id: 'Body' }], values: [{ id: 'body-size' }] } as never,
        },
    });
    await settle();
    return { text, ran };
}

test('a field reading a shared value shows its link and asks before it writes', async (root) => {
    const { text, ran } = await linked(root);
    const link = (name: string) =>
        text.root.querySelector<HTMLElement>(
            `[data-test="properties.link"][data-test-key="${name}"]`,
        )!;
    assert.ok(!link('font-size').hidden, 'the size reads body-size');
    assert.equal(link('font-size').dataset.tooltip, 'Reads the shared value body-size', 'named');
    assert.ok(link('italic').hidden, 'italic reads no value');
    const size = text.root.querySelector<HTMLInputElement>(
        '[data-test="paragraph.field"][data-test-key="font-size"] input',
    )!;
    size.value = '14pt';
    size.dispatchEvent(new Event('change'));
    await settle();
    assert.equal(ran.length, 0, 'nothing is written before the choice');
    assert.equal(size.value, 'body-size', 'the field shows its value while asking');
    const all = text.root.ownerDocument.body.querySelector<HTMLButtonElement>(
        '[data-test="properties.link-all"]',
    )!;
    assert.ok(!all.disabled, 'the field is the value’s name alone');
    all.click();
    await settle();
    assert.equal(
        JSON.stringify(ran.map((r) => [r.id, r.arg.value, r.arg.expression])),
        JSON.stringify([['value.set', 'body-size', '14pt']]),
        'the value’s definition, for every reader',
    );
    text.destroy();
});

test('a field computed from a shared value can only take a fixed value', async (root) => {
    const { text, ran } = await linked(root);
    // A field computed from the value can only take a fixed value.
    const space = text.root.querySelector<HTMLInputElement>(
        '[data-test="paragraph.field"][data-test-key="space-after"] input',
    )!;
    space.value = '6pt';
    space.dispatchEvent(new Event('change'));
    await settle();
    assert.ok(
        text.root.ownerDocument.body.querySelector<HTMLButtonElement>(
            '[data-test="properties.link-all"]',
        )!.disabled,
        'computed from the value',
    );
    text.root.ownerDocument.body
        .querySelector<HTMLButtonElement>('[data-test="properties.link-fixed"]')!
        .click();
    await settle();
    assert.equal(
        JSON.stringify(ran.map((r) => [r.id, r.arg.field, r.arg.value])),
        JSON.stringify([['paragraph.set', 'space-after', '6pt']]),
        'a fixed value on the paragraph',
    );
    text.destroy();
});

test('a field written as an expression shows its value and replaces it with that value', async (root) => {
    const { ui, ran, caret, read, writers } = setup();
    const text = createTextProperties(ui);
    root.append(text.root);
    caret();
    // The paragraph's space after is written `6pt + 2pt`, at byte 120 (UTF-16 50 to 59).
    read(settings, {}, [['space-after', '6pt + 2pt', 120] as never], null, null, {
        120: { value: '8pt', from: 50, to: 59 },
    });
    writers.model.set({
        publishing: {
            key: { document: '1', revision: '4', publication: 'p' },
            graph: { styles: [{ id: 'Body' }], values: [] } as never,
        },
    });
    await settle();
    const mark = text.root.querySelector<HTMLElement>(
        '[data-test="properties.link"][data-test-key="space-after"]',
    )!;
    assert.ok(!mark.hidden, 'the expression is marked');
    assert.equal(mark.dataset.tooltip, 'Written as 6pt + 2pt', 'as written');
    const space = text.root.querySelector<HTMLInputElement>(
        '[data-test="paragraph.field"][data-test-key="space-after"] input',
    )!;
    assert.equal(space.value, '8', 'the field shows the value it gives, in its unit');
    const body = text.root.ownerDocument.body;
    mark.click();
    await settle();
    const replace = body.querySelector<HTMLButtonElement>('[data-test="properties.link-replace"]')!;
    assert.ok(!replace.disabled, 'offered');
    assert.ok(replace.textContent?.includes('Replace with Fixed Value (8pt)'), 'names the value');
    replace.click();
    await settle();
    mark.click();
    await settle();
    body.querySelector<HTMLButtonElement>('[data-test="properties.link-source"]')!.click();
    await settle();
    assert.equal(
        JSON.stringify(ran.map((r) => [r.id, r.arg.start ?? [r.arg.from, r.arg.to]])),
        JSON.stringify([
            ['value.fix', 120],
            ['value.show-source', [50, 59]],
        ]),
        'the value written in its place, one command; the expression shown in Source',
    );
    text.destroy();
});
