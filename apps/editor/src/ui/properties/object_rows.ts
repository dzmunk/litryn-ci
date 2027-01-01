// The rows of a text frame's Properties sections (object_properties.ts): each a kit field that
// shows its value from the frame's facts and writes its text through the section's `write`,
// one checked edit each. Position and size and the columns stand two to a row, each led by its
// letter or icon; a paint is a paint field with the document's swatches. A box option chosen from
// a list writes nothing for the empty choice;
// Radius and the Edge fields show the corner and the edge chosen beside them.
import { styledOptions, styledPart } from '../../edits/box_parts';
import { NO_GAP } from '../../edits/text_wrap';
import { say } from '../../messages/say';
import { make } from '../kit/dom';
import { showRead } from '../kit/field';
import { alongPath, columnFields, verticalAlignField } from './frame_fields';
import { gapRows } from './gap_rows';
import type { Choice } from '../kit/segmented';
import { switchControl } from '../kit/switch';
import type { BoxCorner, BoxEdge } from '../../protocol';
import { pairRow, turned } from './field_commit';
import { type Build as Rows, choice, option, paint, points, type Spec, titled } from './field_rows';
import { type BoxFacts, CORNERS, EDGES, type FrameFacts } from './object_facts';

export type Build = Rows<FrameFacts>;
type Boxed = { box: BoxFacts | null };
/** A frame whose box could not be read is changed where it is written. */
const unboxed = (f: Boxed) => (f.box ? '' : say('properties.set-in-source'));
const namedLine = (edge: BoxFacts['edges'][BoxEdge] | undefined) =>
    edge?.named ? say('properties.named-line') : '';
const FRAME_EDGES = {
    edge: { label: 'Edge', test: 'frame.edge' },
    paint: { label: 'Edge stroke', test: 'frame.edge-paint' },
    width: { label: 'Edge width', test: 'frame.edge-width' },
};

const FIRST_BASELINE: Choice[] = [
    ...titled(['ascent', 'cap-height']),
    { value: 'x-height', label: 'x-height' },
    ...titled(['leading']),
    { value: 'length', label: 'Fixed' },
];
const AUTO_SIZE = [
    ...titled(['none', 'width', 'height']),
    { value: 'both', label: 'Width and height' },
];
const GROWS = titled(['down', 'up']);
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

/** Which of its sizes it takes from its text, and where it grows from. */
export const autoSizeRows = (b: Build) => [
    option(
        b,
        'auto-size',
        { label: 'Automatic size', test: 'frame.auto-size' },
        AUTO_SIZE,
        (f) => ({
            value: f.wide ? (f.grow ? 'both' : 'width') : f.grow ? 'height' : 'none',
            off: f.shaped
                ? say('properties.size-by-shape')
                : f.columns !== '1' && !f.grow && !f.wide
                  ? say('publishing.columns-keep-size')
                  : '',
        }),
    ),
    option(b, 'grow', { label: 'Grows', test: 'frame.grow' }, GROWS, (f) => ({
        value: f.grow ?? 'down',
        off: f.grow ? '' : say('publishing.grows-with-height'),
    })),
];

/** Columns, gutter, Balance columns and a column rule, which shows no current value: a paint's
 * name writes `column-rule: name`. */
export function columnRows(b: Build) {
    const balance = switchControl({
        label: 'Balance columns',
        test: 'frame.column-balance',
        onChange: (on) => b.write('column-balance', turned(balance, on), String(on)),
    });
    const rows = [
        pairRow(...columnFields(b, { test: 'frame.columns' }, { test: 'frame.gutter' })),
        balance,
        option(
            b,
            'column-rule',
            { label: 'Column rule', test: 'frame.column-rule' },
            (f) => [CHOOSE, ...(f.box?.paints ?? [])],
            (f) => ({ value: '', off: unboxed(f) }),
        ),
    ];
    const show = (f: FrameFacts) => showRead(balance, () => void (balance.checked = f.balance));
    return { rows, show };
}

/** The inset, where the text stands in its box, and where its first baseline stands. */
export function insetRows(b: Build) {
    const fixed = points(
        b,
        { label: 'Fixed at', test: 'frame.first-baseline-length' },
        (f) => ({
            value: f.firstBaselineLength,
            off:
                alongPath(f) ||
                (f.firstBaseline === 'length' ? '' : say('properties.first-baseline-fixed')),
        }),
        (value, field) => b.write('first-baseline', field, value),
    );
    const inset = gapRows({
        label: 'Inset',
        test: 'frame.inset',
        link: { test: 'frame.inset-linked' },
        edges: {
            top: { test: 'frame.inset-top' },
            bottom: { test: 'frame.inset-bottom' },
            left: { test: 'frame.inset-left' },
            right: { test: 'frame.inset-right' },
        },
        none: NO_GAP,
        write: (field, value, edge) =>
            b.write(edge ? `inset-${edge}` : 'inset', field, value || NO_GAP),
    });
    let last = '';
    const show = (f: FrameFacts) => {
        inset.show({ gap: f.inset, facing: false }, f.key !== last);
        last = f.key;
    };
    const rows = [
        ...inset.elements,
        verticalAlignField(b, { test: 'frame.vertical-align' }),
        choice(
            b,
            { label: 'First baseline', test: 'frame.first-baseline' },
            FIRST_BASELINE,
            (f) => ({ value: f.firstBaseline, off: alongPath(f) }),
            (value, field) =>
                b.write(
                    'first-baseline',
                    field,
                    value === 'length' ? fixed.querySelector('input')!.value : value,
                ),
        ),
        fixed,
    ];
    return { rows, show };
}

