// The Text toolbar's fields (text_toolbar.ts): the paragraph's kind (Body Text, Heading 1 to 3,
// Quote) and style, font, weight and size, its colour, alignment and leading, and the character
// style, tracking, capitals, spaces and hyphenation at the row's end. A text property is set on the
// words selected, or for the text typed next at the page's caret (`text.set`, a field left empty
// none; `text.set-style`); the rest on the caret's paragraph (`paragraph.set`, `paragraph.reset`,
// `paragraph.set-style`). Each shows the value in force (text_fields_shown.ts). A choice
// made in it, with the mouse or the keys, gives the keyboard back to the text before its command
// runs, as Word's ribbon does: what is typed next waits for the choice and follows it (EDITOR_APP
// "One keyboard owner"). A value given stands until it is read back, and a refused one is said and
// gives way to the one in force.
import { RETURN_KEYBOARD } from '../kit/dom';
import { button } from '../kit/button';
import { colourWell } from '../kit/colour_well';
import { type DropdownChoice, dropdown } from '../kit/dropdown';
import { menuButton } from '../kit/menu';
import { numberField } from '../kit/number_field';
import { switchControl } from '../kit/switch';
import { alignmentButtons } from '../properties/alignment_buttons';
import { type Given, type UiContext, runCommand, runGiven, showing } from './context';

const CAPS: readonly DropdownChoice[] = [
    ['default', 'Default'],
    ['small', 'Small capitals'],
    ['all-small', 'All small capitals'],
    ['all', 'All capitals'],
].map(([value, label]) => ({ value: value!, label: label! }));
const WEIGHTS: readonly DropdownChoice[] = [
    ['100', 'Thin'],
    ['200', 'Extra Light'],
    ['300', 'Light'],
    ['400', 'Regular'],
    ['500', 'Medium'],
    ['600', 'Semibold'],
    ['700', 'Bold'],
    ['800', 'Extra Bold'],
    ['900', 'Black'],
].map(([value, label]) => ({ value: value!, label: label! }));
const NO_STYLE = 'No style';
/** What the paragraph style list offers first, as a word processor's style list does: the kinds
 * a paragraph turns into, each the command at the caret (Body Text unwraps a heading or quote). */
const KINDS = [
    'paragraph.body-text',
    'insert.heading-1',
    'insert.heading-2',
    'insert.heading-3',
    'insert.quote',
];
/** A kind's value in the list: a command id, which no style's name can be. */
export const KIND = 'kind:';
/** A list that was given a value. */
const chosenIn = ({ trigger, back }: ReturnType<typeof dropdown>): Given => ({
    control: trigger,
    back,
});
/** Runs a command on the caret's paragraph, for the value `given` was given. */
type Run = (id: string, arg?: object, given?: Given) => void;
type SetField = (field: string, value: string, given?: Given) => void;

/** The style, font and weight lists; each asks for its choices as it opens. */
function lists(ui: UiContext, run: Run, set: SetField) {
    const known = { styles: [] as readonly string[], families: [] as readonly string[] };
    const style = dropdown({
        label: 'Paragraph style',
        test: 'toolbar.style',
        returnsKeyboard: true,
        choices: () => [
            ...KINDS.map((id) => {
                const { label, disabled } = ui.commands.present(id, ui.store.get());
                return { value: KIND + id, label, disabled };
            }),
            { value: '', label: NO_STYLE },
            ...known.styles.map((name) => ({ value: name, label: name })),
        ],
        onChange: (name) => {
            if (!name.startsWith(KIND))
                return run('paragraph.set-style', { style: name }, chosenIn(style));
            // The next reading will say what the paragraph has become.
            style.value = style.dataset.shown ?? '';
            return run(name.slice(KIND.length));
        },
    });
    const font = dropdown({
        label: 'Font',
        test: 'toolbar.font',
        returnsKeyboard: true,
        choices: () => known.families.map((name) => ({ value: name, label: name })),
        onChange: (name) => set('font-family', name, chosenIn(font)),
    });
    const weight = dropdown({
        label: 'Weight',
        test: 'toolbar.weight',
        returnsKeyboard: true,
        choices: () => WEIGHTS,
        onChange: (value) => set('font-weight', value, chosenIn(weight)),
    });
    style.classList.add('text-toolbar__style');
    font.classList.add('text-toolbar__font');
    weight.classList.add('text-toolbar__weight');
    return { style, font, weight, known };
}

/** The keyboard back to the text a toolbar control acts on (kit RETURN_KEYBOARD), before the
 * control's command runs. */
const toText = (control: Element) =>
    control.dispatchEvent(new Event(RETURN_KEYBOARD, { bubbles: true }));

/** A toolbar field: Enter writes its value and gives the keyboard back to the text, as Word's
 * font size box does, the keyboard first, so the value written takes its turn before what is
 * typed after it; Enter that writes nothing gives it back too, and is never typed in the text.
 * Tab, or a press elsewhere, writes it and leaves the keyboard where it goes. */
function toolbarField(options: Parameters<typeof numberField>[0]) {
    let entered: Element | null = null;
    const back = () => {
        if (entered) toText(entered);
        entered = null;
    };
    const f = numberField({ ...options, onCommit: (value) => (back(), options.onCommit?.(value)) });
    f.element.addEventListener(
        'keydown',
        (event) => {
            if (event.key !== 'Enter' || event.isComposing) return;
            event.preventDefault();
            entered = f.control;
        },
        true,
    );
    f.element.addEventListener('keydown', back);
    return f;
}

