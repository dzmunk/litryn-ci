// Toasts: one-line messages at the bottom right, above the status bar, each with at most one
// action. A toast leaves after five seconds, and waits while the pointer or focus is on it.
import toastCss from './toast.css?text';
import { adoptSheet } from './adopt_sheet';
import { button } from './button';
import { type Hooked, hooked, make } from './dom';

// Only lazily loaded parts use this, so the shell's style.css does not carry its sheet.
adoptSheet(toastCss);

const TOAST_TIME = 5000;
type ToastOptions = Hooked & {
    text: string;
    action?: { label: string; test?: string; run: () => void };
};
export type KitToaster = { root: HTMLElement; show(options: ToastOptions): HTMLElement };

function toastElement(options: ToastOptions, close: () => void) {
    const toast = hooked(make('div', 'kit-toast'), options.test);
    toast.append(make('span', 'kit-toast__text', options.text));
    if (options.action) {
        const { label, test, run } = options.action;
        toast.append(button({ label, test, variant: 'quiet', onClick: () => (close(), run()) }));
    }
    return toast;
}

/** The toast region: a polite live region the shell mounts once. */
export function toaster(options: Hooked = {}): KitToaster {
    const root = hooked(make('div', 'kit-toast__region'), options.test);
    root.setAttribute('role', 'status');
    root.setAttribute('aria-live', 'polite');
    const show = (spec: ToastOptions) => {
        let timer = 0;
        const close = () => {
            clearTimeout(timer);
            toast.remove();
        };
        const toast = toastElement(spec, close);
        const start = () => {
            clearTimeout(timer);
            timer = window.setTimeout(close, TOAST_TIME);
        };
        const hold = () => clearTimeout(timer);
        toast.addEventListener('pointerenter', hold);
        toast.addEventListener('pointerleave', start);
        toast.addEventListener('focusin', hold);
        toast.addEventListener('focusout', start);
        root.append(toast);
        start();
        return toast;
    };
    return { root, show };
}
