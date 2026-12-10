// A checkbox; 'mixed' is indeterminate, and a click from mixed checks it.
import checkboxCss from './checkbox.css?text';
import { adoptSheet } from './adopt_sheet';
import type { Pressed } from './button';
import { type Hooked, hooked, make } from './dom';

// Only lazily loaded parts use this, so the shell's style.css does not carry its sheet.
adoptSheet(checkboxCss);

type KitCheckbox = HTMLLabelElement & {
    input: HTMLInputElement;
    checked: Pressed;
};

export function checkbox(
    options: Hooked & { label: string; checked?: Pressed; onChange?: (checked: boolean) => void },
): KitCheckbox {
    const label = hooked(make('label', 'kit-checkbox'), options.test) as KitCheckbox;
    const input = make('input', 'kit-checkbox__box');
    input.type = 'checkbox';
    label.append(input, make('span', 'kit-checkbox__label', options.label));
    label.input = input;
    Object.defineProperty(label, 'checked', {
        get: (): Pressed => (input.indeterminate ? 'mixed' : input.checked),
        set: (value: Pressed) => {
            input.indeterminate = value === 'mixed';
            input.checked = value === true;
        },
    });
    label.checked = options.checked ?? false;
    input.addEventListener('change', () => options.onChange?.(input.checked));
    return label;
}
