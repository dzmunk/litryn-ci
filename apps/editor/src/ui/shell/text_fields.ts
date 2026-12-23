// The Text toolbar's fields (text_toolbar.ts): the paragraph's kind (Body Text, Heading 1 to 3,
// Quote) and style, font, weight and size, its colour, alignment and leading, and the character
// style, tracking, capitals, spaces and hyphenation at the row's end. Each writes on the caret's
// paragraph (`paragraph.set`, `paragraph.reset` for a field left empty, `paragraph.set-style`) and
// shows the value in force from the paragraph reading, or stands disabled with the reason. A choice
// made in it, with the mouse or the keys, gives the keyboard back to the text before its command
// runs, as Word's ribbon does: what is typed next waits for the choice and follows it (EDITOR_APP
// "One keyboard owner"). A refused value is said, and gives way to the one in force.
import type { TextFacts } from '../properties/paragraph_facts';
import { offeredFamilies } from '../../edits/fonts';
import { DOCUMENT_STYLE, nameableStyle } from '../../edits/styles';
import type { EditorState } from '../../state/slices';
import { RETURN_KEYBOARD, setAttribute } from '../kit/dom';
import { writeDisabled } from '../kit/steady';
import { button } from '../kit/button';
import { colourWell } from '../kit/colour_well';
import { type DropdownChoice, dropdown } from '../kit/dropdown';
import { menuButton } from '../kit/menu';
import { type KitNumberField, numberField } from '../kit/number_field';
import { switchControl } from '../kit/switch';
import { alignmentButtons } from '../properties/alignment_buttons';
import { swatchesOf } from '../properties/swatches';
import { type UiContext, runCommand } from './context';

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
const KINDS: readonly (readonly [string, string])[] = [
    ['paragraph.body-text', 'Body Text'],
    ['insert.heading-1', 'Heading 1'],
    ['insert.heading-2', 'Heading 2'],
    ['insert.heading-3', 'Heading 3'],
    ['insert.quote', 'Quote'],
];
/** A kind's value in the list: a command id, which no style's name can be. */
const KIND = 'kind:';
/** The first family of a list as written: `Source Serif 4, Noto Serif Thai`. */
const family = (spelled: string) => spelled.split(',')[0]!.replace(/["']/g, '').trim();
/** The engine's family where nothing names one. */
const DEFAULT_FAMILY = 'Tinos';
/** Runs a command on the caret's paragraph. */
type Run = (id: string, arg?: object) => void;
type SetField = (field: string, value: string) => void;

/** The style, font and weight lists; each asks for its choices as it opens. */
function lists(run: Run, set: SetField) {
    const known = { styles: [] as readonly string[], families: [] as readonly string[] };
    const style = dropdown({
        label: 'Paragraph style',
        test: 'toolbar.style',
        returnsKeyboard: true,
        choices: () => [
            ...KINDS.map(([id, label]) => ({ value: KIND + id, label })),
            { value: '', label: NO_STYLE },
            ...known.styles.map((name) => ({ value: name, label: name })),
        ],
        onChange: (name) => {
            if (!name.startsWith(KIND)) return run('paragraph.set-style', { style: name });
            // A kind is done, never shown: the list goes on naming the paragraph's style.
            style.value = style.dataset.shown ?? '';
            return run(name.slice(KIND.length));
        },
    });
    const font = dropdown({
        label: 'Font',
        test: 'toolbar.font',
        returnsKeyboard: true,
        choices: () => known.families.map((name) => ({ value: name, label: name })),
        onChange: (name) => set('font-family', name),
    });
    const weight = dropdown({
        label: 'Weight',
        test: 'toolbar.weight',
        returnsKeyboard: true,
        choices: () => WEIGHTS,
        onChange: (value) => set('font-weight', value),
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
        onCommit: (value) => set(field, value),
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
 * paragraph and hyphenation. Character style gives the selected text one of the document's named
 * styles (`\format(name){…}`), as Styles › Apply to Selected Text does. */
export function wideFields(
    set: SetField,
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
        onChange: (name) => {
            if (!name) return;
            // The list names what to apply, never a style the text is in.
            characterStyle.value = '';
            styleText(name);
        },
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
        onCommit: (value) => set('tracking', value),
    });
    tracking.element.classList.add('text-toolbar__number--wide');
    const caps = dropdown({
        label: 'Capitals',
        icon: 'caps',
        test: 'toolbar.caps',
        returnsKeyboard: true,
        choices: () => CAPS,
        onChange: (value) => set('caps', value),
    });
    caps.classList.add('text-toolbar__caps');
    const before = points(BEFORE, set);
    const after = points(AFTER, set);
    const hyphenate = switchControl({
        label: 'Hyphenate',
        test: 'toolbar.hyphenate',
        onChange: (on) => {
            toText(hyphenate);
            set('hyphenate', on ? '1' : '0');
        },
    });
    return { characterStyle, tracking, caps, before, after, hyphenate };
}

/** The fields the toolbar writes on the caret's paragraph, and how each shows its value; `again`
 * shows the values in force, once one is refused. */
export function paragraphFields(ui: UiContext, document: () => string, again: () => void) {
    const run: Run = (id, arg) =>
        void runCommand(ui, id, { ...arg, document: document() }).then(
            (outcome) => outcome.kind === 'refused' && again(),
        );
    const set: SetField = (field, value) =>
        value.trim() ? run('paragraph.set', { field, value }) : run('paragraph.reset', { field });
    const { style, font, weight, known } = lists(run, set);
    const size = points(SIZE, set);
    const leading = points(LEADING, set);
    const colour = colourWell({
        label: 'Colour',
        kind: 'text',
        test: 'toolbar.colour',
        returnsKeyboard: true,
        onChange: (value) => set('color', value ?? 'black'),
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
        () => known.styles,
        (style) => run('text.set-style', { style }),
    );
    const controls = { style, font, weight, size, leading, colour, aligns, more, wide };
    return { controls, lists: (next: typeof known) => Object.assign(known, next) };
}

export type Fields = ReturnType<typeof paragraphFields>['controls'];

type Ready = Extract<TextFacts, { kind: 'ready' }>['facts'];

/** The value a field shows: as the paragraph's reading has it, or as the document writes it. */
function valueOf(facts: Ready, state: EditorState) {
    const own = state.model.publishing?.written?.[DOCUMENT_STYLE] ?? {};
    return (field: string) => facts.values[field] || own[field] || '';
}

const weightOf = (spelled: string) =>
    spelled === 'true' ? '700' : spelled === 'false' ? '400' : spelled;

const bare = (spelled: string) => spelled.replace(/(pt|em)$/, '');

/** A field's value as written, in its unit without the unit's name; written nowhere, the field
 * stands empty with what the paragraph resolves to muted in it. */
function showNumber(f: KitNumberField, written: string, mixed: boolean, resolved = '') {
    const v = bare(written);
    if (mixed) f.setMixed(true);
    else if (f.value !== v) f.value = v;
    if (!mixed && !v) setAttribute(f.control, 'placeholder', bare(resolved));
}

function showWide(w: ReturnType<typeof wideFields>, ready: Ready, value: (f: string) => string) {
    const shown = (f: KitNumberField, name: string) =>
        showNumber(f, value(name), false, ready.effective[name]);
    shown(w.tracking, 'tracking');
    shown(w.before, 'space-before');
    shown(w.after, 'space-after');
    w.caps.value = value('caps').trim() || 'default';
    const hyphenate = ready.mixed.has('hyphenate') ? 'mixed' : ready.values.hyphenate === '1';
    if (w.hyphenate.checked !== hyphenate) w.hyphenate.checked = hyphenate;
}

/** Character style, enabled while there is text to style and the document names a style; with
 * no text selected, choosing one says to select some (the command's refusal). It does not follow
 * the formats' reading, which goes when the keyboard moves to the list itself. */
export function showCharacterStyle(c: Fields, state: EditorState) {
    const text = state.selection.subject.kind === 'text';
    c.wide.characterStyle.setDisabled(
        !text || c.wide.characterStyle.trigger.choices.length < 2,
        text ? 'The document has no named style' : 'Select text on the page to give it a style',
    );
}

/** Shows the reading's values; with none (no caret in text), the fields stand disabled. */
export function showFields(c: Fields, text: TextFacts | null, state: EditorState) {
    const ready = text?.kind === 'ready' && !text.facts.blocked ? text.facts : null;
    const why =
        text?.kind === 'note' ? text.text : (text?.kind === 'ready' && text.facts.blocked) || '';
    for (const d of [c.style, c.font, c.weight]) d.setDisabled(!ready, why);
    for (const f of [c.size, c.leading]) f.setDisabled(!ready);
    c.colour.setDisabled(!ready);
    writeDisabled(...[...c.aligns].map(([, b]) => b), c.more.trigger, !ready);
    for (const f of [c.wide.tracking, c.wide.before, c.wide.after]) f.setDisabled(!ready);
    c.wide.caps.setDisabled(!ready, why);
    writeDisabled(c.wide.hyphenate, !ready);
    showCharacterStyle(c, state);
    if (!ready) return;
    showWide(c.wide, ready, valueOf(ready, state));
    const value = valueOf(ready, state);
    // A paragraph of no style shows its kind where the list offers it (a heading of level 1 to
    // 3), as a word processor's list names Heading 2.
    const level = ready.counted?.element === 'heading' ? ready.counted.level : 0;
    const shown =
        ready.style === '' && level >= 1 && level <= 3
            ? `${KIND}insert.heading-${level}`
            : ready.style;
    c.style.value = shown;
    c.style.dataset.shown = shown ?? '';
    const resolved = ready.effective;
    c.font.value = family(value('font-family') || resolved['font-family'] || DEFAULT_FAMILY);
    c.weight.value = weightOf(value('font-weight') || resolved['font-weight'] || '400');
    for (const [f, name] of [
        [c.size, 'font-size'],
        [c.leading, 'leading'],
    ] as const)
        showNumber(f, value(name), ready.mixed.has(name), resolved[name]);
    c.colour.setSwatches(swatchesOf(state));
    c.colour.value = value('color') || 'black';
    const align = ready.values.align;
    for (const [v, b] of c.aligns) {
        const on = String(v === align);
        if (b.getAttribute('aria-pressed') !== on) b.setAttribute('aria-pressed', on);
    }
}

/** The lists' choices: the document's named styles; its families, then the catalogue's. */
export function listsOf(state: EditorState) {
    const graph = state.model.publishing?.graph;
    const own = graph?.fonts.length ? [...new Set(graph.fonts.map((f) => f.family))] : [];
    return {
        styles: graph?.styles.map((s) => s.id).filter(nameableStyle) ?? [],
        families: offeredFamilies(
            own.length ? own : [DEFAULT_FAMILY],
            state.session.catalogue,
            false,
        ),
    };
}