interface Length {
    label: string;
    field: string;
    test: string;
    icon?: string;
}
const SIZE: Length = { label: 'Size', field: 'font-size', test: 'toolbar.size' };
const LEADING: Length = {
    label: 'Leading',
    field: 'leading',
    test: 'toolbar.leading',
    icon: 'leading',
};
const BEFORE: Length = {
    label: 'Space before',
    field: 'space-before',
    test: 'toolbar.space-before',
    icon: 'spaceBefore',
};
const AFTER: Length = {
    label: 'Space after',
    field: 'space-after',
    test: 'toolbar.space-after',
    icon: 'spaceAfter',
};

/** A length in points the toolbar writes on the caret's paragraph; what is none is given to the
 * command as typed (a shared value's name), which says what it cannot take. */
function points({ field, icon, ...named }: Length, set: SetField) {
    const f = toolbarField({
        ...named,
        unit: 'pt',
        namesUnit: true,
        icon,
        compact: true,
        anyEntry: true,
        onCommit: (value) => set(field, value, f),
    });
    f.element.classList.add(icon ? 'text-toolbar__number--wide' : 'text-toolbar__number');
    return f;
}

/** The alignments the four buttons leave out, in a menu after them. */
function moreAligns(set: SetField) {
    const menu = menuButton({
        label: 'More alignments',
        icon: 'chevDown',
        iconOnly: true,
        variant: 'quiet',
        items: alignmentButtons.slice(4).map(({ value, label }) => ({
            label,
            returns: true,
            onSelect: () => set('align', value),
        })),
    });
    menu.classList.add('text-toolbar__more');
    menu.trigger.classList.add('text-toolbar__chevron');
    return menu;
}

/** The controls at the row's end: character style, tracking, capitals, the spaces round the
 * paragraph and hyphenation. Character style gives the selected text, or the text typed next at the
 * caret, one of the document's named styles (`\format(name){…}`), as Styles › Apply to Selected
 * Text does. */
export function wideFields(
    set: SetField,
    setText: SetField,
    styles: () => readonly string[],
    styleText: (name: string) => void,
) {
    const characterStyle = dropdown({
        label: 'Character style',
        test: 'toolbar.character-style',
        returnsKeyboard: true,
        choices: () => [
            { value: '', label: 'Character style' },
            ...styles().map((name) => ({ value: name, label: name })),
        ],
        onChange: styleText,
    });
    characterStyle.classList.add('text-toolbar__style');
    const tracking = toolbarField({
        label: 'Tracking',
        test: 'toolbar.tracking',
        unit: 'em',
        namesUnit: true,
        icon: 'tracking',
        compact: true,
        anyEntry: true,
        step: 0.01,
        onCommit: (value) => setText('tracking', value, tracking),
    });
    tracking.element.classList.add('text-toolbar__number--wide');
    const caps = dropdown({
        label: 'Capitals',
        icon: 'caps',
        test: 'toolbar.caps',
        returnsKeyboard: true,
        choices: () => CAPS,
        onChange: (value) => setText('caps', value, chosenIn(caps)),
    });
    caps.classList.add('text-toolbar__caps');
    const before = points(BEFORE, set);
    const after = points(AFTER, set);
    const hyphenate = switchControl({
        label: 'Hyphenate',
        test: 'toolbar.hyphenate',
        onChange: (on) => {
            toText(hyphenate);
            const back = () => void (hyphenate.checked = !on);
            set('hyphenate', on ? '1' : '0', { control: hyphenate, back });
        },
    });
    return { characterStyle, tracking, caps, before, after, hyphenate };
}

/** The toolbar's fields; `again` shows the values in force, once one is refused. */
export function paragraphFields(ui: UiContext, document: () => string, again: () => void) {
    const now = showing(ui, 'paragraph');
    const run: Run = (id, arg, given) => {
        const all = { ...arg, document: document() };
        const answer = given ? runGiven(ui, now, given, id, all) : runCommand(ui, id, all);
        void answer.then((outcome) => outcome.kind === 'refused' && again());
    };
    const set: SetField = (field, value, given) =>
        value.trim()
            ? run('paragraph.set', { field, value }, given)
            : run('paragraph.reset', { field }, given);
    const setText: SetField = (field, value, given) => run('text.set', { field, value }, given);
    const { style, font, weight, known } = lists(ui, run, setText);
    const size = points(SIZE, setText);
    const leading = points(LEADING, set);
    const colour = colourWell({
        label: 'Colour',
        kind: 'text',
        test: 'toolbar.colour',
        returnsKeyboard: true,
        onChange: (value) => setText('color', value ?? 'black', { control: colour }),
    });
    const aligns = alignmentButtons.slice(0, 4).map(({ value, name, icon, label: spoken }) => {
        const label = name === 'start' || name === 'end' ? `Align ${name}` : spoken;
        const b = button({ label, icon, iconOnly: true, variant: 'quiet', test: 'toolbar.align' });
        b.dataset.testKey = name;
        b.classList.add('text-toolbar__verb');
        b.addEventListener('pointerdown', (event) => event.preventDefault());
        b.addEventListener('click', () => {
            toText(b);
            set('align', value);
        });
        return [value, b] as const;
    });
    const more = moreAligns(set);
    const wide = wideFields(
        set,
        setText,
        () => known.styles,
        // The list names the style chosen for the text typed next, never one the text is in.
        (style) =>
            void runCommand(ui, 'text.set-style', { style, document: document() }).then(again),
    );
    const controls = { style, font, weight, size, leading, colour, aligns, more, wide };
    return { controls, lists: (next: typeof known) => Object.assign(known, next) };
}

export type Fields = ReturnType<typeof paragraphFields>['controls'];
