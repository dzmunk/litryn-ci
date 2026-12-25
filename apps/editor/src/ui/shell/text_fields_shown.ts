// What the Text toolbar's fields (text_fields.ts) show: the value in force from the paragraph
// reading, of the words selected or, at the page's caret, of the text typed next there, or why a
// field stands disabled; and what the lists offer. A value a field was given stands over a reading
// of what stood there before (kit `showRead`).
import type { TextFacts } from '../properties/paragraph_facts';
import { offeredFamilies } from '../../edits/fonts';
import { DOCUMENT_STYLE, nameableStyle } from '../../edits/styles';
import type { EditorState } from '../../state/slices';
import { setAttribute } from '../kit/dom';
import type { dropdown } from '../kit/dropdown';
import { showRead } from '../kit/field';
import type { KitNumberField } from '../kit/number_field';
import { writeDisabled } from '../kit/steady';
import { swatchesOf } from '../properties/swatches';
import { type Fields, KIND, type wideFields } from './text_fields';

/** The first family of a list as written: `Source Serif 4, Noto Serif Thai`. */
const family = (spelled: string) => spelled.split(',')[0]!.replace(/["']/g, '').trim();
/** The engine's family where nothing names one. */
const DEFAULT_FAMILY = 'Tinos';

type Ready = Extract<TextFacts, { kind: 'ready' }>['facts'];

/** The value a field shows: as the reading has it, or as the document writes it where the text
 * resolves to that. */
function valueOf(facts: Ready, state: EditorState) {
    const own = state.model.publishing?.written?.[DOCUMENT_STYLE] ?? {};
    const inForce = (field: string) =>
        !facts.mixed.has(field) && (facts.effective[field] ?? own[field]) === own[field];
    return (field: string) => facts.values[field] || (inForce(field) && own[field]) || '';
}

const weightOf = (spelled: string) =>
    spelled === 'true' ? '700' : spelled === 'false' ? '400' : spelled;

const bare = (spelled: string, unit: string) =>
    spelled.endsWith(unit) ? spelled.slice(0, -unit.length) : spelled;

/** A number's value as written, in its field's unit without the unit's name; written nowhere, or
 * as a share of the text's size in a field of points, it stands empty with what the text resolves
 * to muted in it. */
const showNumber = (...[f, ...read]: Parameters<typeof showLength>) =>
    showRead(f.control, () => showLength(f, ...read));

function showLength(f: KitNumberField, name: string, ready: Ready, value: (f: string) => string) {
    const mixed = ready.mixed.has(name);
    if (mixed !== f.element.hasAttribute('data-mixed') || (mixed && f.value)) f.setMixed(mixed);
    if (mixed) return;
    const unit = name === 'tracking' ? 'em' : 'pt';
    const resolved = ready.effective[name] ?? '';
    const spelled = value(name);
    const shown = unit === 'pt' && resolved && spelled.endsWith('em') ? '' : bare(spelled, unit);
    if (f.value !== shown) f.value = shown;
    if (!shown) setAttribute(f.control, 'placeholder', bare(resolved, unit));
}

/** Shows a list's choice, none where the text's differ (null). */
const showChoice = (list: ReturnType<typeof dropdown>, value: string | null) =>
    showRead(list.trigger, () => void (list.value = value));

/** A choice, null where the text's differ. */
const choiceOf = (ready: Ready, name: string, value: string) =>
    ready.mixed.has(name) ? null : value;

function showWide(w: ReturnType<typeof wideFields>, ready: Ready, value: (f: string) => string) {
    showNumber(w.tracking, 'tracking', ready, value);
    showNumber(w.before, 'space-before', ready, value);
    showNumber(w.after, 'space-after', ready, value);
    showChoice(w.caps, choiceOf(ready, 'caps', value('caps').trim() || 'default'));
    const hyphenate = ready.mixed.has('hyphenate') ? 'mixed' : ready.values.hyphenate === '1';
    showRead(w.hyphenate, () => {
        if (w.hyphenate.checked !== hyphenate) w.hyphenate.checked = hyphenate;
    });
}

/** Character style, enabled while there is text to style and the document names a style: the one
 * chosen at the page's caret for the text typed next, else none. It does not follow the formats'
 * reading, which goes when the keyboard moves to the list itself. */
export function showCharacterStyle(c: Fields, state: EditorState) {
    const text = state.selection.subject.kind === 'text';
    const chosen = state.model.paragraph?.caret?.chosen.find((format) => 'style' in format);
    c.wide.characterStyle.value = (text && chosen?.style) || '';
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
    const { characterStyle, tracking, caps } = c.wide;
    for (const f of [c.font, c.weight, c.size, c.colour, characterStyle, tracking, caps])
        f.setUse(ready.use);
    const value = valueOf(ready, state);
    showWide(c.wide, ready, value);
    // A paragraph of no style shows its kind where the list offers it (a heading of level 1 to
    // 3), as a word processor's list names Heading 2.
    const level = ready.counted?.element === 'heading' ? ready.counted.level : 0;
    const shown =
        ready.style === '' && level >= 1 && level <= 3
            ? `${KIND}insert.heading-${level}`
            : ready.style;
    showRead(c.style.trigger, () => {
        c.style.value = shown;
        c.style.dataset.shown = shown ?? '';
    });
    const inForce = (name: string) => value(name) || ready.effective[name];
    const named = family(inForce('font-family') || DEFAULT_FAMILY);
    showChoice(c.font, choiceOf(ready, 'font-family', named));
    showChoice(c.weight, choiceOf(ready, 'font-weight', weightOf(inForce('font-weight') || '400')));
    showNumber(c.size, 'font-size', ready, value);
    showNumber(c.leading, 'leading', ready, value);
    c.colour.setSwatches(swatchesOf(state));
    showRead(c.colour, () => {
        if (ready.mixed.has('color')) c.colour.setMixed(true);
        else c.colour.value = value('color') || 'black';
    });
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
