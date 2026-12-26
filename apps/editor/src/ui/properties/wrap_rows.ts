// The rows of Properties' Text wrap, alike for an object on a page and one in text (LANGUAGE §5):
// what text does at the object, the side it takes, and the gap kept, one length on every side with
// a link that opens a field to each edge. Side and Gap show only where the wrap uses them.
import { type TextWrap, type WrapField, wrapRefused } from '../../commands/text_wrap';
import { LENGTH_UNITS } from '../../edits/pages';
import {
    evenGap,
    gapAt,
    NO_GAP,
    SIDE_CHOICES,
    sided,
    typedGap,
    WRAP_CHOICES,
    type WrapGap,
} from '../../edits/text_wrap';
import type { WrapEdge } from '../../protocol';
import { toggleButton } from '../kit/button';
import { make } from '../kit/dom';
import { compactField, showRead } from '../kit/field';
import { type KitNumberField, numberField } from '../kit/number_field';
import { type KitSelectField, selectField } from '../kit/select_field';
import { type Marked, pairRow, showValue } from './field_commit';

type Write = (field: Marked, name: WrapField, value: string, edge?: WrapEdge) => void;

/** A length of the gap's: a bare number typed is in the unit the gap is written in. */
function gapField(
    options: { label: string; test: string },
    gap: () => WrapGap,
    commit: (field: Marked, value: string) => void,
) {
    const field: KitNumberField = numberField({
        ...options,
        units: LENGTH_UNITS,
        placeholder: NO_GAP,
        anyEntry: true,
        onCommit: (value) => commit(field, typedGap(value, gap())),
    });
    return field;
}

/** A field to each edge, two to a row: its sides left and right, or the spine's and the outer. */
function edgeRows(write: Write, gap: () => WrapGap) {
    const fields = new Map<WrapEdge, KitNumberField>();
    const edge = (name: WrapEdge, lead: string, options: { label: string; test: string }) => {
        const field = gapField(options, gap, (marked, value) =>
            write(marked, 'wrap-gap', value || NO_GAP, name),
        );
        compactField(field, lead);
        fields.set(name, field);
        return field.element;
    };
    return {
        fields,
        ends: pairRow(
            edge('top', 'T', { label: 'Top gap', test: 'wrap.gap-top' }),
            edge('bottom', 'B', { label: 'Bottom gap', test: 'wrap.gap-bottom' }),
        ),
        sides: pairRow(
            edge('left', 'L', { label: 'Left gap', test: 'wrap.gap-left' }),
            edge('right', 'R', { label: 'Right gap', test: 'wrap.gap-right' }),
        ),
        facing: pairRow(
            edge('inside', 'In', { label: 'Inside gap', test: 'wrap.gap-inside' }),
            edge('outside', 'Out', { label: 'Outside gap', test: 'wrap.gap-outside' }),
        ),
    };
}

/** Gap: the length on every side, `Mixed` where they differ, and the link beside it. */
function gapRows(write: Write) {
    // As shown: the gap, whether its sides are the spine's and the outer, and whether it is used.
    let gap: WrapGap = '';
    let facing = false;
    let used = false;
    const even = gapField(
        { label: 'Gap', test: 'wrap.gap' },
        () => gap,
        (field, value) => write(field, 'wrap-gap', value),
    );
    const edges = edgeRows(write, () => gap);
    const link = toggleButton({
        label: 'Same gap on every side',
        icon: 'chain',
        iconOnly: true,
        variant: 'quiet',
        test: 'wrap.linked',
        onToggle(on) {
            open(!on);
            // Linked, every side takes the first one's.
            if (on && evenGap(gap, facing) === null)
                write(
                    { element: even.element, control: link, back: () => open(true) },
                    'wrap-gap',
                    gapAt(gap, 'top') || NO_GAP,
                );
        },
    });
    even.row.append(link);
    function open(byEdge: boolean) {
        link.pressed = !byEdge;
        even.element.hidden = !used;
        edges.ends.hidden = !used || !byEdge;
        edges.sides.hidden = !used || !byEdge || facing;
        edges.facing.hidden = !used || !byEdge || !facing;
    }
    function show(wrap: TextWrap | null, another: boolean) {
        used = !!wrap && wrap.kind !== 'none';
        if (!wrap) return open(false);
        const byEdge = typeof wrap.gap === 'object';
        const turned = JSON.stringify(gap) !== JSON.stringify(wrap.gap);
        ({ gap, facing } = wrap);
        const length = evenGap(gap, facing);
        showRead(even.control, () => {
            even.setMixed(length === null);
            showValue(even, length ?? '');
        });
        for (const [name, field] of edges.fields) showValue(field, gapAt(gap, name));
        // Another object's as its gap is written; the same one's as the person left it, until its
        // gap comes to be written by edge.
        open(another ? byEdge : link.pressed !== true || (turned && byEdge));
    }
    return { elements: [even.element, edges.ends, edges.sides, edges.facing], show };
}

/** What text does at the object, a choice that cannot be made saying why under its label. */
const kinds = (wrap: Pick<TextWrap, 'off' | 'boxed'>) =>
    WRAP_CHOICES.map(({ value, label }) => {
        const reason = wrapRefused(wrap, value);
        return { value, label, disabled: !!reason, reason, says: true };
    });

export function wrapRows(write: Write) {
    const kind: KitSelectField = selectField({
        label: 'Wrap',
        test: 'wrap.choice',
        choices: kinds({ off: '', boxed: '' }),
        onChange: (value) => write(kind, 'wrap', value),
    });
    const side: KitSelectField = selectField({
        label: 'Side',
        test: 'wrap.side',
        choices: SIDE_CHOICES,
        onChange: (value) => write(side, 'wrap-side', value),
    });
    const why = make('p', 'properties__note');
    why.dataset.test = 'wrap.note';
    const gap = gapRows(write);
    return {
        elements: [kind.element, why, side.element, ...gap.elements],
        /** Shows the wrap; for null, no row. */
        show(wrap: TextWrap | null, another: boolean) {
            kind.element.hidden = !wrap;
            why.hidden = !wrap?.off;
            side.element.hidden = !wrap || !sided(wrap.kind);
            gap.show(wrap, another);
            if (!wrap) return;
            showRead(kind.control, () => {
                kind.setChoices(kinds(wrap));
                kind.control.value = wrap.kind;
            });
            kind.setDisabled(!!wrap.off);
            why.textContent = wrap.off;
            showRead(side.control, () => void (side.control.value = wrap.side));
        },
    };
}
