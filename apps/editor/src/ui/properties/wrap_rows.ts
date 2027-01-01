// The rows of Properties' Text wrap, alike for an object on a page and one in text (LANGUAGE §5):
// what text does at the object, the side it takes, and the gap kept (gap_rows.ts). Side and Gap
// show only where the wrap uses them.
import { type TextWrap, type WrapField, wrapRefused } from '../../commands/text_wrap';
import { NO_GAP, SIDE_CHOICES, sided, WRAP_CHOICES } from '../../edits/text_wrap';
import type { WrapEdge } from '../../protocol';
import { make } from '../kit/dom';
import { showRead } from '../kit/field';
import { type KitSelectField, selectField } from '../kit/select_field';
import type { Marked } from './field_commit';
import { gapRows } from './gap_rows';

type Write = (field: Marked, name: WrapField, value: string, edge?: WrapEdge) => void;

/** What text does at the object, a choice that cannot be made saying why under its label. */
const kinds = (wrap: Pick<TextWrap, 'off' | 'boxed'>) =>
    WRAP_CHOICES.map((c) => ({ ...c, disabled: wrapRefused(wrap, c.value), says: true }));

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
    const gap = gapRows({
        label: 'Gap',
        test: 'wrap.gap',
        link: { test: 'wrap.gap-linked' },
        edges: {
            top: { test: 'wrap.gap-top' },
            bottom: { test: 'wrap.gap-bottom' },
            left: { test: 'wrap.gap-left' },
            right: { test: 'wrap.gap-right' },
            inside: { test: 'wrap.gap-inside' },
            outside: { test: 'wrap.gap-outside' },
        },
        none: NO_GAP,
        write: (field, value, edge) => write(field, 'wrap-gap', value, edge),
    });
    return {
        elements: [kind.element, why, side.element, ...gap.elements],
        /** Shows the wrap; for null, no row. */
        show(wrap: TextWrap | null, another: boolean) {
            kind.element.hidden = !wrap;
            why.hidden = !wrap?.off;
            side.element.hidden = !wrap || !sided(wrap.kind);
            gap.show(wrap?.kind === 'none' ? null : wrap, another);
            if (!wrap) return;
            showRead(kind.control, () => {
                kind.setChoices(kinds(wrap));
                kind.control.value = wrap.kind;
            });
            kind.setDisabled(wrap.off);
            why.textContent = wrap.off;
            showRead(side.control, () => void (side.control.value = wrap.side));
        },
    };
}
