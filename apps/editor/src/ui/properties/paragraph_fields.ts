// The composition fields Properties for text writes on the caret's paragraph (LANGUAGE §6):
// Paragraph's alignment and direction, Hyphenation's penalty ("Better spacing ↔ Fewer hyphens")
// and Justification's word, letter and glyph ranges, optical margins with their protrusion amounts
// and line penalty ("Better spacing ↔ Fewer lines"). Each has a provenance mark saying where its value comes from; its
// menu's Reset removes what this paragraph writes.
import { setAttribute } from '../kit/dom';
import { type KitField, type KitTextField, typingIn } from '../kit/field';
import { type KitProvenance, provenance } from '../kit/provenance';
import { type KitSelectField, selectField } from '../kit/select_field';
import type { KitPaintField } from '../kit/paint_field';
import { segmentedField } from '../kit/segmented';
import { sliderNumber } from '../kit/slider_number';
import {
    ALIGNMENTS,
    HYPHEN_PENALTY_ENDS,
    LINE_PENALTY_ENDS,
    OFF_ON,
    PARTS,
    part,
    rangeRow,
} from './composition_properties';
import type { Marked } from './field_commit';
import type { ParagraphField } from './paragraph_facts';
import { amountsField } from './protrusion_amounts';

type Field = KitField<HTMLElement & { value: string | null; disabled: boolean }> & {
    value?: string;
    setChoices?: KitSelectField['setChoices'];
    setInForce?: KitSelectField['setInForce'];
    setSwatches?: KitPaintField['setSwatches'];
};
export interface Bound {
    /** A composition field's name, or an option's. */
    readonly name: string;
    readonly field: Field;
    readonly origin: KitProvenance;
}
/** What a field does when committed or reset. */
export interface FieldActions {
    write(name: string, field: Marked, value: string): void;
    reset(name: string, field: Marked): void;
}

/** Each alignment's value and icon, in the order the icons stand. (Integer-like keys would sort
 * an object's entries, so this is a list.) */
const ALIGN_ICONS = [
    ['0', 'alStart'],
    ['2', 'alCenter'],
    ['3', 'alEnd'],
    ['1', 'alJustify'],
    ['4', 'alCJustify'],
    ['5', 'alFull'],
] as const;

/** Written only as left to right or right to left (LANGUAGE §6). */
const DIRECTIONS = [
    { value: '0', label: 'From its text', disabled: true },
    { value: '1', label: 'Left to right' },
    { value: '2', label: 'Right to left' },
];

/** A field's provenance mark, tied to it by the field's name. */
function originOf(name: string, label: string, reset: () => void) {
    const mark = provenance({
        test: 'properties.origin',
        origin: 'default',
        source: "the engine's default",
        field: label,
        resetTest: 'properties.reset',
        onReset: reset,
    });
    mark.dataset.testKey = name;
    return mark;
}

/** The fields, each added to `bound` with its mark. */
export function binder(actions: FieldActions, bound: Bound[]) {
    return <F extends Field>(
        name: string,
        label: string,
        create: (commit: (value: string) => void) => F,
    ) => {
        const field: F = create((value) => actions.write(name, field, value));
        const origin = originOf(name, label, () => actions.reset(name, field));
        field.row.append(origin);
        bound.push({ name, field, origin });
        return field;
    };
}

/** Paragraph: alignment and direction. */
export function paragraphFields(actions: FieldActions, bound: Bound[]) {
    const add = binder(actions, bound);
    const align = add('align', 'Alignment', (onChange) =>
        segmentedField({
            label: 'Alignment',
            test: 'paragraph.alignment',
            choices: ALIGN_ICONS.map(([value, icon]) => ({
                value,
                icon,
                label: ALIGNMENTS[Number(value)]!.label,
            })),
            value: null,
            onChange,
        }),
    );
    const direction = add('direction', 'Direction', (onChange) =>
        selectField({
            label: 'Direction',
            test: 'paragraph.direction',
            choices: DIRECTIONS,
            onChange,
        }),
    );
    return [align.element, direction.element];
}

/** A penalty as a slider between what its ends mean. */
function penalty(
    add: ReturnType<typeof binder>,
    name: ParagraphField,
    label: string,
    ends: { max: number; low: string; high: string },
) {
    const field = add(name, label, (onCommit) =>
        sliderNumber({ label, step: 10, test: 'paragraph.value', ...ends, onCommit }),
    );
    field.element.dataset.testKey = name;
    return field.element;
}

/** Hyphenation's composition field: the hyphen penalty. Hyphenation itself is the section's
 * Enabled switch. */
export function hyphenationFields(actions: FieldActions, bound: Bound[]) {
    const add = binder(actions, bound);
    return [penalty(add, 'scoring.auto-hyphen-penalty', 'Hyphen penalty', HYPHEN_PENALTY_ENDS)];
}

/** Optical margin alignment, and its own hangs for the characters it lists, before the face's and
 * microtype's. */
function opticalEdges(add: ReturnType<typeof binder>) {
    const protrusion = add('protrusion', 'Optical margin alignment', (onChange) =>
        selectField({
            label: 'Optical margin alignment',
            test: 'paragraph.toggle',
            choices: OFF_ON('On'),
            onChange,
        }),
    );
    protrusion.element.dataset.testKey = 'protrusion';
    const amounts = add('protrusion-amounts', 'Protrusion amounts', (onCommit) =>
        amountsField({ label: 'Protrusion amounts', test: 'paragraph.amounts', onCommit }),
    );
    amounts.element.dataset.testKey = 'protrusion-amounts';
    return [protrusion.element, amounts.element];
}

/** Justification: the ranges, optical margins and the line penalty. */
export function justificationFields(actions: FieldActions, bound: Bound[]) {
    const add = binder(actions, bound);
    const rows = ['Word spacing', 'Letter spacing', 'Glyph scaling'].map((range) =>
        rangeRow(
            range,
            PARTS.filter((p) => p.range === range).map((p) => {
                const field = add(
                    p.name as ParagraphField,
                    `${range} ${p.label.toLowerCase()}`,
                    (commit) => part(p, commit, { test: 'paragraph.value' }),
                );
                field.element.dataset.testKey = p.name;
                return field;
            }),
        ),
    );
    return {
        top: [...rows, ...opticalEdges(add)],
        // At the foot of the section, below its rarer fields.
        foot: [penalty(add, 'scoring.line-penalty', 'Line penalty', LINE_PENALTY_ENDS)],
    };
}

/** Shows a field's value, mixed state and provenance; a field being edited keeps its text. */
const isCheck = (e: HTMLElement) => e instanceof HTMLInputElement && e.type === 'checkbox';

export function showField(bound: Bound, value: string, mixed: boolean, inForce = '') {
    const { field } = bound;
    if (!typingIn(field.control)) {
        if (field.value !== undefined) (field as KitTextField).value = value;
        else if (field.control.value !== value) field.control.value = value;
    }
    field.setMixed(mixed);
    // Empty, a field shows the value the document gives it, muted (a number in its unit bare).
    field.setInForce?.(inForce);
    const control = field.control;
    if (!mixed && inForce && control instanceof HTMLInputElement && !isCheck(control)) {
        const unit = control.parentElement?.querySelector('.kit-field__unit')?.textContent;
        // A name written quoted (a font family) shows without its quotes.
        const plain = inForce.replace(/^"(.*)"$/, '$1');
        setAttribute(
            control,
            'placeholder',
            unit && plain.endsWith(unit) ? plain.slice(0, -unit.length) : plain,
        );
    }
}
