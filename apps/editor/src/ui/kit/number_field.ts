// A length or number field: the spelling is checked and kept exactly; Arrow Up and Down step the
// last term by `step` (Shift: ten steps).
import { type Hooked, make } from './dom';
import { type KitField, fieldShell } from './field';
import { parseQuantity, stepQuantity } from './quantity';

type NumberOptions = Hooked & {
    label: string;
    value?: string;
    /** The unit an entry without one is in; shown after the field. */
    unit?: string;
    /** Units an entry may name. */
    units?: readonly string[];
    step?: number;
    onCommit?: (value: string) => void;
};
export type KitNumberField = KitField<HTMLInputElement> & { value: string };

function numberInput(options: NumberOptions) {
    const input = make('input', 'kit-field__input kit-field__input--number');
    input.inputMode = 'decimal';
    input.autocomplete = 'off';
    input.spellcheck = false;
    input.value = options.value ?? '';
    return input;
}

export function numberField(options: NumberOptions): KitNumberField {
    const input = numberInput(options);
    const unit = options.unit ? make('span', 'kit-field__unit', options.unit) : null;
    unit?.setAttribute('aria-hidden', 'true');
    const field = fieldShell(options.label, input, options.test, unit ? [unit] : []);
    if (options.unit) input.setAttribute('aria-label', `${options.label} (${options.unit})`);
    const units = options.units ?? (options.unit ? [options.unit] : []);
    let committed = input.value;
    const commit = () => {
        const spelled = parseQuantity(input.value, units);
        if (input.value.trim() && spelled === null) {
            field.setError(`Not a ${units.length ? 'length' : 'number'}: ${input.value.trim()}`);
            return;
        }
        field.setError(null);
        input.value = spelled ?? '';
        if (input.value === committed) return;
        committed = input.value;
        options.onCommit?.(committed);
    };
    input.addEventListener('change', commit);
    input.addEventListener('keydown', (event) => {
        if (event.key === 'Enter') commit();
        else if (event.key === 'Escape' && input.value !== committed) {
            event.stopPropagation();
            input.value = committed;
            field.setError(null);
        } else if (event.key === 'ArrowUp' || event.key === 'ArrowDown') {
            const spelled = parseQuantity(input.value || '0', units);
            if (spelled === null) return;
            event.preventDefault();
            const steps = (event.shiftKey ? 10 : 1) * (event.key === 'ArrowUp' ? 1 : -1);
            input.value = stepQuantity(spelled, steps * (options.step ?? 1));
            commit();
        }
    });
    // Configurable: a field built on this one (slider_number.ts) shows a set value too.
    return Object.defineProperty(field, 'value', {
        configurable: true,
        get: () => committed,
        set: (value: string) => {
            committed = input.value = value;
            field.setError(null);
        },
    }) as KitNumberField;
}
