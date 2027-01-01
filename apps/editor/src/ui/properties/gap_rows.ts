// The space kept at an object's edges, a text wrap's gap or a frame's inset, as rows of Properties
// (LANGUAGE §5): one length on every side, `Mixed` where they differ, and a link beside it that
// opens a field to each edge.
import { evenGap, gapAt, gapLengths, type WrapGap } from '../../edits/text_wrap';
import type { WrapEdge } from '../../protocol';
import { toggleButton } from '../kit/button';
import { type Hooked, make } from '../kit/dom';
import { compactField, showRead } from '../kit/field';
import type { KitNumberField } from '../kit/number_field';
import { type Marked, showValue } from './field_commit';
import { lengthField } from './length_field';

/** Its label (`Gap`, each edge's `Top gap`), its hook, the link's and those of the edges it has,
 * and what writes a length: at `edge`, or on every side without one. */
interface Gap {
    label: string;
    test: string;
    link: Hooked;
    edges: Partial<Record<WrapEdge, Hooked>>;
    /** What an emptied field writes at an edge, and an empty first edge on every side. */
    none: string;
    write(field: Marked, value: string, edge?: WrapEdge): void;
}

/** The space as shown, and whether its sides are the spine's and the outer one. */
interface ShownGap {
    gap: WrapGap;
    facing: boolean;
}

/** A length of the gap's, those of its other edges beside it. */
function gapField(
    options: { label: string } & Hooked,
    gap: () => WrapGap,
    commit: (field: Marked, value: string) => void,
) {
    const field: KitNumberField = lengthField(
        {
            ...options,
            placeholder: '0',
            anyEntry: true,
            onCommit: (value) => commit(field, value),
        },
        () => gapLengths(gap()),
    );
    return field;
}

/** A field to each edge, two to a row: its sides left and right, or the spine's and the outer. */
function edgeFields({ label, edges: hooks, none, write }: Gap, gap: () => WrapGap) {
    const fields = new Map<WrapEdge, KitNumberField>();
    const pair = (...edges: readonly (readonly [WrapEdge, string])[]) => {
        const row = make('div', 'properties__pair');
        for (const [name, lead] of edges) {
            const hook = hooks[name];
            if (!hook) continue;
            const named = `${name.charAt(0).toUpperCase()}${name.slice(1)} ${label.toLowerCase()}`;
            const field = gapField({ label: named, test: hook.test }, gap, (marked, value) =>
                write(marked, value || none, name),
            );
            compactField(field, lead);
            fields.set(name, field);
            row.append(field.element);
        }
        return row;
    };
    return {
        fields,
        ends: pair(['top', 'T'], ['bottom', 'B']),
        sides: pair(['left', 'L'], ['right', 'R']),
        facing: pair(['inside', 'In'], ['outside', 'Out']),
    };
}

export function gapRows(options: Gap) {
    const { label, none, write } = options;
    let shown: ShownGap = { gap: '', facing: false };
    let used = false;
    const even = gapField(
        { label, test: options.test },
        () => shown.gap,
        (field, value) => write(field, value),
    );
    const edges = edgeFields(options, () => shown.gap);
    const link = toggleButton({
        label: `Same ${label.toLowerCase()} on every side`,
        icon: 'chain',
        iconOnly: true,
        variant: 'quiet',
        test: options.link.test,
        onToggle(on) {
            open(!on);
            // Linked, every side takes the first one's.
            if (on && evenGap(shown.gap, shown.facing) === null)
                write(
                    { element: even.element, control: link, back: () => open(true) },
                    gapAt(shown.gap, 'top') || none,
                );
        },
    });
    even.row.append(link);
    function open(byEdge: boolean) {
        link.pressed = !byEdge;
        even.element.hidden = !used;
        edges.ends.hidden = !used || !byEdge;
        edges.sides.hidden = !used || !byEdge || shown.facing;
        edges.facing.hidden = !used || !byEdge || !shown.facing;
    }
    /** Shows the space; for null, no row. `another` object's as its gap is written; the same one's
     * as the person left it, until its gap comes to be written by edge. */
    function show(next: ShownGap | null, another: boolean) {
        used = !!next;
        if (!next) return open(false);
        const byEdge = typeof next.gap === 'object';
        const turned = JSON.stringify(shown.gap) !== JSON.stringify(next.gap);
        shown = next;
        const length = evenGap(shown.gap, shown.facing);
        showRead(even.control, () => {
            even.setMixed(length === null);
            showValue(even, length ?? '');
        });
        for (const [name, field] of edges.fields) showValue(field, gapAt(shown.gap, name));
        open(another ? byEdge : link.pressed !== true || (turned && byEdge));
    }
    return { elements: [even.element, edges.ends, edges.sides, edges.facing], show };
}
