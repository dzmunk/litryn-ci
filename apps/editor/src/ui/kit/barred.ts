// What keeps a control from being used now. The reason is the one thing that disables a control: it
// stands in its tooltip, under its name (tooltip.ts), and a screen reader reads it as the control's
// description, so no control is ever grey without saying why. '' is a control that can be used.
import { setAttribute } from './dom';

/** What can be barred: an input, a select, a button, a fieldset or a group with a control's
 * `disabled`. */
export type Barrable = HTMLElement & { disabled: boolean };

/** Bars `control` for the reason `why`, or frees it (''), writing only what changes. `shown` is what
 * the person points at to read it where that is more than the control, as a field is. */
export function bar(control: Barrable, why: string, shown: HTMLElement = control) {
    if (control.disabled !== !!why) control.disabled = !!why;
    if (why) {
        setAttribute(control, 'aria-description', why);
        setAttribute(shown, 'data-why', why);
    } else {
        control.removeAttribute('aria-description');
        shown.removeAttribute('data-why');
    }
}

/** Bars `control` with `apply`, except that a control with the focus is barred only once it is left:
 * disabling it would drop the focus and what is being entered (a field never goes grey under the
 * person mid-edit). Returns the setter. */
export function focusSafeBar(control: Barrable, apply: (why: string) => void) {
    let wanted = '';
    control.addEventListener('focusout', () => {
        if (wanted && !control.disabled) apply(wanted);
    });
    return (why: string) => {
        wanted = why;
        if (!why || !control.contains(document.activeElement)) apply(why);
    };
}

/** Why `at` cannot be used now, from the nearest that says so: '' where the control there can be used,
 * though what holds it is barred (a field's own mark), or nothing bars it. */
export function whyAt(at: Element) {
    const control = at.closest('button, input, select, textarea');
    if (control && !control.matches(':disabled')) return '';
    return at.closest<HTMLElement>('[data-why]')?.dataset.why ?? '';
}
