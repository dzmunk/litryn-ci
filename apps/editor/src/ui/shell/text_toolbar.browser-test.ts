// The Text toolbar's controls stand as the text is and rest while something else is chosen; its
// Insert menu's items are the menu bar's (EDITOR_APP "Text menu").
import { createRegistry, type CommandContext } from '../../commands/registry';
import { commandSpecs } from '../../commands/specs';
import type { ParagraphKind } from '../../protocol';
import type { FormatFact, Formats, Subject } from '../../state/slices';
import { assert, test } from '../../testing/browser_harness';
import { faces, painted } from '../../testing/text_fit';
import { settle, setup } from '../../testing/text_properties_fixture';
import { whyAt } from '../kit/barred';
import { createTextToolbar } from './text_toolbar';

const off: FormatFact = { pressed: false, disabled: false, reason: '' };
/** Words in `\strong`. */
const strong: Formats = {
    state: 'ready',
    caret: false,
    strong: { ...off, pressed: true },
    emphasis: off,
    underline: off,
    strike: off,
    superscript: off,
    subscript: off,
};
const shape: Subject = {
    kind: 'object',
    key: '#0',
    what: 'Rectangle',
    page: 1,
    publication: 'p',
};

/** The toolbar over the real command registry, words in a paragraph chosen. */
async function toolbar(root: HTMLElement) {
    const made = setup();
    const { store } = made.ui;
    const { selection, feedback } = made.writers;
    const commands = createRegistry(commandSpecs, {} as CommandContext, store, feedback);
    const bar = createTextToolbar({ ...made.ui, commands });
    root.append(bar.root);
    made.read();
    selection.set({ formats: strong, subject: { kind: 'text', page: true } });
    // Its facts' code loads with the first reading, and the frame after fits the row to them.
    await settle();
    await faces();
    await painted();
    const style = bar.root.querySelector<HTMLButtonElement>('.text-toolbar__style button')!;
    assert.ok(!style.disabled, 'the current paragraph can take a style');
    const choose = async (subject: Subject) => {
        selection.set({ subject });
        await settle();
    };
    const kinds = async (now: readonly ParagraphKind[], can: readonly ParagraphKind[]) => {
        const paragraph = store.get().model.paragraph!;
        made.writers.model.set({
            paragraph: { ...paragraph, kinds: { ...paragraph.kinds, now, can } },
        });
        await settle();
    };
    return { bar, choose, kinds };
}
const named = (list: Iterable<Element>) =>
    [...list].map((e) => e.getAttribute('aria-label') ?? e.textContent).join();

test('the toolbar shows what the text has, and rests while an object is chosen', async (root) => {
    const { bar, choose } = await toolbar(root);
    const pressed = () => named(bar.root.querySelectorAll('[aria-pressed="true"]'));
    const usable = () =>
        named(
            [...bar.root.querySelectorAll('button, input')].filter(
                (e) => !e.closest('[role=menu], [role=dialog][hidden]') && !e.matches(':disabled'),
            ),
        );
    assert.equal(pressed(), 'Strong,Justify', 'the words are strong and justified');
    const inText = usable();
    await choose(shape);
    assert.equal(pressed(), '', 'nothing is pressed for a rectangle');
    assert.equal(usable(), 'Insert,More controls', 'its menu opens, what it lists disabled');
    const box = bar.root.querySelector('.kit-field__box')!;
    assert.equal(getComputedStyle(box).opacity, '0.45', 'a number’s field is as faint as a list');
    await choose({ kind: 'text', page: true });
    assert.equal(pressed(), 'Strong,Justify', 'the text chosen again');
    assert.equal(usable(), inText, 'takes what it took');
    bar.destroy();
});

test('its Insert menu’s items follow what is chosen, open or as it opens', async (root) => {
    const { bar, choose } = await toolbar(root);
    const insert = bar.root.querySelector<HTMLButtonElement>('[data-test="toolbar.insert"]')!;
    const items = () => [
        ...bar.root.querySelectorAll<HTMLButtonElement>('.text-toolbar__menu [role=menuitem]'),
    ];
    const footnote = () => items().find((b) => b.textContent!.startsWith('Footnote'))!;
    insert.click();
    assert.ok(!footnote().disabled, 'a note goes in at the caret');
    await choose(shape);
    assert.ok(footnote().disabled, 'none in a rectangle');
    assert.equal(whyAt(footnote()), 'Put the caret in text to insert a footnote', 'as it says');
    insert.click();
    await choose({ kind: 'text', page: true });
    insert.click();
    assert.ok(!footnote().disabled, 'read as it opens again');
    bar.destroy();
});

test('the list buttons and open Insert menu follow the same paragraphs', async (root) => {
    const { bar, choose, kinds } = await toolbar(root);
    const button = (key: string) =>
        bar.root.querySelector<HTMLButtonElement>(`[data-test="toolbar.${key}"]`)!;
    const can = ['list', 'numbered-list', 'quote'] as const;
    await kinds(['list', 'quote'], can);
    assert.equal(button('list').getAttribute('aria-pressed'), 'true', 'in a bulleted list');
    assert.equal(button('numbered-list').getAttribute('aria-pressed'), 'false', 'no numbering');
    button('insert').click();
    const item = (name: string) =>
        [
            ...bar.root.querySelectorAll<HTMLButtonElement>('.text-toolbar__menu [role^=menuitem]'),
        ].find((b) => b.textContent!.startsWith(name))!;
    assert.equal(item('Quote').getAttribute('aria-checked'), 'true', 'inside a quote');
    assert.equal(
        item('List').getAttribute('aria-checked'),
        'true',
        'the list button and menu agree',
    );
    await kinds(['numbered-list'], can);
    assert.equal(button('numbered-list').getAttribute('aria-pressed'), 'true', 'now numbered');
    assert.equal(item('Quote').getAttribute('aria-checked'), 'false', 'the quotation ended');
    assert.equal(
        item('Numbered List').getAttribute('aria-checked'),
        'true',
        'the numbered list menu item follows',
    );
    await kinds([], ['quote']);
    assert.ok(button('list').disabled && item('List').disabled, 'neither offers a list');
    assert.ok(!item('Quote').disabled, 'a quote is still offered');
    await choose(shape);
    assert.ok(item('Quote').disabled, 'a shape takes none of them');
    bar.destroy();
});
