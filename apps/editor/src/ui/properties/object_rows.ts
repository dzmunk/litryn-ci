// The rows of a text frame's Properties sections (object_properties.ts): each a kit field that
// shows its value from the frame's facts and writes its text through the section's `write`,
// one checked edit each. Position and size and the columns stand two to a row, each led by its
// letter or icon; a paint is a paint field with the document's swatches. A box option chosen from
// a list writes nothing for the empty choice;
// Radius and the Edge fields show the corner and the edge chosen beside them.
import { say } from '../../messages/say';
import { make } from '../kit/dom';
import { type KitField, compactField } from '../kit/field';
import { numberField } from '../kit/number_field';
import { type KitPaintField, paintField } from '../kit/paint_field';
import type { Choice } from '../kit/segmented';
import type { KitChoice } from '../kit/dropdown';
import { type KitSelectField, selectField } from '../kit/select_field';
import { switchControl } from '../kit/switch';
import { LENGTH_UNITS } from '../../edits/pages';
import type { FrameProperty } from '../../edits/object_fields';
import type { BoxCorner, BoxEdge } from '../../protocol';
import { type Marked, pairRow } from './field_commit';
import { CORNERS, EDGES, type FrameFacts } from './object_facts';

type Field = KitField<HTMLInputElement | KitChoice> & {
    value?: string;
    setChoices?: KitSelectField['setChoices'];
};
/** A field's value, whether it is off and its tip, from the frame's facts. */
type Show = (facts: FrameFacts) => { value: string; off?: boolean; title?: string };
interface Bound {
    field: Field;
    show: Show;
    choices?: (facts: FrameFacts) => Choice[];
}
type Part = { edge?: BoxEdge; corner?: BoxCorner };
/** A row's label and hook, and the letter or icon shown in place of its label. */
type Spec = { label: string; test: string; lead?: string | { icon: string } };
type Choices = Choice[] | ((facts: FrameFacts) => Choice[]);
/** What the rows share: the fields shown, the write, and the corner and edge chosen. */
export interface Build {
    bound: Bound[];
    /** The paint fields, which list the document's swatches. */
    paints: KitPaintField[];
    write(name: FrameProperty, field: Marked, value: string, part?: Part): void;
    corner: 'all' | BoxCorner;
    edge: BoxEdge;
    redraw(): void;
}

/** Choices labelled as their values read, `top-left` as Top left. */
const titled = (values: readonly string[]) =>
    values.map((v) => ({
        value: v,
        label: v.charAt(0).toUpperCase() + v.slice(1).replace('-', ' '),
    }));
const VERTICAL = titled(['top', 'center', 'bottom', 'justify']);
const FIRST_BASELINE: Choice[] = [
    ...titled(['ascent', 'cap-height']),
    { value: 'x-height', label: 'x-height' },
    ...titled(['leading']),
    { value: 'length', label: 'Fixed' },
];
const PATH_SIDE = titled(['top', 'bottom']);
const PATH_ALIGN = titled(['baseline', 'center', 'ascender', 'descender']);
const PATH_EFFECT: Choice[] = [
    { value: 'rainbow', label: 'Rainbow' },
    { value: 'skew', label: 'Skew' },
    { value: 'ribbon', label: 'Ribbon' },
    { value: 'stair', label: 'Stair' },
    { value: 'gravity', label: 'Gravity' },
];
const WHICH_CORNER: Choice[] = [{ value: 'all', label: 'All' }, ...titled(CORNERS)];
const CHOOSE: Choice = { value: '', label: 'Choose…' };

/** Shows a field's value from the facts; a field being edited keeps its text. */
export function showBound({ field, show, choices }: Bound, facts: FrameFacts) {
    const { value, off = false, title = '' } = show(facts);
    // A shape drawn in Source is shown, never chosen.
    if (choices)
        field.setChoices?.(choices(facts).map((c) => ({ ...c, disabled: c.value === 'other' })));
    if (document.activeElement !== field.control) {
        if (field.value !== undefined) field.value = value;
        else field.control.value = value;
    }
    field.setDisabled(off);
    field.control.title = title;
}

/** A length field, in any unit Litryn writes. */
function length(b: Build, name: FrameProperty, spec: Spec, show: Show) {
    const field = numberField({
        label: spec.label,
        units: LENGTH_UNITS,
        test: spec.test,
        onCommit: (value) => b.write(name, field, value),
    });
    if (spec.lead) compactField(field, spec.lead);
    b.bound.push({ field, show });
    return field.element;
}

