export const $ = <T extends HTMLElement = HTMLElement>(id: string) =>
    document.getElementById(id) as T;
export const encoder = new TextEncoder();
/** Shows or hides `element`, writing `hidden` only when it changes. */
export function hide(element: HTMLElement, hidden: boolean) {
    if (element.hidden !== hidden) element.hidden = hidden;
}
/** Sets `name` on `element` to `value`, writing only when it changes. */
export function attribute(element: HTMLElement, name: string, value: string) {
    if (element.getAttribute(name) !== value) element.setAttribute(name, value);
}
