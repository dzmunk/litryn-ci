// How a line goes (LANGUAGE §5 "Lines between objects", "Lines with right angles", "A label on a
// line"): what its ends may be tied to, and the one change each of its fields makes.
import { say } from '../messages/say';
import type { ContentAlign, PublishingChange, PublishingState, SignedInches } from '../protocol';
import { add, inchesOf, objectKey, rational } from './geometry';
import { nodeName } from './node_names';
import { parseSignedLength } from './pages';

type Graphic = PublishingState['graphics'][number];

/** A line's options a field writes as they are spelled, with its label, there or not, and its two
 * ends. */
const LINE_FIELDS = [
    'route',
    'turn-at',
    'corner',
    'label-at',
    'label-side',
    'label-style',
    'label',
] as const;
export const LINE_ENDS = ['from', 'to'] as const;
export type LineEndName = (typeof LINE_ENDS)[number];
export type LineField = (typeof LINE_FIELDS)[number] | LineEndName;
export const lineField = (field: string): field is LineField =>
    (LINE_FIELDS as readonly string[]).includes(field) ||
    (LINE_ENDS as readonly string[]).includes(field);

/** The nine points of an object a line may go to. */
export const POINTS: readonly ContentAlign[] = [
    'top-left',
    'top',
    'top-right',
    'left',
    'center',
    'right',
    'bottom-left',
    'bottom',
    'bottom-right',
];

/** The frame that holds line `g`'s label, if it has one. */
export const labelOf = (graph: PublishingState, g: Graphic) =>
    graph.frames.find((f) => f.node === g.node + 1 && graph.nodes[f.node]!.label);

/** What a press on `object` chooses: the line a label stands on, else the object itself. */
export const chosenFor = <T extends { node?: number | null }>(graph: PublishingState, object: T) =>
    graph.nodes[object.node ?? -1]?.label
        ? graph.graphics.find((g) => g.node === object.node! - 1)!
        : object;

/** An end as its field spells it, `check` or `check.left`, taken apart. */
export function readEnd(end: string) {
    const dot = end.lastIndexOf('.');
    const point = end.slice(dot + 1) as ContentAlign;
    return dot > 0 && POINTS.includes(point)
        ? { object: end.slice(0, dot), point }
        : { object: end, point: '' as const };
}

/** What line `g` may be tied to: each object of its page or artwork but a line, a label and a group
 * round it, by its key and its name; those alike counted. */
export function tieable(graph: PublishingState, g: Graphic) {
    const own = graph.nodes[g.node]!;
    const lines = new Set(
        graph.graphics.filter((each) => each.shape === 'line').map((l) => l.node),
    );
    const objects = graph.nodes.flatMap((node, at) =>
        node.owner !== own.owner ||
        node.label ||
        node.kind === 'text' ||
        (node.kind === 'instance' && !node.use) ||
        lines.has(at) ||
        (at <= g.node && g.node < node.end)
            ? []
            : [{ value: node.id || `#${at}`, name: nodeName(graph, at), named: !!node.id }],
    );
    const seen = new Map<string, number>();
    return objects.map(({ value, name, named }) => {
        const nth = (seen.get(name) ?? 0) + 1;
        if (!named) seen.set(name, nth);
        return { value, label: named || nth === 1 ? name : `${name} ${nth}` };
    });
}

/** Where line `g` starts and ends, in the coordinates it stands in. */
function places(g: Graphic): [SignedInches, SignedInches][] {
    const at = (k: number) => rational(g.lengths[k]!);
    return [
        [inchesOf(at(0)), inchesOf(at(1))],
        [inchesOf(add(at(0), at(2))), inchesOf(add(at(1), at(3)))],
    ];
}

/** Why `value` is no length of a line's, a share of it aside; '' where it is one. */
function lengthRefused(field: LineField, value: string) {
    if (!value || (field === 'label-at' && /^\d+(\.\d+)?%$/.test(value))) return '';
    const typed = parseSignedLength(value);
    if (typeof typed === 'string') return typed;
    const least = field === 'turn-at' && typed.numerator === '0';
    return typed.negative || least ? say('publishing.size-positive') : '';
}

/** The change that puts end `end` of the line `ids` names at `to`: an object, as an option spells
 * it, or a place in the coordinates the line stands in. */
export const tieChange = (
    ids: string[],
    end: LineEndName,
    to: string | [SignedInches, SignedInches],
): PublishingChange => ({ kind: 'page-tree', action: 'tie', ids, [end]: to });

/** The change `value` makes to line `g`, or why it is refused: an end an object's key, with a point
 * of it or none, or '' for the place where it is drawn now; an option as spelled, or '' for none. */
export function lineChange(g: Graphic, field: LineField, value: string): PublishingChange | string {
    const ids = [objectKey(g)];
    if (field === 'from' || field === 'to')
        return tieChange(ids, field, value || places(g)[field === 'from' ? 0 : 1]!);
    if (field === 'label')
        return { kind: 'page-tree', action: 'set', ids, field, value: !!value || null };
    const typed = value.trim();
    const refused =
        field === 'turn-at' || field === 'corner' || field === 'label-at'
            ? lengthRefused(field, typed)
            : '';
    return refused || { kind: 'page-tree', action: 'set', ids, field, value: typed || null };
}
