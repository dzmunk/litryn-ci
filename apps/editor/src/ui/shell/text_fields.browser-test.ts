// What the Text toolbar's fields show and do at the page's caret and over selected words
// (EDITOR_APP "Formats at a caret", "Values of selected text").
import { assert, test } from '../../testing/browser_harness';
import { settings, settle, setup } from '../../testing/text_properties_fixture';
import type { SelectedText } from '../../protocol';
import type { CaretPlace } from '../../state/slices';
import { textFacts } from '../properties/paragraph_facts';
import { paragraphFields } from './text_fields';
import { showFields } from './text_fields_shown';

const PARAGRAPH = { 'font-family': 'Tinos', 'font-size': '12pt', 'font-weight': '400' };
const AT: Omit<CaretPlace, 'chosen'> = { at: '7', typing: 0 };
const typed = (given: SelectedText['given'], effective: SelectedText['effective']) => ({
    mixed: [],
    given,
    effective,
});

function toolbar() {
    const { ui, ran, caret, read, writers } = setup();
    const { controls } = paragraphFields(
        ui,
        () => '1',
        () => {},
    );
    const show = (text: SelectedText | null, chosen: CaretPlace['chosen'] | null) => {
        read(settings, {}, [['font-size', '12pt']], null, null, {}, PARAGRAPH, text);
        const paragraph = ui.store.get().model.paragraph!;
        const at = chosen && { ...AT, chosen };
        writers.model.set({ paragraph: { ...paragraph, caret: at } });
        showFields(controls, textFacts(ui.store.get(), true), ui.store.get());
        return textFacts(ui.store.get());
    };
    caret();
    return { controls, show, ran };
}

test('at a caret the toolbar shows the text typed next there, Properties its paragraph', () => {
    const { controls: c, show } = toolbar();
    const plain = show(null, []);
    assert.equal(c.size.value, '12', 'the paragraph gives its size');
    assert.ok(plain.kind === 'ready' && plain.facts.values['font-size'] === '12pt', 'in both');
    const properties = show(
        typed([['font-size', '20pt', null, true]], { ...PARAGRAPH, 'font-size': '20pt' }),
        [{ property: { field: 1 } } as never],
    );
    assert.equal(c.size.value, '20', 'a size chosen there shows at once');
    assert.equal(c.size.element.dataset.tooltip, 'Size, for what you type next', 'and is told');
    assert.ok(properties.kind === 'ready', 'Properties has the paragraph');
    assert.equal(
        properties.kind === 'ready' && properties.facts.values['font-size'],
        '12pt',
        'which keeps its size',
    );
});

test('over words the toolbar shows theirs, and says so', () => {
    const { controls: c, show } = toolbar();
    show(typed([['font-size', '9pt', 40, true]], { ...PARAGRAPH, 'font-size': '9pt' }), null);
    assert.equal(c.size.value, '9', 'their size');
    assert.equal(c.size.element.dataset.tooltip, 'Size, for the selected text', 'told');
    assert.equal(c.font.trigger.dataset.tooltip, 'Font, for the selected text', 'by each');
});

test('Character style names the style chosen for the text typed next, never one the text is in', () => {
    const { controls: c, show } = toolbar();
    show(null, []);
    assert.equal(c.wide.characterStyle.value, '', 'none is chosen');
    show(typed([], PARAGRAPH), [{ style: 'Quote' }]);
    assert.equal(c.wide.characterStyle.value, 'Quote', 'the chosen one');
    show(typed([], PARAGRAPH), []);
    assert.equal(c.wide.characterStyle.value, '', 'until text is typed');
});

test('a text property set there is text.set, a paragraph field paragraph.set', async () => {
    const { controls: c, show, ran } = toolbar();
    show(null, []);
    const enter = (input: HTMLInputElement, value: string) => {
        input.value = value;
        input.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', bubbles: true }));
    };
    enter(c.size.control, '20');
    enter(c.leading.control, '30');
    await settle();
    assert.equal(
        JSON.stringify(ran.map(({ id, arg }) => [id, arg.field, arg.value])),
        JSON.stringify([
            ['text.set', 'font-size', '20pt'],
            ['paragraph.set', 'leading', '30pt'],
        ]),
        'each to its command',
    );
});
