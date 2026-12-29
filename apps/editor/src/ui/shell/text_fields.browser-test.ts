// What the Text toolbar's fields show and do at the page's caret and over selected words
// (EDITOR_APP "Formats at a caret", "Values of selected text").
import { createRegistry, type CommandContext } from '../../commands/registry';
import { commandSpecs } from '../../commands/specs';
import { assert, test } from '../../testing/browser_harness';
import { settings, settle, setup } from '../../testing/text_properties_fixture';
import type { SelectedText } from '../../protocol';
import type { CaretPlace, Outcome } from '../../state/slices';
import { textFacts } from '../properties/paragraph_facts';
import { paragraphFields } from './text_fields';
import { showFields } from './text_fields_shown';

const PARAGRAPH = { 'font-family': 'Tinos', 'font-size': '12pt', 'font-weight': '400' };
const AT: Omit<CaretPlace, 'chosen'> = { at: '7' };
const typed = (given: SelectedText['given'], effective: SelectedText['effective']) => ({
    mixed: [],
    given,
    effective,
});

function toolbar(answer: (revision: string) => Outcome = () => ({ kind: 'ok' })) {
    // Each command lands on a revision of its own before it is answered.
    const { ui, ran, caret, read, writers } = setup(() => {
        const revision = String(Number(ui.store.get().session.revision) + 1);
        const outcome = answer(revision);
        if (outcome.kind === 'ok') writers.session.set({ revision });
        return outcome;
    });
    /** The fields, shown again as they are when anything the toolbar follows changes. */
    const again = () => showFields(controls, textFacts(ui.store.get(), true), ui.store.get());
    const commands = createRegistry(commandSpecs, {} as CommandContext, ui.store, writers.feedback);
    const { controls } = paragraphFields(
        { ...ui, commands: { ...commands, run: ui.commands.run } },
        () => '1',
        again,
    );
    /** The size read at `revision`, the words' or the text's typed next. */
    const reads = (size: string, revision: string) => {
        const paragraph = ui.store.get().model.paragraph!;
        const text = typed([['font-size', size, 40, true]], { ...PARAGRAPH, 'font-size': size });
        writers.model.set({ paragraph: { ...paragraph, revision, text } });
        again();
    };
    const show = (text: SelectedText | null, chosen: CaretPlace['chosen'] | null) => {
        read(settings, {}, [['font-size', '12pt']], null, null, {}, PARAGRAPH, text);
        const paragraph = ui.store.get().model.paragraph!;
        const at = chosen && { ...AT, chosen };
        writers.model.set({ paragraph: { ...paragraph, caret: at } });
        again();
        return textFacts(ui.store.get());
    };
    caret();
    return { controls, show, ran, again, reads };
}
const press = (input: HTMLInputElement, key: string) =>
    input.dispatchEvent(new KeyboardEvent('keydown', { key, bubbles: true }));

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
        press(input, 'Enter');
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

test('a size given stands until it is read back: each step goes on from the one before', async () => {
    const { controls: c, show, ran, again, reads } = toolbar();
    const answered = async () => {
        for (let i = 0; i < 3; i++) await settle();
    };
    show(typed([], PARAGRAPH), null);
    press(c.size.control, 'ArrowUp');
    again();
    assert.equal(c.size.value, '13', 'on its way to the document');
    await answered();
    again();
    assert.equal(c.size.value, '13', 'written, the reading shown still the one before');
    press(c.size.control, 'ArrowUp');
    await answered();
    reads('13pt', '5');
    assert.equal(c.size.value, '14', 'the reading of the step before');
    assert.equal(
        ran.map(({ arg }) => arg.value).join(),
        '13pt,14pt',
        'one step after another, none twice',
    );
    reads('14pt', '6');
    reads('20pt', '7');
    assert.equal(c.size.value, '20', 'what another change made of it');
});

test('a size refused gives way to the one before it, and to what is read', async () => {
    const { controls: c, show, reads } = toolbar(() => ({ kind: 'refused', reason: 'No.' }));
    show(typed([], PARAGRAPH), null);
    reads('9pt', '4');
    press(c.size.control, 'ArrowUp');
    assert.equal(c.size.value, '10', 'given');
    for (let i = 0; i < 3; i++) await settle();
    assert.equal(c.size.value, '9', 'as before');
});

test('a digit typed stays while the selection is read, and Escape shows what was read', (root) => {
    const { controls: c, show, reads } = toolbar();
    const { element, control } = c.size;
    root.append(element);
    show(typed([], PARAGRAPH), null);
    control.focus();
    control.value = '2';
    reads('9pt', '4');
    assert.equal(control.value, '2', 'typing goes on');
    press(control, 'Escape');
    assert.equal(control.value, '9', 'given up for the size read');
});
