// Fields: a label, a control, trailing marks (a unit, a provenance mark) and a message line, in
// the states a control can be in: disabled, mixed (a multiple selection with differing values),
// error and loading.
import './field.css';
import { type Hooked, flag, hooked, make, uid } from './dom';

type FieldState = {
    setDisabled(disabled: boolean): void;
    /** A multiple selection whose values differ: the control is empty and says Mixed. */
    setMixed(mixed: boolean): void;
    /** A refusal for the entered value; null clears it. */
    setError(message: string | null): void;
    setLoading(loading: boolean): void;
};
export type KitField<C extends HTMLElement> = FieldState & {
    element: HTMLElement;
    control: C;
    label: HTMLLabelElement;
    /** The control's row: trailing marks (a provenance mark) are appended here. */
    row: HTMLElement;
};

function setError(control: HTMLElement, element: HTMLElement, message: HTMLElement) {
    return (text: string | null) => {
        message.textContent = text ?? '';
        message.hidden = !text;
        flag(element, 'error', !!text);
        control.toggleAttribute('aria-invalid', !!text);
        if (text) control.setAttribute('aria-describedby', message.id);
        else control.removeAttribute('aria-describedby');
    };
}

export function fieldShell<C extends HTMLInputElement | HTMLSelectElement>(
    label: string,
    control: C,
    test: string | undefined,
    extra: HTMLElement[] = [],
): KitField<C> {
    const element = hooked(make('div', 'kit-field'), test);
    const id = uid('field');
    const caption = make('label', 'kit-field__label', label);
    caption.htmlFor = id;
    control.id = id;
    const row = make('div', 'kit-field__row');
    row.append(control, ...extra);
    const message = make('p', 'kit-field__message');
    message.id = `${id}-message`;
    message.hidden = true;
    element.append(caption, row, message);
    const placeholder = control instanceof HTMLInputElement ? control.placeholder : '';
    return {
        element,
        control,
        label: caption,
        row,
        setDisabled(disabled) {
            control.disabled = disabled;
            flag(element, 'disabled', disabled);
        },
        setMixed(mixed) {
            flag(element, 'mixed', mixed);
            if (control instanceof HTMLInputElement) {
                if (mixed) control.value = '';
                control.placeholder = mixed ? 'Mixed' : placeholder;
            } else if (mixed) control.selectedIndex = -1;
        },
        setError: setError(control, element, message),
        setLoading(loading) {
            element.toggleAttribute('aria-busy', loading);
            control.disabled = loading;
        },
    };
}

/** A field whose value a model sets: setting it replaces what was last committed. */
export type KitTextField = KitField<HTMLInputElement> & { value: string };

/** Free text, reported when committed (Enter or leaving the field), never per keystroke. */
export function textField(
    options: Hooked & {
        label: string;
        value?: string;
        placeholder?: string;
        maxLength?: number;
        onCommit?: (value: string) => void;
    },
): KitTextField {
    const input = make('input', 'kit-field__input');
    input.value = options.value ?? '';
    input.placeholder = options.placeholder ?? '';
    if (options.maxLength) input.maxLength = options.maxLength;
    const field = fieldShell(options.label, input, options.test);
    let committed = input.value;
    const commit = () => {
        if (input.value === committed) return;
        committed = input.value;
        options.onCommit?.(input.value);
    };
    input.addEventListener('change', commit);
    input.addEventListener('keydown', (event) => {
        if (event.key === 'Enter') commit();
        if (event.key === 'Escape' && input.value !== committed) {
            event.stopPropagation();
            input.value = committed;
        }
    });
    return Object.defineProperty(field, 'value', {
        get: () => committed,
        set: (value: string) => {
            committed = input.value = value;
            field.setError(null);
        },
    }) as KitTextField;
}
