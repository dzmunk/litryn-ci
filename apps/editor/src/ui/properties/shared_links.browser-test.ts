import { assert, test } from '../../testing/browser_harness';
import { settings, settle, setup } from '../../testing/text_properties_fixture';
import type { expressionAt } from './shared_links';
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

/** Where the command `ran` finds the field's expression at `revision`: its start and its range. */
async function place(ran: { arg: Record<string, unknown> }, revision: string) {
    const found = await (ran.arg.at as ReturnType<typeof expressionAt>)(revision);
    return JSON.stringify(found && [found.start, found.from, found.to]);
}

/** Properties for text on a paragraph whose space after is written `6pt + 2pt`, at byte 120 (UTF-16
 * 50 to 59), and the field's link. */
async function written(root: HTMLElement) {
    const { ui, ran, caret, read, writers } = setup();
    const text = createTextProperties(ui);
    root.append(text.root);
    caret();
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
    const choose = async (item: string) => {
        mark.click();
        await settle();
        const row = text.root.ownerDocument.body.querySelector<HTMLButtonElement>(
            `[data-test="${item}"]`,
        )!;
        const { disabled, textContent } = row;
        row.click();
        await settle();
        return disabled ? '' : (textContent ?? '');
    };
    return { ui, ran, writers, text, mark, choose };
}

test('a field written as an expression shows its value and replaces it with that value', async (root) => {
    const { ran, text, mark, choose } = await written(root);
    assert.ok(!mark.hidden, 'the expression is marked');
    assert.equal(mark.dataset.tooltip, 'Written as 6pt + 2pt', 'as written');
    const space = text.root.querySelector<HTMLInputElement>(
        '[data-test="paragraph.field"][data-test-key="space-after"] input',
    )!;
    assert.equal(space.value, '8', 'the field shows the value it gives, in its unit');
    const replace = await choose('properties.link-replace');
    assert.ok(replace.includes('Replace with Fixed Value (8pt)'), 'offered, naming the value');
    await choose('properties.link-source');
    assert.equal(
        JSON.stringify(ran.map((r) => r.id)),
        JSON.stringify(['value.fix', 'value.show-source']),
        'the value written in its place, one command; the expression shown in Source',
    );
    for (const command of ran) assert.equal(await place(command, '4'), '[120,50,59]', 'its place');
    text.destroy();
});

test('pressed before the panel has read a change, the expression is where the next reading has it', async (root) => {
    const { ui, ran, writers, text, choose } = await written(root);
    await choose('properties.link-replace');
    const paragraph = ui.store.get().model.paragraph!;
    const reads = (revision: string, value: string, given: typeof paragraph.given) => {
        const fields = [['space-after', value, 130] as const];
        const scopes = [{ ...paragraph.scopes[0]!, fields }];
        writers.model.set({ paragraph: { ...paragraph, revision, scopes, given } });
    };
    const next = place(ran[0]!, '5');
    await settle();
    reads('5', '6pt + 2pt', { 130: { value: '8pt', from: 60, to: 69 } });
    assert.equal(await next, '[130,60,69]', 'its place there');
    reads('6', '9pt', {});
    assert.equal(await place(ran[0]!, '6'), 'null', 'no expression there any more');
    writers.selection.set({ ...ui.store.get().selection, subject: { kind: 'nothing' } });
    const gone = await place(ran[0]!, '6').catch((error: Error) => error.message);
    assert.equal(gone, 'The document changed meanwhile. Try again.', 'no paragraph shown');
    text.destroy();
});
