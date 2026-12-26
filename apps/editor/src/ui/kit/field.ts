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

/** What a control's panel shows: its subject, the revision the session holds, and the one the
 * values it shows were read at. */
interface Showing {
    readonly subject: string;
    readonly revision: string | null;
    readonly read: string | null;
}

/** What the person gave a control: for which subject, how many times it is still on its way to the
 * document and, once it is not, the revision it was written at; and what was read for the control
 * meanwhile, at which revision. */
interface Given {
    readonly subject: string;
    times: number;
    written: string | null;
    at: string | null;
    read: (() => void)[];
    now(): Showing;
}
const given = new Map<Element, Given>();

/** Whether what was read at revision `read` tells what was written by `written`. */
const tells = (read: string | null, written: string | null) =>
    read !== null && written !== null && BigInt(read) >= BigInt(written);

/** Keeps what the person gave `control` over the readings of what stood there before (`showRead`),
 * until one comes of the revision it was written at or a later one, as long as the panel shows the
 * same subject (`now`). The function returned is told that its command was answered: `back` shows
 * the value before one refused, unless the person has given another since. */
export function keepGiven(control: Element, now: () => Showing) {
    const { subject } = now();
    const before = given.get(control);
    const kept: Given =
        before?.subject === subject
            ? before
            : { subject, times: 0, written: null, at: null, read: [], now };
    given.set(control, kept);
    kept.times++;
    return (back?: () => void) => {
        if (--kept.times || given.get(control) !== kept) return;
        kept.written = now().revision;
        back?.();
        if (!tells(kept.at, kept.written)) return;
        given.delete(control);
        for (const show of kept.read) show();
    };
}

/** Shows in `control`, by `show`, what was read for it, unless what the person gave it for the same
 * subject stands over it (`keepGiven`). */
export function showRead(control: Element, show: () => void) {
    const kept = given.get(control);
    if (!kept) return show();
    const { subject, read } = kept.now();
    if (subject !== kept.subject || (!kept.times && tells(read, kept.written))) {
        given.delete(control);
        return show();
    }
    if (read !== kept.at) Object.assign(kept, { at: read, read: [] });
    if (kept.times) kept.read.push(show);
}

/** Whether the person is typing in `input`: it has the keyboard, and its text is another than
 * `held`, the value it was given last. A value read then leaves the text, and Escape gives the text
 * up for that value; a field they are not typing in, focused or not, shows it. */
export const typedOver = (input: HTMLInputElement, held: string) =>
    input === document.activeElement && input.value !== held;

type FieldState = {
    setDisabled(disabled: boolean): void;
    /** A multiple selection whose values differ: the control says Mixed; a field that holds a value
     * holds none. */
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
            if (control instanceof HTMLInputElement)
                setAttribute(control, 'placeholder', mixed ? 'Mixed' : placeholder);
            else if (mixed && control instanceof HTMLSelectElement) control.selectedIndex = -1;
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

/** A field whose value a model sets: setting it replaces what was last committed, and what it shows
 * unless the person is typing in it (`typedOver`). `back` shows the value before the one reported
 * last, which was refused. */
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
    const show = (value: string) => {
        const typed = typedOver(input, committed);
        committed = value;
        if (typed) return;
        setValue(input, value);
        field.setError(null);
    };
    const { setMixed } = field;
    // Configurable: a field built on this one (paint_field.ts) shows a set value too.
    const made = Object.defineProperty(field, 'value', {
        configurable: true,
        get: () => committed,
        set: show,
    }) as KitTextField;
    made.setMixed = (mixed) => {
        if (mixed) show('');
        setMixed(mixed);
    };
    made.back = () => void (made.value = before);
    return made;
}
