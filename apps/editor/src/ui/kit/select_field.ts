// A choice from a list, as a native select; a null value is mixed.
import { type Hooked, make } from './dom';
import { type KitField, fieldShell } from './field';
import type { Choice } from './segmented';

export function selectField(
    options: Hooked & {
        label: string;
        choices: Choice[];
        value?: string | null;
        onChange?: (value: string) => void;
    },
): KitField<HTMLSelectElement> {
    const select = make('select', 'kit-field__input kit-field__input--select');
    for (const choice of options.choices) {
        const o = make('option', undefined, choice.label);
        o.value = choice.value;
        select.append(o);
    }
    const field = fieldShell(options.label, select, options.test);
    if (options.value === null) field.setMixed(true);
    else if (options.value !== undefined) select.value = options.value;
    select.addEventListener('change', () => {
        field.setMixed(false);
        options.onChange?.(select.value);
    });
    return field;
}
