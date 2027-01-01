// The rows Properties builds for an object's fields (a text frame's, a picture's, a drawn
// shape's): each a kit field that shows its value from the object's facts and writes its text
// through the section's `write`, one checked edit each. A length in any unit Litryn writes, led by
// its letter where two share a row; a paint as a paint field with the document's swatches; a
// choice, whose empty choice writes nothing.
import { say } from '../../messages/say';
import { setAttribute } from '../kit/dom';
import { compactField, type KitField, showRead } from '../kit/field';
import { type KitNumberField, numberField } from '../kit/number_field';
import { type KitPaintField, paintField } from '../kit/paint_field';
import type { DropdownChoice as Choice, KitChoice } from '../kit/dropdown';
import { type KitSelectField, selectField } from '../kit/select_field';
import { tooltip } from '../kit/tooltip';
import type { BoxCorner, BoxEdge } from '../../protocol';
import type { Marked } from './field_commit';
import { lengthField, widthField } from './length_field';

type Field = KitField<HTMLInputElement | KitChoice> & {
    value?: string;
    setChoices?: KitSelectField['setChoices'];
    setInForce?(value: string): void;
    setNone?(on: boolean): void;
    setMixed?(mixed: boolean): void;
};
/** A field's value, whether it stands for several that differ, the one in force where it is empty, why it cannot be set now, its tip, and for
 * a paint whether it may be None (it may unless said), from the object's facts. */
type Show<F> = (facts: F) => {
    value: string;
    mixed?: boolean;
    inForce?: string;
    off?: string;
    title?: string;
    none?: boolean;
    fromStyle?: boolean;
};
interface Bound<F> {
    /** The name it is written by, of a length or a number. */
    name?: string;
    length?: true;
    field: Field;
    show: Show<F>;
    choices?: (facts: F) => Choice[];
}
/** What a write names beside its field and text: an edge or corner, or a file's bytes. */
type Part = { edge?: BoxEdge; corner?: BoxCorner; png?: string };
/** A row's label and hook, and the letter or icon shown in place of its label. */
export type Spec = { label: string; test: string; lead?: string | { icon: string } };
type Choices<F> = Choice[] | ((facts: F) => Choice[]);
/** What the rows share: the fields shown, the write, and the corner and edge chosen. */
export interface Build<F> {
    bound: Bound<F>[];
    /** The paint fields, which list the document's swatches. */
    paints: KitPaintField[];
    write(name: string, field: Marked, value: string, part?: Part): void;
    corner: 'all' | BoxCorner;
    edge: BoxEdge;
    redraw(): void;
}

/** Choices labelled as their values read, `top-left` as Top left. */
export const titled = (values: readonly string[]) =>
    values.map((v) => ({
        value: v,
        label: v.charAt(0).toUpperCase() + v.slice(1).replace('-', ' '),
    }));
/** Shows a field's value from the facts, unless one it was given stands over it (`showRead`). */
export const showBound = <F>(bound: Bound<F>, facts: F) =>
    showRead(bound.field.control, () => showFacts(bound, facts));

function showFacts<F>({ field, show, choices }: Bound<F>, facts: F) {
    const {
        value,
        mixed,
        inForce,
        off = '',
        title = '',
        none = true,
        fromStyle = false,
    } = show(facts);
    // A shape drawn in Source is shown, never chosen.
    if (choices)
        field.setChoices?.(
            choices(facts).map((c) =>
                c.value === 'other' ? { ...c, disabled: say('properties.set-in-source') } : c,
            ),
        );
    if (mixed !== undefined) field.setMixed?.(mixed);
    if (field.value !== undefined) field.value = value;
    else if (field.control.value !== value) field.control.value = value;
    // Empty, a field shows the value the object comes to, muted.
    if (inForce !== undefined && field.setInForce) field.setInForce(inForce);
    else if (inForce !== undefined && field.control instanceof HTMLInputElement)
        setAttribute(field.control, 'placeholder', inForce);
    field.control.toggleAttribute('data-from-style', fromStyle);
    field.setNone?.(none);
    field.setDisabled(off);
    if (title) tooltip(field.control, title);
}

type LengthRow = <F>(
    b: Pick<Build<F>, 'write' | 'bound'>,
    name: string,
    spec: Spec,
    show: Show<F>,
) => HTMLElement;

const lengthRow =
    (made: typeof lengthField): LengthRow =>
    (b, name, spec, show) => {
        const field: KitNumberField = made(
            {
                label: spec.label,
                test: spec.test,
                onCommit: (value) => b.write(name, field, value),
            },
            () => b.bound.map((each) => (each.length && each.field.value) || ''),
        );
        if (spec.lead) compactField(field, spec.lead);
        b.bound.push({ field, show, name, length: true });
        return field.element;
    };

/** A length field, in any unit Litryn writes; and one that takes a share too, `20%`. */
export const length = lengthRow(lengthField);
export const lengthOrShare = lengthRow(widthField);

/** A paint: its well, its value as written (any paint the engine reads may be typed) and the
 * swatches. */
export function paint<F>(
    b: Build<F>,
    name: string,
    spec: Spec,
    show: Show<F>,
    part: () => Part = () => ({}),
) {
    const field: KitPaintField = paintField({
        label: spec.label,
        test: spec.test,
        placeholder: 'As written in Source',
        onCommit: (value) => b.write(name, field, value, part()),
    });
    b.bound.push({ field, show });
    b.paints.push(field);
    return field.element;
}

/** A number: whole within `count`, or in `unit`, shown after it, where a fraction does too. */
export function number<F>(
    b: Pick<Build<F>, 'write' | 'bound'>,
    name: string,
    spec: Spec & { unit?: string; count?: { min: number; max: number } },
    show: Show<F>,
) {
    const { unit, count } = spec;
    const field: KitNumberField = numberField({
        label: spec.label,
        test: spec.test,
        unit,
        count,
        namesUnit: !!unit,
        anyEntry: !!unit,
        onCommit: (value) => b.write(name, field, value),
    });
    b.bound.push({ field, show, name });
    return field.element;
}

/** A field in points. */
export function points<F>(
    b: Build<F>,
    spec: Spec,
    show: Show<F>,
    commit: (value: string, field: Field) => void,
) {
    const field = numberField({
        label: spec.label,
        unit: 'pt',
        test: spec.test,
        onCommit: (value) => commit(value, field),
    });
    b.bound.push({ field, show });
    return field.element;
}

/** A choice; its choices fixed, or read from the facts. */
export function choice<F>(
    b: Pick<Build<F>, 'bound' | 'write'>,
    spec: Spec,
    choices: Choices<F>,
    show: Show<F>,
    commit: (value: string, field: Field) => void,
) {
    const fixed = Array.isArray(choices);
    const field: Field = selectField({
        label: spec.label,
        test: spec.test,
        choices: fixed ? choices : [],
        onChange: (value) => commit(value, field),
    });
    if (spec.lead) compactField(field, spec.lead);
    b.bound.push({ field, show, ...(fixed ? {} : { choices }) });
    return field.element;
}

/** A box option chosen from a list; the empty choice writes nothing. */
export const option = <F>(
    b: Pick<Build<F>, 'bound' | 'write'>,
    name: string,
    spec: Spec,
    choices: Choices<F>,
    show: Show<F>,
    part: () => Part = () => ({}),
) =>
    choice(b, spec, choices, show, (value, field) => {
        if (value) b.write(name, field, value, part());
    });
