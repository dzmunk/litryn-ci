// What Properties writes on a selected object (LANGUAGE §5): each field's text, planned as the one
// checked change the session makes of it, or the reason the text is refused before the session
// sees it. A text frame's geometry and columns, and the options of its box (a frame's or a
// rectangle's own paint, corners, edges, shape and text on a path) each change one option, one
// Undo step.
import { say } from '../messages/say';
import type {
    BoxCorner,
    BoxEdge,
    BoxField,
    BoxPaint,
    ExactInches,
    FrameField,
    FrameInches,
    PublishingChange,
    PublishingState,
} from '../protocol';
import { FRAME_FIELDS } from '../../host/protocol_constants.mjs';
import { colorOf, paintOf } from './paint_values';
import { boxRefusal, clearablePart, styledPart } from './box_parts';
import { objectKey } from './geometry';
import { MOST_COLUMNS, parseLength, parseSignedLength, typedUnit } from './pages';

type Frame = PublishingState['frames'][number];

/** The fields Properties writes on a text frame; `inset` is all four of its edges. */
type FrameProperty =
    | FrameField
    | 'inset'
    | 'columns'
    | 'column-balance'
    | 'auto-size'
    | 'grow'
    | BoxField;
/** Which sizes it takes from its text, and the edge it grows from: fields of the page's tree. */
const FITS: readonly string[] = ['auto-size', 'grow'];
/** The lengths `field` writes, none for another property. */
const lengthsOf = (field: FrameProperty) =>
    FRAME_FIELDS.filter((name) => (field === 'inset' ? name.startsWith('inset-') : name === field));
/** One field of an object as Properties commits it; `edge` and `corner` say which one an edge's
 * or a corner's field changes. */
export interface ObjectProperty {
    key: string;
    field: FrameProperty;
    value: string;
    edge?: BoxEdge;
    corner?: BoxCorner;
}

/** The text frame `key` names, when it is one Properties edits: generated frames belong to their
 * paginate. */
export function editableFrame(graph: PublishingState, key: string): Frame | undefined {
    return graph.frames.find((frame) => !frame.generated && objectKey(frame) === key);
}

/** A length in points to four decimals, as the stroke, corner and edge fields show it. */
export function pointsText(q: ExactInches) {
    return String(Math.round((Number(q.numerator) * 72 * 10000) / Number(q.denominator)) / 10000);
}

/** A field in points as typed (`2`, `2pt`, `1mm`) as the points a box option takes, or why not. */
function points(text: string): { points: string } | string {
    const typed = text.trim();
    const bare = /^\d+(?:\.\d+)?$/.exec(typed.replace(/pt$/, ''));
    if (bare) return { points: bare[0] };
    const length = parseLength(typed);
    return typeof length === 'string' ? length : { points: pointsText(length) };
}

/** A frame's length as typed; x and y may be negative, the others never are. */
function frameLength(field: FrameProperty, text: string): FrameInches | string {
    if (field !== 'x' && field !== 'y') return parseLength(text);
    const length = parseSignedLength(text);
    if (typeof length === 'string') return length;
    const { negative, ...exact } = length;
    return negative ? length : exact;
}

const POINTS: ReadonlySet<BoxField> = new Set(['stroke-width', 'corner', 'edge-width']);

/** The change a frame's field makes, or why its text is refused. */
export function frameChange(
    graph: PublishingState,
    { key, field, value, edge, corner }: ObjectProperty,
): PublishingChange | string {
    const frame = editableFrame(graph, key);
    if (!frame) return say('publishing.choose-frame');
    const lengths = lengthsOf(field);
    if (lengths.length) {
        const length = frameLength(field, value);
        if (typeof length === 'string') return length;
        const unit = typedUnit(value);
        return {
            kind: 'frame-geometry',
            frame: key,
            values: Object.fromEntries(lengths.map((name) => [name, length])),
            ...(unit ? { unit } : {}),
        };
    }
    if (field === 'columns' || field === 'column-balance') {
        const columns = field === 'columns' ? Number(value.trim()) : frame.columns;
        if (field === 'columns' && !(/^\d+$/.test(value.trim()) && columns >= 1))
            return say('pages.columns');
        if (columns > MOST_COLUMNS) return say('pages.columns');
        const balance = field === 'column-balance' ? value === 'true' : frame.columnBalance;
        return { kind: 'frame-properties', frame: key, columns, columnBalance: balance };
    }
    if (field === 'auto-size' || field === 'grow')
        return {
            kind: 'page-tree',
            action: 'set',
            ids: [`#${frame.node}`],
            field,
            value: value === 'down' ? null : value,
        };
    // A first baseline at a length is written in points; its named places as they are.
    let written = value.trim();
    if (!written) {
        if (value || !clearablePart(field as BoxField))
            return say(boxRefusal(field as BoxField, value));
        const box = frame.node === null ? undefined : graph.nodes[frame.node]?.box;
        if (styledPart(box, field as BoxField, edge, corner))
            return say('publishing.clear-from-style');
    } else if (
        POINTS.has(field as BoxField) ||
        (field === 'first-baseline' && /^\d/.test(written))
    ) {
        const typed = points(written);
        if (typeof typed === 'string') return typed;
        written = typed.points;
    }
    return {
        kind: 'box-edit',
        box: key,
        field: field as BoxField,
        value: written,
        ...(edge ? { edge } : {}),
        ...(corner ? { corner } : {}),
    };
}

/** Why the session refused a field: a box option's own reason; for a frame's geometry and columns,
 * the session's. */
export const refusalOf = ({ field, value }: ObjectProperty): string | undefined =>
    lengthsOf(field).length ||
    field === 'columns' ||
    field === 'column-balance' ||
    FITS.includes(field)
        ? undefined
        : say(boxRefusal(field as BoxField, value.trim()));

/** A paint field's choices (LANGUAGE §5): none, the built-in colours and the document's colours
 * and gradients, which a fill and every line take. A paint written otherwise than by a name shows
 * as the empty choice, "As written in Source", which the field adds only then. */
export function paintChoices(graph: PublishingState) {
    const choices = [{ value: 'none', label: 'None' }];
    for (const name of ['black', 'white', 'paper', 'registration'])
        choices.push({ value: name, label: name });
    for (const v of graph.values)
        if (colorOf(v.spelled) || paintOf(v.spelled)) choices.push({ value: v.id, label: v.id });
    return choices;
}

/** The choice a paint shows. */
export function paintValue(graph: PublishingState, paint: BoxPaint | undefined) {
    if (!paint || paint.kind === 'none') return 'none';
    if (paint.kind === 'written') return '';
    return paint.name ?? graph.values[paint.value ?? -1]?.id ?? '';
}
