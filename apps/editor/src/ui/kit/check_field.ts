// A field whose control is a checkbox, for an option that is true or false: it reads and takes
// its value as the option's spelling, 'true' or 'false', and '' while nothing writes it, so the
// fields that show and commit a choice's value show and commit it the same way.
import { type KitField, fieldShell } from './field';
import type { Hooked } from './dom';

export function checkField(
    options: Hooked & { label: string; onChange?: (value: string) => void },
): KitField<HTMLInputElement> {
    const box = document.createElement('input');
    box.type = 'checkbox';
    box.className = 'kit-field__check';
    Object.defineProperty(box, 'value', {
        get: () => (box.indeterminate ? '' : String(box.checked)),
        set: (value: string) => {
            box.indeterminate = value === '';
            box.checked = value === 'true';
        },
    });
    const field = fieldShell(options.label, box, options.test);
    const { setMixed } = field;
    field.setMixed = (mixed) => {
        if (mixed) box.value = '';
        setMixed(mixed);
    };
    box.addEventListener('change', () => {
        field.setMixed(false);
        options.onChange?.(String(box.checked));
    });
    return field;
}
