// What every kit control shares: its optional test hook, unique ids and element creation.

export type Hooked = { test?: string };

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

/** Sets or clears a boolean state attribute (`data-mixed`, `data-error`, …). */
export const flag = (element: HTMLElement, name: string, on: boolean) =>
    element.toggleAttribute(`data-${name}`, on);
