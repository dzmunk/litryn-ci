// The Numbering section of Properties for text (LANGUAGE §8 "Counters"): with the caret in a
// numbered element (a heading, a figure's caption, a table's cell, a note, an equation), the same
// fields for every kind. Numbering, Restart at, Label style and a note's Mark style are its
// kind's, written into the kind's `for:` style (or a new one); in a caption, Label separator is
// its `for: \caption` style's. This one's numbering, Start here at and Style are the element's
// own, written on it. An empty field removes the option, as Reset does.
import { listShown } from '../../edits/list_change';
import type { CountedReading } from '../../protocol';
import { textField, typingIn } from '../kit/field';
import { selectField } from '../kit/select_field';
import type { Origin } from '../kit/provenance';
import { make } from '../kit/dom';
import { type Bound, type FieldActions, binder } from './paragraph_fields';

/** The numbered element round the paragraph as Properties shows it. */
export interface CountedFacts {
    element: CountedReading['element'];
    /** A heading's level; zero for the others. */
    level: number;
    /** What the kind's fields number: "level 2 headings", "plates", "footnotes". */
    of: string;
    number: string;
    values: Record<string, string>;
    origins: Record<string, { origin: Origin; source: string }>;
    /** Each option as written, for the shared-value links, and where its value starts. */
    written: Record<string, string>;
    starts: Record<string, number>;
    /** Whether the paragraph is a caption, whose separator Label separator shows. */
    caption: boolean;
}

const PLURALS: Record<CountedReading['element'], string> = {
    heading: 'headings',
    figure: 'figures',
    table: 'tables',
    footnote: 'footnotes',
    endnote: 'endnotes',
    equation: 'equations',
};

/** What a counted reading's kind fields number. */
function kindOf(counted: CountedReading) {
    if (counted.element === 'heading') return `level ${counted.level} headings`;
    if (counted.element === 'figure' && counted.kind) return `${counted.kind}s`;
    return PLURALS[counted.element];
}

/** A `reset-at:` as written, as the Restart at field shows it: `none`, or a heading level. */
function resetShown(written: string | null) {
    const text = (written ?? '').trim();
    if (text === 'none') return 'none';
    return /^\\heading\(\s*level\s*:\s*([1-6])\s*\)$/.exec(text)?.[1] ?? '';
}

/** A `label-separator:` String as written, as its field shows it: its text. */
function separatorShown(written: string) {
    try {
        const text: unknown = JSON.parse(written);
        return typeof text === 'string' ? text : written;
    } catch {
        return written;
    }
}

/** A caption's separator, its `for: \caption` style's, shown as its text. */
function captionFacts(facts: CountedFacts, caption: CountedReading['caption']) {
    const separator = caption?.find(([name]) => name === 'label-separator');
    const spelled = separator?.[1] ?? null;
    facts.caption = caption !== null;
    facts.values['counted.label-separator'] = spelled ? separatorShown(spelled) : '';
    if (spelled) facts.written['counted.label-separator'] = spelled;
    if (separator?.[2] !== undefined) facts.starts['counted.label-separator'] = separator[2];
    facts.origins['counted.label-separator'] = spelled
        ? { origin: 'overridden', source: 'the style for captions' }
        : { origin: 'default', source: 'a full stop and a space' };
}

