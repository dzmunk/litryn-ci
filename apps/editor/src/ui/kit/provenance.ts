// Provenance: a small mark beside a field saying where its value comes from.
import provenanceCss from './provenance.css?text';
import { adoptSheet } from './adopt_sheet';
import { type Hooked, hooked, make, setAttribute } from './dom';
import type { KitField } from './field';
import { type MenuItem, contextMenu } from './menu';
import { tooltip } from './tooltip';

// Only lazily loaded parts use this, so the shell's style.css does not carry its sheet.
adoptSheet(provenanceCss);

type Origin = 'inherited' | 'overridden' | 'default';
/** Where a field's value lives. */
export interface ValueOrigin {
    origin: Origin;
    /** As its mark says it: "the style body", "this paragraph", "the engine's default". */
    source: string;
    /** The style that gives it, where one does. */
    style?: string;
}
export type KitProvenance = HTMLButtonElement & { set(from: ValueOrigin): void };
type ProvenanceOptions = Hooked & {
    /** The field's name. */
    label: string;
    from: ValueOrigin;
    /** Opens the options of the style that gives the value. */
    onEdit?: (style: string) => void;
    resetTest?: string;
    onReset?: () => void;
};

const WORDS: Record<Origin, string> = {
    inherited: 'From',
    overridden: 'Written on',
    default: 'Default:',
};

/** The mark of `field`, put in its row: inherited (from a style), overridden here (written on this
 * object), or default (not written anywhere). Its tooltip and its field's name where the value
 * lives. Its menu (click, the context
 * menu or Shift+F10) says how to override a value taken from elsewhere and opens the style that
 * gives it, or offers Reset, which only an override has. */
export function provenance(
    field: Pick<KitField<HTMLElement>, 'element' | 'row'>,
    options: ProvenanceOptions,
): KitProvenance {
    const mark = hooked(make('button', 'kit-provenance'), options.test) as KitProvenance;
    mark.type = 'button';
    let from = options.from;
    const said = () => `${WORDS[from.origin]} ${from.source}`;
    mark.set = (next) => {
        from = next;
        setAttribute(mark, 'data-origin', from.origin);
        setAttribute(mark, 'aria-label', `${options.label}: ${said()}`);
        tooltip(mark, said());
        setAttribute(field.element, 'data-from', said());
    };
    mark.set(from);
    const items = (): MenuItem[] => {
        const { origin, style } = from;
        const { onEdit, onReset } = options;
        const list: MenuItem[] = [{ note: said() }];
        if (origin === 'inherited') list.push({ note: 'A value set here overrides it.' });
        if (style !== undefined && onEdit)
            list.push({
                label: 'Edit Style…',
                test: 'properties.edit-style',
                onSelect: () => onEdit(style),
            });
        if (origin === 'overridden' && onReset)
            list.push({ label: 'Reset', test: options.resetTest, onSelect: onReset });
        return list;
    };
    const menu = contextMenu(mark, `${options.label} value`, items);
    mark.addEventListener('click', () => {
        const r = mark.getBoundingClientRect();
        menu.open(r.left, r.bottom);
    });
    field.row.append(mark);
    return mark;
}
