// The Inset field's side choice (LANGUAGE §6), as Corners has for a frame: All shows the inset as
// written; a side shows that side alone, from its nearest writer, and writes that side only. One
// of the five fields shows at a time, with the choice beside its control.
import { INSET_SIDES } from '../../edits/stroke_parts';
import { type Hooked, hooked, make } from '../kit/dom';

const CHOICES: readonly (readonly [string, string])[] = [
    ['inset', 'All'],
    ['inset-top', 'Top'],
    ['inset-right', 'Right'],
    ['inset-bottom', 'Bottom'],
    ['inset-left', 'Left'],
];

const isInset = (name: string) => name === 'inset' || name in INSET_SIDES;

export interface InsetSides {
    /** Takes a field of the inset, by its option's name; any other is left alone. */
    add(name: string, field: { element: HTMLElement; control: HTMLElement }): void;
    /** Whether the choice hides the field named. */
    hides(name: string): boolean;
}

export function insetSides(options: Hooked): InsetSides {
    const select = hooked(
        make('select', 'kit-field__input kit-field__input--select'),
        options.test,
    );
    select.setAttribute('aria-label', 'Inset side');
    for (const [value, label] of CHOICES) {
        const option = make('option', undefined, label);
        option.value = value;
        select.append(option);
    }
    const fields = new Map<string, { element: HTMLElement; control: HTMLElement }>();
    const show = () => {
        for (const [name, field] of fields) field.element.hidden = name !== select.value;
        fields.get(select.value)?.control.after(select);
    };
    select.addEventListener('change', show);
    return {
        add(name, field) {
            if (!isInset(name)) return;
            fields.set(name, field);
            show();
        },
        hides: (name) => isInset(name) && name !== select.value,
    };
}
