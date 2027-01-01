// A mouse press on the window's chrome — a panel's tab, a tool on the rail, a button on the status
// line, the workspace switch, a button of the selection's toolbar, a button, switch or choice in
// Properties, a ruler — leaves the keyboard where the person was writing, on the page or in Source, as
// Word's ribbon and status bar do: the next letter typed goes on at the caret. The keys still reach
// every control (Tab, the arrows), and a control that opens a field, menu or dialog moves the
// keyboard there itself; the dialog gives it back to the text when it closes. Fields keep it, and so
// do the Pages and Layers lists, whose choice takes the selection away from the text. A mouse choice
// in a shell menu (kit RETURN_KEYBOARD) gives the keyboard back to the text being edited.
import { RETURN_KEYBOARD } from '../kit/dom';

const CHROME = [
    '[role="tab"]',
    '#publishing-tools button',
    '.status-bar button',
    '.menu-bar__work [role="radio"]',
    '.action-bar button:not([aria-haspopup], [role="combobox"])',
    '.rulers',
    '#publishing-panel :is(button, [role="switch"], [role="radio"]):not([aria-haspopup], [role="combobox"])',
].join(', ');

/** The text has the keyboard: the page's frame, or Source's editor. */
const writing = (active: Element | null) =>
    active instanceof HTMLIFrameElement || !!active?.closest('.cm-editor');

export function keepKeyboardInText(root: Document, giveBack: () => void) {
    root.addEventListener(RETURN_KEYBOARD, giveBack);
    root.addEventListener(
        'pointerdown',
        (event) => {
            if (event.button !== 0 || event.pointerType === 'touch') return;
            const target = event.target instanceof Element ? event.target.closest(CHROME) : null;
            if (target && writing(root.activeElement)) event.preventDefault();
        },
        true,
    );
}

/** Whether the page holds the keyboard as a text's does (keyContext's 'page', where Tab is the
 * page's own), told at each key: it does once the keyboard comes to it otherwise than by Tab from
 * another control, or a key other than Tab is pressed at its caret (`caret`), and stops when the
 * keyboard goes elsewhere. A person moving through the controls with Tab passes through the page,
 * never held there. */
export function pageHolding(root: Document, frame: () => Element, caret: () => boolean) {
    let held = false,
        tabbing = false;
    root.addEventListener('focusin', (event) => {
        held = event.target === frame() && !tabbing;
    });
    return (event: KeyboardEvent) => {
        // A Tab's own move of the keyboard happens as the key's default action, before any timer.
        if (event.key === 'Tab') {
            tabbing = true;
            setTimeout(() => (tabbing = false));
        } else if (caret()) held = true;
        return held;
    };
}