/** A paint: its well, its value as written (any paint the engine reads may be typed) and the
 * swatches. */
function paint(
    b: Build,
    name: FrameProperty,
    spec: Spec,
    show: Show,
    part: () => Part = () => ({}),
) {
    const field: KitPaintField = paintField({
        label: spec.label,
        test: spec.test,
        placeholder: 'As written in Source',
        onCommit: (value) => value && b.write(name, field, value, part()),
    });
    b.bound.push({ field, show });
    b.paints.push(field);
    return field.element;
}

/** A field in points. */
function points(b: Build, spec: Spec, show: Show, commit: (value: string, field: Field) => void) {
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
function choice(
    b: Build,
    spec: Spec,
    choices: Choices,
    show: Show,
    commit: (value: string, field: Field) => void,
) {
    const fixed = Array.isArray(choices);
    const field: Field = selectField({
        label: spec.label,
        test: spec.test,
        choices: fixed ? choices : [],
        onChange: (value) => commit(value, field),
    });
    b.bound.push({ field, show, ...(fixed ? {} : { choices }) });
    return field.element;
}

/** A box option chosen from a list; the empty choice writes nothing. */
const option = (
    b: Build,
    name: FrameProperty,
    spec: Spec,
    choices: Choices,
    show: Show,
    part: () => Part = () => ({}),
) =>
    choice(b, spec, choices, show, (value, field) => {
        if (value) b.write(name, field, value, part());
    });

export const positionRows = (b: Build) => [
    pairRow(
        length(b, 'x', { label: 'X', test: 'frame.x', lead: 'X' }, (f) => ({
            value: f.lengths.x,
        })),
        length(b, 'y', { label: 'Y', test: 'frame.y', lead: 'Y' }, (f) => ({
            value: f.lengths.y,
            off: f.grow === 'up',
        })),
    ),
    pairRow(
        length(b, 'width', { label: 'Width', test: 'frame.width', lead: 'W' }, (f) => ({
            value: f.lengths.width,
            off: f.shaped,
        })),
        length(b, 'height', { label: 'Height', test: 'frame.height', lead: 'H' }, (f) => ({
            value: f.lengths.height,
            off: f.shaped || !!f.grow,
            title: f.grow ? say('publishing.height-grows', { direction: f.grow }) : '',
        })),
    ),
];

/** Columns, gutter, Balance columns and a column rule, which shows no current value: a paint's
 * name writes `column-rule: name`. */
export function columnRows(b: Build) {
    const columns = numberField({
        label: 'Columns',
        test: 'frame.columns',
        onCommit: (value) => b.write('columns', columns, value),
    });
    compactField(columns, { icon: 'columns' });
    b.bound.push({ field: columns, show: (f) => ({ value: f.columns }) });
    const balance = switchControl({
        label: 'Balance columns',
        test: 'frame.column-balance',
        onChange: (on) =>
            b.write('column-balance', { element: balance, control: balance }, String(on)),
    });
    const gutter = { label: 'Gutter', test: 'frame.gutter', lead: { icon: 'gutter' } };
    const rows = [
        pairRow(
            columns.element,
            length(b, 'gutter', gutter, (f) => ({ value: f.lengths.gutter })),
        ),
        balance,
        option(
            b,
            'column-rule',
            { label: 'Column rule', test: 'frame.column-rule' },
            (f) => [CHOOSE, ...(f.box?.paints ?? [])],
            (f) => ({ value: '', off: !f.box }),
        ),
    ];
    return { rows, show: (f: FrameFacts) => void (balance.checked = f.balance) };
}

/** The inset, where the text stands in its box, and where its first baseline stands. */
export function insetRows(b: Build) {
    const fixed = points(
        b,
        { label: 'Fixed at', test: 'frame.first-baseline-length' },
        (f) => ({ value: f.firstBaselineLength, off: f.along || f.firstBaseline !== 'length' }),
        (value, field) => b.write('first-baseline', field, value),
    );
    return [
        length(b, 'inset', { label: 'Inset', test: 'frame.inset' }, (f) => ({
            value: f.lengths.inset,
        })),
        option(
            b,
            'vertical-align',
            { label: 'Vertical align', test: 'frame.vertical-align' },
            VERTICAL,
            (f) => ({ value: f.verticalAlign, off: f.along }),
        ),
        choice(
            b,
            { label: 'First baseline', test: 'frame.first-baseline' },
            FIRST_BASELINE,
            (f) => ({ value: f.firstBaseline, off: f.along }),
            (value, field) =>
                b.write(
                    'first-baseline',
                    field,
                    value === 'length' ? fixed.querySelector('input')!.value : value,
                ),
        ),
        fixed,
    ];
}

/** What it takes from its object style (LANGUAGE §6), which a change here makes its own; fill,
 * stroke and its width, and the corners. */
export function paintRows(b: Build) {
    const box = (f: FrameFacts) => f.box;
    const styled = make('p', 'properties__note');
    styled.dataset.test = 'frame.styled';
    const show = (f: FrameFacts) => {
        const from = f.box?.styled ?? [];
        styled.textContent = from.length
            ? say('publishing.frame-styled', { fields: from.join(', ') })
            : '';
        styled.hidden = !from.length;
    };
    const rows = [
        styled,
        paint(b, 'fill', { label: 'Fill', test: 'frame.fill' }, (f) => ({
            value: box(f)?.fill ?? 'none',
            off: !box(f),
        })),
        paint(b, 'stroke', { label: 'Stroke', test: 'frame.stroke' }, (f) => ({
            value: box(f)?.stroke ?? 'none',
            off: !box(f) || box(f)!.strokeOff,
        })),
        points(
            b,
            { label: 'Stroke width', test: 'frame.stroke-width' },
            (f) => ({ value: box(f)?.strokeWidth ?? '1', off: !box(f) || box(f)!.widthOff }),
            (value, field) => b.write('stroke-width', field, value),
        ),
        choice(
            b,
            { label: 'Corners', test: 'frame.corner-which' },
            WHICH_CORNER,
            () => ({ value: b.corner }),
            (value) => {
                b.corner = value as Build['corner'];
                b.redraw();
            },
        ),
        points(
            b,
            { label: 'Radius', test: 'frame.corner' },
            (f) => {
                const k = CORNERS.indexOf(b.corner as BoxCorner);
                return {
                    value: k < 0 ? (box(f)?.corner ?? '0') : (box(f)?.corners[k] ?? '0'),
                    off: !box(f),
                };
            },
            (value, field) =>
                b.write('corner', field, value, b.corner === 'all' ? {} : { corner: b.corner }),
        ),
    ];
    return { rows, show };
}

/** One edge of a stroke by edge: which, its paint and its width. */
export function edgeRows(b: Build) {
    const shown = (f: FrameFacts) => f.box?.edges[b.edge];
    return [
        choice(
            b,
            { label: 'Edge', test: 'frame.edge' },
            titled(EDGES),
            () => ({ value: b.edge }),
            (value) => {
                b.edge = value as BoxEdge;
                b.redraw();
            },
        ),
        paint(
            b,
            'edge-paint',
            { label: 'Edge stroke', test: 'frame.edge-paint' },
            (f) => ({ value: shown(f)?.paint ?? 'none', off: !shown(f) || shown(f)!.named }),
            () => ({ edge: b.edge }),
        ),
        points(
            b,
            { label: 'Edge width', test: 'frame.edge-width' },
            (f) => {
                const e = shown(f);
                return { value: e?.width ?? '1', off: !e || e.named || e.paint === 'none' };
            },
            (value, field) => b.write('edge-width', field, value, { edge: b.edge }),
        ),
    ];
}

/** Its shape, and for text along a path, its side, alignment and effect. */
export const shapeRows = (b: Build) => [
    option(
        b,
        'shape',
        { label: 'Shape', test: 'frame.shape' },
        (f) => f.shapes,
        (f) => ({ value: f.shape }),
    ),
    option(b, 'path-side', { label: 'Path side', test: 'frame.path-side' }, PATH_SIDE, (f) => ({
        value: f.pathSide,
        off: !f.along,
    })),
    option(b, 'path-align', { label: 'Path align', test: 'frame.path-align' }, PATH_ALIGN, (f) => ({
        value: f.pathAlign,
        off: !f.along,
    })),
    option(
        b,
        'path-effect',
        { label: 'Path effect', test: 'frame.path-effect' },
        PATH_EFFECT,
        (f) => ({ value: f.pathEffect, off: !f.along }),
    ),
];
