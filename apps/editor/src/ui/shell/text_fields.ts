// The Text toolbar's fields (text_toolbar.ts): the paragraph's style, font, weight and size,
// its colour, alignment and leading, and the wide window's tracking, capitals, spaces and
// hyphenation. Each writes on the caret's paragraph (`paragraph.set`, `paragraph.set-style`) and
// shows the value in force from the paragraph reading, or stands disabled with the reason.
import type { TextFacts } from '../properties/paragraph_facts';
import { offeredFamilies } from '../../edits/fonts';
import { DOCUMENT_STYLE, nameableStyle } from '../../edits/styles';
import type { EditorState } from '../../state/slices';
import { setAttribute } from '../kit/dom';
import { writeDisabled } from '../kit/steady';
import { button } from '../kit/button';
import { colourWell } from '../kit/colour_well';
import { type DropdownChoice, dropdown } from '../kit/dropdown';
import { menuButton } from '../kit/menu';
import { type KitNumberField, numberField } from '../kit/number_field';
import { switchControl } from '../kit/switch';
import { swatchesOf } from '../properties/swatches';
import { type UiContext, runCommand } from './context';

/** The alignments as Properties' Alignment numbers them (composition_properties.ts). */
const ALIGNS = [
    ['0', 'alStart', 'Align start'],
    ['2', 'alCenter', 'Centre'],
    ['3', 'alEnd', 'Align end'],
    ['1', 'alJustify', 'Justify'],
] as const;
const MORE_ALIGNS = [
    ['4', 'Justify, last line centred'],
    ['5', 'Justify all lines'],
] as const;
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
/** The first family of a list as written: `Source Serif 4, Noto Serif Thai`. */
const family = (spelled: string) => spelled.split(',')[0]!.replace(/["']/g, '').trim();
/** The engine's family where nothing names one. */
const DEFAULT_FAMILY = 'Tinos';
/** The style, font and weight lists; each asks for its choices as it opens. */
function lists(ui: UiContext, document: () => string, set: (field: string, value: string) => void) {
    const known = { styles: [] as readonly string[], families: [] as readonly string[] };
    const style = dropdown({
        label: 'Paragraph style',
        test: 'toolbar.style',
        choices: () => [
            { value: '', label: NO_STYLE },
            ...known.styles.map((name) => ({ value: name, label: name })),
        ],
        onChange: (name) =>
            runCommand(ui, 'paragraph.set-style', { style: name, document: document() }),
    });
    const font = dropdown({
        label: 'Font',
        test: 'toolbar.font',
        choices: () => known.families.map((name) => ({ value: name, label: name })),
        onChange: (name) => set('font-family', name),
    });
    const weight = dropdown({
        label: 'Weight',
        test: 'toolbar.weight',
        choices: () => WEIGHTS,
        onChange: (value) => set('font-weight', value),
    });
    style.classList.add('text-toolbar__style');
    font.classList.add('text-toolbar__font');
    weight.classList.add('text-toolbar__weight');
    return { style, font, weight, known };
}

/** A length in points the toolbar writes on the caret's paragraph. */
function points(
    label: string,
    field: string,
    set: (field: string, value: string) => void,
    icon?: string,
) {
    const f = numberField({
        label,
        unit: 'pt',
        namesUnit: true,
        icon,
        compact: true,
        onCommit: (value) => set(field, value),
    });
    f.element.classList.add(icon ? 'text-toolbar__number--wide' : 'text-toolbar__number');
    return f;
}

/** The alignments the four buttons leave out, in a menu after them. */
function moreAligns(set: (field: string, value: string) => void) {
    const menu = menuButton({
        label: 'More alignments',
        icon: 'chevDown',
        iconOnly: true,
        variant: 'quiet',
        items: MORE_ALIGNS.map(([value, label]) => ({
            label,
            onSelect: () => set('align', value),
        })),
    });
    menu.classList.add('text-toolbar__more');
    menu.trigger.classList.add('text-toolbar__chevron');
    return menu;
}

/** The controls a wide window adds: character style, tracking, capitals, the spaces round the
 * paragraph and hyphenation. */
export function wideFields(set: (field: string, value: string) => void) {
    const characterStyle = dropdown({
        label: 'Character style',
        choices: () => [{ value: '', label: 'No character style' }],
    });
    characterStyle.setDisabled(true, 'Character style: not yet available');
    characterStyle.classList.add('text-toolbar__style');
    const tracking = numberField({
        label: 'Tracking',
        unit: 'em',
        namesUnit: true,
        icon: 'tracking',
        compact: true,
        step: 0.01,
        onCommit: (value) => set('tracking', value),
    });
    tracking.element.classList.add('text-toolbar__number--wide');
    const caps = dropdown({
        label: 'Capitals',
        icon: 'caps',
        test: 'toolbar.caps',
        choices: () => CAPS,
        onChange: (value) => set('caps', value),
    });
    caps.classList.add('text-toolbar__caps');
    const before = points('Space before', 'space-before', set, 'spaceBefore');
    const after = points('Space after', 'space-after', set, 'spaceAfter');
    const hyphenate = switchControl({
        label: 'Hyphenate',
        test: 'toolbar.hyphenate',
        onChange: (on) => set('hyphenate', on ? '1' : '0'),
    });
    return { characterStyle, tracking, caps, before, after, hyphenate };
}

/** The fields the toolbar writes on the caret's paragraph, and how each shows its value. */
export function paragraphFields(ui: UiContext, document: () => string) {
    const set = (field: string, value: string) =>
        runCommand(ui, 'paragraph.set', { field, value, document: document() });
    const { style, font, weight, known } = lists(ui, document, set);
    const size = points('Size', 'font-size', set);
    const leading = points('Leading', 'leading', set, 'leading');
    size.element.dataset.test = 'toolbar.size';
    leading.element.dataset.test = 'toolbar.leading';
    const colour = colourWell({
        label: 'Colour',
        kind: 'text',
        test: 'toolbar.colour',
        onChange: (value) => set('color', value ?? 'black'),
    });
    const aligns = ALIGNS.map(([value, icon, label]) => {
        const b = button({ label, icon, iconOnly: true, variant: 'quiet' });
        b.classList.add('text-toolbar__verb');
        b.addEventListener('pointerdown', (event) => event.preventDefault());
        b.addEventListener('click', () => set('align', value));
        return [value, b] as const;
    });
    const more = moreAligns(set);
    const wide = wideFields(set);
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
    if (!ready) return;
    showWide(c.wide, ready, valueOf(ready, state));
    const value = valueOf(ready, state);
    c.style.value = ready.style;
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
