import { assert, test } from '../../testing/browser_harness';
import { origin, settings, settle, setup } from '../../testing/text_properties_fixture';
import { createTextProperties } from './text_properties';

test('in a list’s item, List shows the list’s own options and writes them on the list', async (root) => {
    const { ui, ran, caret, read } = setup();
    const text = createTextProperties(ui);
    root.append(text.root);
    caret();
    read();
    await settle();
    const section = text.root.querySelector<HTMLElement>('[data-test="paragraph.list"]')!;
    assert.ok(section.hidden, 'no List outside a list');
    read(
        settings,
        {},
        [],
        [
            ['kind', 'numbered'],
            ['numbering', 'roman'],
        ],
    );
    await settle();
    assert.ok(!section.hidden, 'List in a list');
    const field = (name: string) =>
        text.root.querySelector<HTMLElement>(
            `[data-test="paragraph.list-field"][data-test-key="${name}"]`,
        )!;
    const input = (name: string) => field(name).querySelector('input')!;
    assert.ok(field('marker').hidden && !field('numbering').hidden, 'a numbered list’s fields');
    assert.equal(input('numbering').value, 'roman', 'the list’s own numbering');
    assert.equal(
        origin(text.root, 'list.numbering').dataset.tooltip,
        'Written on this list',
        'written',
    );
    assert.equal(input('marker-gap').value, '', 'a gap the list does not write');
    assert.equal(origin(text.root, 'list.marker-gap').dataset.origin, 'inherited', 'not written');
    input('marker-gap').value = '4';
    input('marker-gap').dispatchEvent(new Event('change'));
    await settle();
    assert.equal(
        JSON.stringify(ran.map((r) => [r.id, r.arg.field, r.arg.value])),
        JSON.stringify([['paragraph.set', 'list.marker-gap', '4']]),
        'one set on the list',
    );
    read(settings, {}, [], [['marker', '"–"']]);
    await settle();
    assert.ok(!field('marker').hidden && field('numbering').hidden, 'a bulleted list’s fields');
    assert.equal(input('marker').value, '–', 'a marker shows its text');
    text.destroy();
});
