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
import { colorOf, paintOf } from './paint_values';
import { objectKey } from './geometry';
import { MOST_COLUMNS, parseLength, typedUnit } from './pages';

type Frame = PublishingState['frames'][number];

/** A frame's lengths, in the graph's order. */
export const FRAME_LENGTHS = ['x', 'y', 'width', 'height', 'inset', 'gutter'] as const;
/** The fields Properties writes on a text frame. */
export type FrameProperty = FrameField | 'columns' | 'column-balance' | BoxField;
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
function frameLength(field: FrameField, text: string): FrameInches | string {
    const typed = text.trim();
    const negative = typed.startsWith('-') && (field === 'x' || field === 'y');
    const length = parseLength(negative ? typed.slice(1) : typed);
    if (typeof length === 'string') return length;
    return negative && length.numerator !== '0' ? { ...length, negative: true } : length;
}

const POINTS: ReadonlySet<BoxField> = new Set(['stroke-width', 'corner', 'edge-width']);

/** The change a frame's field makes, or why its text is refused. */
export function frameChange(
    graph: PublishingState,
    { key, field, value, edge, corner }: ObjectProperty,
): PublishingChange | string {
    const frame = editableFrame(graph, key);
    if (!frame) return say('publishing.choose-frame');
    if ((FRAME_LENGTHS as readonly string[]).includes(field)) {
        const length = frameLength(field as FrameField, value);
        if (typeof length === 'string') return length;
        const unit = typedUnit(value);
        return {
            kind: 'frame-geometry',
            frame: key,
            values: { [field]: length },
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
    // A first baseline at a length is written in points; its named places as they are.
    let written = value.trim();
    if (POINTS.has(field as BoxField) || (field === 'first-baseline' && /^\d/.test(written))) {
        const typed = points(written);
        if (typeof typed === 'string') return typed;
        written = typed.points;
    }
    if (!written) return boxRefusal(field as BoxField);
    return {
        kind: 'box-edit',
        box: key,
        field: field as BoxField,
        value: written,
        ...(edge ? { edge } : {}),
        ...(corner ? { corner } : {}),
    };
}

/** Why the session refused a box option, by the option. */
function boxRefusal(field: BoxField): string {
    if (field === 'column-rule') return say('publishing.column-rule-refused');
    if (field === 'first-baseline') return say('publishing.first-baseline-refused');
    if (field === 'vertical-align') return say('publishing.vertical-align-refused');
    if (field === 'path-side' || field === 'path-align' || field === 'path-effect')
        return say('publishing.path-option-refused');
    if (field === 'shape') return say('publishing.shape-refused');
    if (field === 'inset' || field === 'box-width') return say('publishing.box-refused');
    if (field === 'fill' || field === 'stroke') return say('publishing.paint-refused');
    if (field === 'stroke-width') return say('publishing.stroke-width-refused');
    if (field === 'edge-paint' || field === 'edge-width') return say('publishing.edge-refused');
    return say('publishing.corner-refused');
}

/** Why the session refused a field: a box option's own reason; for a frame's geometry and columns,
 * the session's. */
export const refusalOf = (field: FrameProperty): string | undefined =>
    (FRAME_LENGTHS as readonly string[]).includes(field) ||
    field === 'columns' ||
    field === 'column-balance'
        ? undefined
        : boxRefusal(field as BoxField);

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