/** What it takes from its object style (LANGUAGE §6), which a change here makes its own; fill,
 * stroke and its width, and the corners. */
export function paintRows(b: Build) {
    const box = (f: FrameFacts) => f.box;
    const styled = make('p', 'properties__note');
    styled.dataset.test = 'frame.styled';
    const show = (f: FrameFacts) => {
        const from = styledOptions(f.box ?? undefined);
        styled.textContent = from.length
            ? say('publishing.frame-styled', { fields: from.join(', ') })
            : '';
        styled.hidden = !from.length;
    };
    const rows = [
        styled,
        paint(b, 'fill', { label: 'Fill', test: 'frame.fill' }, (f) => ({
            value: box(f)?.fill ?? 'none',
            fromStyle: f.box?.fromStyle.fill,
            off: unboxed(f),
        })),
        paint(b, 'stroke', { label: 'Stroke', test: 'frame.stroke' }, (f) => ({
            value: box(f)?.stroke ?? 'none',
            fromStyle: f.box?.fromStyle.paint,
            off: unboxed(f) || box(f)!.strokeOff,
        })),
        points(
            b,
            { label: 'Stroke width', test: 'frame.stroke-width' },
            (f) => ({
                value: box(f)?.strokeWidth ?? '1',
                fromStyle: f.box?.fromStyle.width,
                off: unboxed(f) || box(f)!.widthOff,
            }),
            (value, field) => b.write('stroke-width', field, value),
        ),
        ...cornerRows(b, {
            which: { label: 'Corners', test: 'frame.corner-which' },
            radius: { label: 'Radius', test: 'frame.corner' },
        }),
    ];
    return { rows, show };
}

/** A box's corners: which, and its radius (all corners', or the one chosen). */
export function cornerRows<F extends Boxed>(b: Rows<F>, specs: { which: Spec; radius: Spec }) {
    return [
        choice(
            b,
            specs.which,
            WHICH_CORNER,
            () => ({ value: b.corner }),
            (value) => {
                b.corner = value as Rows<F>['corner'];
                b.redraw();
            },
        ),
        points(
            b,
            specs.radius,
            (f) => {
                const k = CORNERS.indexOf(b.corner as BoxCorner);
                return {
                    value: k < 0 ? (f.box?.corner ?? '0') : (f.box?.corners[k] ?? '0'),
                    off: unboxed(f),
                    fromStyle: styledPart(f.box ?? undefined, 'corner', undefined, b.corner),
                };
            },
            (value, field) =>
                b.write('corner', field, value, b.corner === 'all' ? {} : { corner: b.corner }),
        ),
    ];
}

/** One edge of a stroke by edge: which, its paint and its width. */
export function edgeRows<F extends Boxed>(
    b: Rows<F>,
    specs: { edge: Spec; paint: Spec; width: Spec } = FRAME_EDGES,
) {
    const shown = (f: F) => f.box?.edges[b.edge];
    const valued = (f: F, text: string) =>
        shown(f)?.inForce ? { value: '', inForce: text } : { value: text, inForce: '' };
    return [
        choice(
            b,
            specs.edge,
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
            specs.paint,
            (f) => ({
                ...valued(f, shown(f)?.paint ?? 'none'),
                fromStyle: styledPart(f.box ?? undefined, 'edge-paint', b.edge),
                off: unboxed(f) || namedLine(shown(f)),
            }),
            () => ({ edge: b.edge }),
        ),
        points(
            b,
            specs.width,
            (f) => {
                const e = shown(f);
                return {
                    ...valued(f, e?.width ?? '1'),
                    fromStyle: styledPart(f.box ?? undefined, 'edge-width', b.edge),
                    off:
                        unboxed(f) ||
                        namedLine(e) ||
                        (e?.paint === 'none' ? say('properties.no-stroke') : ''),
                };
            },
            (value, field) => b.write('edge-width', field, value, { edge: b.edge }),
        ),
    ];
}

const offPath = (f: FrameFacts) => (f.along ? '' : say('properties.not-along-path'));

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
        off: offPath(f),
    })),
    option(b, 'path-align', { label: 'Path align', test: 'frame.path-align' }, PATH_ALIGN, (f) => ({
        value: f.pathAlign,
        off: offPath(f),
    })),
    option(
        b,
        'path-effect',
        { label: 'Path effect', test: 'frame.path-effect' },
        PATH_EFFECT,
        (f) => ({ value: f.pathEffect, off: offPath(f) }),
    ),
];
