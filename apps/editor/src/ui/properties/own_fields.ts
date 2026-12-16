// The options Properties for text writes on the caret's paragraph beside its composition fields
// (LANGUAGE §6): Character (its text properties), Paragraph's lengths, counts and choices, Keeps
// and breaks, Composition's hyphenation limits and Paragraph box (fill, its stroke and its rules
// above and below with their widths, corner, inset by side and width). Each is the Edit Style dialog's
// field of the same name, with a provenance mark whose Reset removes what the paragraph writes.
import { LENGTH_UNITS } from '../../edits/pages';
import type { StyleField } from '../../edits/style_fields';
import { checkField } from '../kit/check_field';
import { compactField, textField } from '../kit/field';
import { numberField } from '../kit/number_field';
import { paintField } from '../kit/paint_field';
import { selectField } from '../kit/select_field';
import { pairRow } from './field_commit';
import { insetSides } from './inset_sides';
import { type Bound, type FieldActions, binder } from './paragraph_fields';
import { OWN_FIELDS } from './paragraph_written';

/** The fields that share a row, two by two, each shown by its icon. */
const PAIRS = [
    ['font-size', 'tracking'],
    ['baseline-shift', 'caps'],
    ['start-indent', 'end-indent'],
    ['first-indent', 'leading'],
    ['space-before', 'space-after'],
] as const;
const ICONS: Readonly<Record<string, string>> = {
    'font-size': 'size',
    tracking: 'tracking',
    'baseline-shift': 'baselineShift',
    caps: 'caps',
    'start-indent': 'indStart',
    'end-indent': 'indEnd',
    'first-indent': 'indFirst',
    leading: 'leading',
    'space-before': 'spaceBefore',
    'space-after': 'spaceAfter',
};

const TEXT_UNITS = [...LENGTH_UNITS, 'em'];

/** The lengths shown as numbers in a unit, with steppers; any length may still be typed. */
const UNITS: Readonly<Record<string, { unit: string; step: number; placeholder?: string }>> = {
    'font-size': { unit: 'pt', step: 0.5 },
    // Their defaults hold everywhere; an indent's or a space's depends on the element.
    tracking: { unit: 'em', step: 0.01, placeholder: '0' },
    'baseline-shift': { unit: 'pt', step: 0.5, placeholder: '0' },
    'start-indent': { unit: 'pt', step: 1 },
    'end-indent': { unit: 'pt', step: 1 },
    'first-indent': { unit: 'pt', step: 1 },
    leading: { unit: 'pt', step: 0.5 },
    'space-before': { unit: 'pt', step: 1 },
    'space-after': { unit: 'pt', step: 1 },
};

/** The paints: a well and the document's swatches beside the paint as written. */
const PAINTS = new Set(['color', 'fill', 'stroke', 'rule-top', 'rule-bottom']);

/** The rows: a field after its pair's first shares that field's row. */
function paired(fields: HTMLElement[]) {
    const rows: HTMLElement[] = [];
    for (const field of fields) {
        const before = rows.at(-1);
        const pair = PAIRS.find(([, second]) => second === field.dataset.testKey);
        if (!before || !pair || pair[0] !== before.dataset.testKey) {
            rows.push(field);
            continue;
        }
        rows[rows.length - 1] = pairRow(before, field);
    }
    return rows;
}

/** Highlight, which Litryn does not yet write: shown disabled, saying so. */
function highlight() {
    const field = selectField({
        label: 'Highlight',
        choices: [{ value: 'none', label: 'None' }],
        value: 'none',
    });
    field.setDisabled(true);
    field.control.dataset.tooltip = 'Highlight: not yet available';
    return field.element;
}

/** A field's control: a choice when chosen, any other when committed. */
function control(spec: StyleField, commit: (value: string) => void) {
    if (spec.kind === 'check')
        return checkField({ label: spec.label, test: 'paragraph.field', onChange: commit });
    if (spec.choices) {
        // Empty while nothing writes it: the document's or the engine's value applies.
        return selectField({
            label: spec.label,
            test: 'paragraph.field',
            choices: [{ value: '', label: '', disabled: true }, ...spec.choices],
            placeholder: spec.placeholder,
            onChange: commit,
        });
    }
    if (PAINTS.has(spec.name))
        return paintField({
            label: spec.label,
            test: 'paragraph.field',
            placeholder: spec.placeholder,
            onCommit: commit,
        });
    if (spec.kind === 'count')
        return numberField({
            label: spec.label,
            test: 'paragraph.field',
            count: { min: spec.min!, max: spec.max },
            placeholder: spec.placeholder,
            anyEntry: true,
            onCommit: commit,
        });
    const length = UNITS[spec.name] ?? (spec.kind === 'length' ? { unit: 'pt', step: 1 } : null);
    if (length)
        return numberField({
            label: spec.label,
            test: 'paragraph.field',
            ...length,
            units: TEXT_UNITS,
            namesUnit: true,
            anyEntry: true,
            onCommit: commit,
        });
    return textField({
        label: spec.label,
        test: 'paragraph.field',
        placeholder: spec.placeholder,
        onCommit: commit,
    });
}

/** The fields of `section`, each bound with its mark; the inset's, one at a time by its side. */
export function ownFields(section: string, actions: FieldActions, bound: Bound[]) {
    const add = binder(actions, bound);
    const sides = insetSides({ test: 'paragraph.inset-side' });
    const fields = OWN_FIELDS.filter((spec) => spec.section === section).map((spec) => {
        const field = add(spec.name, spec.label, (commit) => control(spec, commit));
        field.element.dataset.testKey = spec.name;
        const icon = ICONS[spec.name];
        if (icon) compactField(field, { icon });
        sides.add(spec.name, field);
        return field.element;
    });
    // Highlight stands after Colour.
    const colour = fields.findIndex((f) => f.dataset.testKey === 'color');
    if (colour >= 0) fields.splice(colour + 1, 0, highlight());
    return paired(fields);
}
