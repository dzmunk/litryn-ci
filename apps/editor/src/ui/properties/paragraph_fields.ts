// The fields Properties for text writes on the caret's paragraph (LANGUAGE §6): Paragraph's
// alignment and direction, and Composition's hyphenation, word, letter and glyph ranges, optical
// margins with their protrusion amounts and line-breaking penalties. Each has a provenance mark saying where its value comes
// from; its menu's Reset removes what this paragraph writes.
import { type KitField, type KitTextField } from '../kit/field';
import { numberField } from '../kit/number_field';
import { type KitProvenance, provenance } from '../kit/provenance';
import { selectField } from '../kit/select_field';
import { sliderNumber } from '../kit/slider_number';
import {
    ALIGNMENTS,
    HYPHEN_PENALTY_ENDS,
    OFF_ON,
    PARTS,
    part,
    rangeRow,
} from './composition_properties';
import type { Marked } from './field_commit';
import type { ParagraphField } from './paragraph_facts';
import { amountsField } from './protrusion_amounts';

type Field = KitField<HTMLInputElement | HTMLSelectElement> & { value?: string };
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

const DIRECTIONS = [
    { value: '0', label: 'From its text' },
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
        selectField({
            label: 'Alignment',
            test: 'paragraph.alignment',
            choices: ALIGNMENTS,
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
    // Written only as left to right or right to left (LANGUAGE §6).
    direction.control.options[0]!.disabled = true;
    return [align.element, direction.element];
}

/** Composition: hyphenation, the ranges, optical margins and the penalties. */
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

export function compositionFields(actions: FieldActions, bound: Bound[]) {
    const add = binder(actions, bound);
    const hyphenate = add('hyphenate', 'Hyphenation', (onChange) =>
        selectField({
            label: 'Hyphenation',
            test: 'paragraph.hyphenation',
            choices: OFF_ON('Auto'),
            onChange,
        }),
    );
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
    const penalty = (name: ParagraphField, label: string, slider = false) => {
        const field = add(name, label, (onCommit) =>
            slider
                ? sliderNumber({
                      label,
                      step: 10,
                      test: 'paragraph.value',
                      ...HYPHEN_PENALTY_ENDS,
                      onCommit,
                  })
                : numberField({ label, step: 10, test: 'paragraph.value', onCommit }),
        );
        field.element.dataset.testKey = name;
        return field.element;
    };
    return [
        hyphenate.element,
        ...rows,
        ...opticalEdges(add),
        penalty('scoring.line-penalty', 'Line penalty'),
        penalty('scoring.auto-hyphen-penalty', 'Hyphen penalty', true),
    ];
}

/** Shows a field's value, mixed state and provenance; a field being edited keeps its text. */
const isCheck = (e: HTMLElement) => e instanceof HTMLInputElement && e.type === 'checkbox';

export function showField(bound: Bound, value: string, mixed: boolean) {
    const { field } = bound;
    // A checkbox holds no typing in progress: it shows the value read even while focused.
    if (document.activeElement !== field.control || isCheck(field.control)) {
        if (field.value !== undefined) (field as KitTextField).value = value;
        else field.control.value = value;
    }
    field.setMixed(mixed);
}