/** The facts of a reading's numbered element, or null when the paragraph stands in none. */
export function countedFacts(counted: CountedReading | null): CountedFacts | null {
    if (!counted) return null;
    const of = kindOf(counted);
    const own = new Map(counted.own.map(([name, value]) => [name, value]));
    const style = new Map((counted.style ?? []).map(([name, value]) => [name, value]));
    const at = (options: CountedReading['own'] | null, field: string) =>
        options?.find(([name]) => name === field)?.[2];
    const facts: CountedFacts = {
        element: counted.element,
        level: counted.level,
        of,
        number: counted.number,
        values: {},
        origins: {},
        written: {},
        starts: {},
        caption: false,
    };
    const mark = (name: string, options: CountedReading['own'] | null, field: string) => {
        const start = at(options, field);
        if (start !== undefined) facts.starts[name] = start;
    };
    const kind = (name: string, field: string, shown: (v: string | null) => string) => {
        const written = style.get(field) ?? null;
        facts.values[name] = shown(written);
        if (written) facts.written[name] = written;
        mark(name, counted.style, field);
        facts.origins[name] = written
            ? { origin: 'overridden', source: `the style for ${of}` }
            : { origin: 'default', source: `none written for ${of}` };
    };
    kind('counted.numbering', 'numbering', listShown);
    kind('counted.reset-at', 'reset-at', resetShown);
    kind('counted.mark-style', 'mark-style', (v) => (v ?? '').trim());
    kind('counted.label-style', 'label-style', (v) => (v ?? '').trim());
    captionFacts(facts, counted.caption);
    for (const [name, field] of [
        ['counted.own-numbering', 'numbering'],
        ['counted.start', 'start'],
    ] as const) {
        const written = own.get(field) ?? null;
        facts.values[name] = listShown(written);
        if (written) facts.written[name] = written;
        mark(name, counted.own, field);
        facts.origins[name] = written
            ? { origin: 'overridden', source: 'this one' }
            : { origin: 'inherited', source: `the numbering of ${of}` };
    }
    const written = own.get('style') ?? null;
    facts.values['counted.style'] = (written ?? '').trim();
    if (written) facts.written['counted.style'] = written;
    facts.origins['counted.style'] = written
        ? { origin: 'overridden', source: 'this one' }
        : { origin: 'default', source: `the styles for ${of}` };
    return facts;
}

const RESETS = [
    { value: '', label: 'Default' },
    { value: 'none', label: 'Never' },
    ...[1, 2, 3, 4, 5, 6].map((level) => ({
        value: String(level),
        label: `At level ${level} headings`,
    })),
];

/** A Numbering text field, committed on Enter. */
const text = (label: string, placeholder: string) => (commit: (value: string) => void) =>
    textField({ label, test: 'paragraph.numbering-field', placeholder, onCommit: commit });

/** The Numbering section's fields, each bound with its mark, after a line naming what the kind's
 * fields number. */
export function countedFields(actions: FieldActions, bound: Bound[]) {
    const add = binder(actions, bound);
    const of = make('p', 'properties__note');
    of.dataset.test = 'paragraph.numbering-of';
    const fields = [
        add(
            'counted.numbering',
            'Numbering',
            text('Numbering', 'arabic, roman, alpha or "Figure {n}"'),
        ),
        add('counted.reset-at', 'Restart at', (onChange) =>
            selectField({
                label: 'Restart at',
                test: 'paragraph.numbering-field',
                choices: RESETS,
                onChange,
            }),
        ),
        add('counted.mark-style', 'Mark style', text('Mark style', "a style's name")),
        add('counted.label-style', 'Label style', text('Label style', "a style's name")),
        add('counted.label-separator', 'Label separator', text('Label separator', '". "')),
        add(
            'counted.own-numbering',
            "This one's numbering",
            text("This one's numbering", 'as the others'),
        ),
        add('counted.start', 'Start here at', text('Start here at', 'continue')),
        add('counted.style', 'Style', (onChange) =>
            selectField({
                label: 'Style',
                test: 'paragraph.numbering-field',
                choices: [{ value: '', label: 'None' }],
                onChange,
            }),
        ),
    ];
    for (const field of fields)
        field.element.dataset.testKey = bound.find((b) => b.field === field)!.name.slice(8);
    return [of, ...fields.map((field) => field.element)];
}

/** Shows what the kind's fields number, Mark style only for a note, and Style offering the
 * document's named `styles` (and the element's own, should no style have it). */
export function showCounted(
    section: HTMLElement,
    bound: readonly Bound[],
    counted: CountedFacts,
    styles: readonly string[],
) {
    const of = section.querySelector<HTMLElement>('[data-test="paragraph.numbering-of"]');
    const text = `${counted.number ? `${counted.number} · ` : ''}numbering of ${counted.of}`;
    if (of && of.textContent !== text) of.textContent = text;
    for (const b of bound) {
        if (b.name === 'counted.mark-style')
            b.field.element.hidden =
                counted.element !== 'footnote' && counted.element !== 'endnote';
        if (b.name === 'counted.label-separator') b.field.element.hidden = !counted.caption;
        if (b.name !== 'counted.style') continue;
        const own = counted.values['counted.style'] ?? '';
        const names = own && !styles.includes(own) ? [...styles, own] : styles;
        const select = b.field.control;
        b.field.setChoices?.([
            { value: '', label: 'None' },
            ...names.map((n) => ({ value: n, label: n })),
        ]);
        if (!typingIn(select) && select.value !== own) select.value = own;
    }
}
