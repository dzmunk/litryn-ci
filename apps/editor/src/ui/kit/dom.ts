// What every kit control shares: its optional test hook, unique ids and element creation.

export type Hooked = { test?: string };
/** The event a choice made with the mouse (a menu's entry, a colour well's swatch) sends up, for
 * the shell to give the keyboard back to the pane the person was editing in. */
export const RETURN_KEYBOARD = 'kit-return-keyboard';

/** Sets the control's test hook (a literal the caller wrote) when it has one. */
export const hooked = <T extends HTMLElement>(element: T, test?: string) => {
    if (test) element.dataset.test = test;
    return element;
};

let serial = 0;
/** An id unique in the page, for labels, descriptions and controlled regions. */
export const uid = (prefix: string) => `kit-${prefix}-${++serial}`;

export const make = <K extends keyof HTMLElementTagNameMap>(
    tag: K,
    className?: string,
    text?: string,
): HTMLElementTagNameMap[K] => {
    const e = document.createElement(tag);
    if (className) e.className = className;
    if (text !== undefined) e.textContent = text;
    return e;
};

/** Sets `name` on `element` to `value`, writing only when it changes: a redraw that shows the same
 * leaves the element, and what styles it, untouched. */
export function setAttribute(element: Element, name: string, value: string) {
    if (element.getAttribute(name) !== value) element.setAttribute(name, value);
}

/** Sets a text control's value, writing only when it changes: any write, of the same text too,
 * updates the control's placeholder and draws it again. */
export function setValue(control: HTMLInputElement | HTMLTextAreaElement, value: string) {
    if (control.value !== value) control.value = value;
}

/** Says of `element` that it is at work, or no longer: its look (a turning ring, a muted row) and a
 * screen reader follow the one attribute. */
export function setBusy(element: Element, busy: boolean) {
    if (busy) setAttribute(element, 'aria-busy', 'true');
    else element.removeAttribute('aria-busy');
}

/** Shows or hides `element`, writing `hidden` only when it changes. */
export function setHidden(element: HTMLElement, hidden: boolean) {
    if (element.hidden !== hidden) element.hidden = hidden;
}

/** Shows or hides a panel beside the pages; a narrow window, where it is a drawer over them, shows
 * it only while it is `open`. */
export function showPanel(panel: HTMLElement, shown: boolean, open = shown) {
    panel.hidden = !shown;
    panel.dataset.open = String(open);
}

/** Sets or clears a boolean state attribute (`data-mixed`, `data-error`, …). */
export const flag = (element: HTMLElement, name: string, on: boolean) =>
    element.toggleAttribute(`data-${name}`, on);

/** Runs `then` once, when `element` first has a box: a part a first view does not show loads when
 * first opened, whatever hid it (a closed tab, drawer or `hidden`). When what it starts fails (code
 * that could not load), it runs again as the element's box changes next, as it is shown again. */
export function whenShown(element: HTMLElement, then: () => Promise<unknown> | void) {
    let running = false;
    const watch = new ResizeObserver(() => {
        if (running || !element.getClientRects().length) return;
        running = true;
        Promise.resolve(then()).then(
            () => watch.disconnect(),
            () => void (running = false),
        );
    });
    watch.observe(element);
}
