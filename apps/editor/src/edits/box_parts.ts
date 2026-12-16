// A box's parts as its inspector writes them (LANGUAGE §5, §6): which part each control changes,
// whether the box's object style gives it, and the choices that take the box's own part away.
import type { MessageKey } from '../messages/say';
import type { BoxCorner, BoxEdge, BoxField, BoxValues } from '../protocol';

/** The paint choice that takes the box's own paint away, leaving what its style gives: no paint's
 * name. */
export const CLEAR = '-';

/** The typed box options, which emptied take the box's own part away. */
const TYPED: ReadonlySet<BoxField> = new Set(['stroke-width', 'corner', 'edge-width']);

/** The value a box control sends: empty for Clear or an emptied width or corner, which takes the
 * box's own part away; null for a paint shown as written in Source, which chooses nothing. */
export const boxValue = (value: string, field: BoxField) =>
    value === CLEAR || (!value && TYPED.has(field)) ? '' : value || null;

const EDGES: readonly BoxEdge[] = ['top', 'right', 'bottom', 'left'];
const CORNERS: readonly BoxCorner[] = ['top-left', 'top-right', 'bottom-right', 'bottom-left'];

/** Whether the part a box control changes is its object style's, not written on the box: with
 * `corner` All, every corner's. */
export function styledPart(
    box: BoxValues | undefined,
    field: BoxField,
    edge?: BoxEdge,
    corner?: BoxCorner | 'all',
) {
    const from = box?.fromStyle;
    if (!from) return false;
    const k = EDGES.indexOf(edge ?? 'top');
    const c = CORNERS.indexOf(corner as BoxCorner);
    if (field === 'fill') return from.fill;
    if (field === 'stroke') return from.paint;
    if (field === 'stroke-width') return from.width;
    if (field === 'edge-paint') return !!from.edgePaint[k];
    if (field === 'edge-width') return !!from.edgeWidth[k];
    if (field === 'corner') return c >= 0 ? !!from.corners[c] : from.corners.every(Boolean);
    return false;
}

/** The options a box takes any part of from its object style, for its inspector to name. */
export function styledOptions(box: BoxValues | undefined) {
    const from = box?.fromStyle;
    if (!from) return [];
    const stroke = from.paint || from.width || from.edgePaint.some(Boolean);
    return [
        ...(from.fill ? ['fill'] : []),
        ...(stroke || from.edgeWidth.some(Boolean) ? ['stroke'] : []),
        ...(from.corners.some(Boolean) ? ['corner'] : []),
    ];
}

/** What a refused box change says: why its part could not be cleared, or what the field takes. */
export function boxRefusal(field: BoxField, sent: string): MessageKey {
    if (!sent) return 'publishing.clear-refused';
    if (field === 'path-side' || field === 'path-align' || field === 'path-effect')
        return 'publishing.path-option-refused';
    if (field === 'inset' || field === 'box-width') return 'publishing.box-refused';
    if (field === 'fill' || field === 'stroke') return 'publishing.paint-refused';
    if (field === 'edge-paint' || field === 'edge-width') return 'publishing.edge-refused';
    return REFUSALS[field] ?? 'publishing.corner-refused';
}

const REFUSALS: Partial<Record<BoxField, MessageKey>> = {
    'column-rule': 'publishing.column-rule-refused',
    'first-baseline': 'publishing.first-baseline-refused',
    'vertical-align': 'publishing.vertical-align-refused',
    shape: 'publishing.shape-refused',
    'stroke-width': 'publishing.stroke-width-refused',
};
