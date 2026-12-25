// Fields: a label, a control, trailing marks (a unit, a provenance mark) and a message line, in
// the states a control can be in: disabled, mixed (a multiple selection with differing values),
// error and loading.
import { writeDisabled } from './steady';
import './field.css';
import {
    type Hooked,
    flag,
    focusSafeDisable,
    hooked,
    make,
    setAttribute,
    setHidden,
    setValue,
    uid,
} from './dom';
import { prependIcon } from './icons';
import { tooltip } from './tooltip';

/** Whether the person is typing in `control`: a focused text entry, whose value a read must not
 * replace. A choice or a switch shows the value read even while it has the focus. */
export const typingIn = (control: Element) =>
    control === document.activeElement &&
    control.matches('input:not([type=checkbox], [type=radio], [type=hidden]), textarea');

/** Whether a reading must leave `field` as it is: the person is typing in it, its text other than
 * the value it shows (`value`, for a field that keeps one). A reading leaves its text, its
 * selection and the keyboard; a field they are not typing in, focused or not, takes the value
 * read. */
export const typedIn = (field: { control: Element & { value?: string }; value?: string }) =>
    typingIn(field.control) && (field.value === undefined || field.control.value !== field.value);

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
        if (message.textContent !== (text ?? '')) message.textContent = text ?? '';
        setHidden(message, !text);
        flag(element, 'error', !!text);
        control.toggleAttribute('aria-invalid', !!text);
        if (text) control.setAttribute('aria-describedby', message.id);
        else control.removeAttribute('aria-describedby');
    };
}

/** A field's control: an input, a select, a button or a group with a control's `disabled`. */
type Control = HTMLElement & { disabled: boolean };

export function fieldShell<C extends Control>(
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
    const setDisabled = focusSafeDisable(control, (disabled) => {
        writeDisabled(control, disabled);
        flag(element, 'disabled', disabled);
    });
    return {
        element,
        control,
        label: caption,
        row,
        setDisabled,
        setMixed(mixed) {
            flag(element, 'mixed', mixed);
            if (control instanceof HTMLInputElement) {
                if (mixed) setValue(control, '');
                setAttribute(control, 'placeholder', mixed ? 'Mixed' : placeholder);
            } else if (mixed && control instanceof HTMLSelectElement) control.selectedIndex = -1;
        },
        setError: setError(control, element, message),
        setLoading(loading) {
            element.toggleAttribute('aria-busy', loading);
            writeDisabled(control, loading);
        },
    };
}

/** Shows a field compact: an icon, or a letter (`W`, `T`), before its control in place of its
 * label, which stays its accessible name and becomes its tooltip (two such fields share a panel's
 * row). */
export function compactField(field: KitField<HTMLElement>, lead: { icon: string } | string) {
    field.element.classList.add('kit-field--compact');
    const shown = make('span', 'kit-field__lead', typeof lead === 'string' ? lead : undefined);
    shown.setAttribute('aria-hidden', 'true');
    if (typeof lead !== 'string') prependIcon(shown, lead.icon);
    field.row.prepend(shown);
    tooltip(field.element, field.label.textContent ?? '');
}

/** A field whose value a model sets: setting it replaces what was last committed. `back` shows the
 * value before the one reported last, which was refused. */
export type KitTextField = KitField<HTMLInputElement> & { value: string; back(): void };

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
    let committed = input.value,
        before = committed;
    const commit = () => {
        if (input.value === committed) return;
        before = committed;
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
    // Configurable: a field built on this one (paint_field.ts) shows a set value too.
    const made = Object.defineProperty(field, 'value', {
        configurable: true,
        get: () => committed,
        set: (value: string) => {
            committed = value;
            setValue(input, value);
            field.setError(null);
        },
    }) as KitTextField;
    made.back = () => void (made.value = before);
    return made;
}
