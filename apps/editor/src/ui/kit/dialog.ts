// Modal dialogs: focus moves in, Tab cycles inside, Escape and Close close it, and focus returns
// to where it was.
import './dialog.css';
import { button } from './button';
import { type Hooked, RETURN_KEYBOARD, hooked, make, uid } from './dom';

type KitDialog = {
    element: HTMLDialogElement;
    body: HTMLElement;
    open(): void;
    close(): void;
    setError(text: string | null): void;
    setStatus(text: string | null): void;
};
type DialogOptions = Hooked & {
    title: string;
    body?: Node[];
    actions?: HTMLElement[];
    closeTest?: string;
    onClose?: () => void;
};

const FOCUSABLE = 'button,input,select,textarea,a[href],[tabindex]:not([tabindex="-1"])';

/** Keeps Tab and Shift+Tab inside a modal dialog: past its last control focus returns to its
 * first, and back. Returns the dialog's focusable controls, in order. Used by `dialog` and by
 * the editor's own dialogs written in markup (Export). */
export function trapFocus(d: HTMLDialogElement) {
    const focusable = () =>
        [...d.querySelectorAll<HTMLElement>(FOCUSABLE)].filter(
            // :disabled, not .disabled: a control in a disabled fieldset is disabled too.
            (e) => !e.matches(':disabled') && e.getClientRects().length > 0,
        );
    d.addEventListener('keydown', (event) => {
        if (event.key !== 'Tab' || event.defaultPrevented) return;
        const all = focusable();
        if (!all.length) return;
        const first = all[0],
            last = all[all.length - 1];
        const outside = !d.contains(document.activeElement);
        if (event.shiftKey && (document.activeElement === first || outside)) {
            event.preventDefault();
            last.focus();
        } else if (!event.shiftKey && (document.activeElement === last || outside)) {
            event.preventDefault();
            first.focus();
        }
    });
    return focusable;
}

const line = (p: HTMLElement) => (text: string | null) => {
    p.textContent = text ?? '';
    p.hidden = !text;
};

function dialogFrame(d: HTMLDialogElement, options: DialogOptions) {
    const id = uid('dialog');
    const head = make('header', 'kit-dialog__head');
    const title = make('h2', 'kit-dialog__title', options.title);
    title.id = id;
    d.setAttribute('aria-labelledby', id);
    const close = button({
        label: 'Close',
        icon: 'x',
        iconOnly: true,
        variant: 'quiet',
        test: options.closeTest,
        onClick: () => d.close(),
    });
    head.append(title, close);
    const body = make('div', 'kit-dialog__body');
    body.append(...(options.body ?? []));
    const error = make('p', 'kit-dialog__error');
    error.setAttribute('role', 'alert');
    error.hidden = true;
    const status = make('p', 'kit-dialog__status');
    status.setAttribute('role', 'status');
    status.hidden = true;
    const foot = make('footer', 'kit-dialog__actions');
    foot.append(...(options.actions ?? []));
    foot.hidden = !options.actions?.length;
    d.append(head, body, error, status, foot);
    return { close, body, error, status };
}

export function dialog(options: DialogOptions): KitDialog {
    const d = hooked(make('dialog', 'kit-dialog'), options.test);
    const { close, body, error, status } = dialogFrame(d, options);
    let returnTo: Element | null = null;
    const focusable = trapFocus(d);
    const restoreKeyboard = () => {
        // The page's frame takes the keyboard through the shell, which gives it to the page's
        // input there (RETURN_KEYBOARD); any other control takes it back itself.
        if (returnTo instanceof HTMLIFrameElement)
            d.dispatchEvent(new Event(RETURN_KEYBOARD, { bubbles: true }));
        else if (returnTo instanceof HTMLElement && returnTo.isConnected) returnTo.focus();
        returnTo = null;
    };
    d.addEventListener('close', () => {
        if (d.open) return;
        options.onClose?.();
        restoreKeyboard();
    });
    return {
        element: d,
        body,
        open() {
            if (d.open) return;
            returnTo = document.activeElement;
            if (!d.isConnected) document.body.append(d);
            d.showModal();
            (focusable().find((e) => e !== close) ?? close).focus();
        },
        close() {
            d.close();
            // The browser queues the close event. A key after confirmation can arrive
            // first, so return focus while the page still has its input.
            restoreKeyboard();
        },
        setError: line(error),
        setStatus: line(status),
    };
}

/** Where focus goes back once a control of `dialog` that work disables is enabled again: the
 * button that has it now, when the work left focus nowhere and the dialog is still open. */
export function focusReturn(dialog: HTMLDialogElement) {
    const asker = document.activeElement;
    if (!(asker instanceof HTMLButtonElement) || !dialog.contains(asker)) return null;
    return () => {
        const lost = !document.activeElement || document.activeElement === document.body;
        if (dialog.open && !asker.disabled && lost) asker.focus();
    };
}
