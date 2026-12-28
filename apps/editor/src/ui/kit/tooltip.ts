// Tooltips: a control's name or what it does, and under it the whole of a text it cuts short, where
// its value comes from (provenance.ts) and why it cannot be used now (barred.ts), once the pointer or
// the keyboard has rested on it, or at once as a control that cannot be used is pressed; any other
// press and a key hide it. What it says stands on the control and is read as it shows. One set of listeners serves
// every control, one in an open dialog too: the rest of the page stands behind that dialog, so the
// tooltip stands in it.
import './tooltip.css';
import { whyAt } from './barred';
import { make, setAttribute, uid } from './dom';

const TOOLTIP_DELAY = 500;
/** What has something to say; a barred group of controls says it at each of them. */
const SAYING = '[data-tooltip],[data-from],[data-why]:not(fieldset)';
const POINTED = `${SAYING},:disabled:not(fieldset)`;

/** The control the pointer or the keyboard is on, the wait before its tooltip, and the tooltip. */
let on: HTMLElement | null = null;
let waiting = 0;
let tip: HTMLElement | null = null;

function place(target: HTMLElement, shown: HTMLElement) {
    const r = target.getBoundingClientRect(),
        t = shown.getBoundingClientRect();
    const left = Math.min(
        Math.max(4, r.left + r.width / 2 - t.width / 2),
        innerWidth - t.width - 4,
    );
    const top = r.bottom + 6 + t.height > innerHeight ? r.top - t.height - 6 : r.bottom + 6;
    Object.assign(shown.style, { left: `${left}px`, top: `${top}px` });
}

function hide() {
    clearTimeout(waiting);
    if (tip && on?.getAttribute('aria-describedby') === tip.id)
        on.removeAttribute('aria-describedby');
    tip?.remove();
    tip = null;
}

/** The texts of `at` that are cut short, whole. */
const cutShort = (at: HTMLElement) =>
    [at, ...at.querySelectorAll<HTMLElement>('[data-whole]')]
        .filter((e) => e.hasAttribute('data-whole') && e.scrollWidth > e.clientWidth)
        .map((e) => (e instanceof HTMLInputElement ? e.value : e.textContent));

function show(target: HTMLElement) {
    const { tooltip: name = '', from = '' } = target.closest<HTMLElement>(SAYING)?.dataset ?? {};
    // A menu's item may say it in its own line instead.
    const why = target.hasAttribute('data-says') ? '' : whyAt(target);
    const said = [...cutShort(target), from, why].filter(Boolean);
    if (!target.isConnected || !(name || said.length)) return;
    tip = make('div', 'kit-tooltip');
    tip.setAttribute('role', 'tooltip');
    tip.id = uid('tip');
    if (name) tip.append(make('div', 'kit-tooltip__name', name));
    for (const line of said) tip.append(make('div', 'kit-tooltip__said', line));
    (target.closest('dialog[open]') ?? document.body).append(tip);
    if (!target.hasAttribute('aria-describedby')) target.setAttribute('aria-describedby', tip.id);
    place(target, tip);
}

/** The pointer or the keyboard is on `target` now; null, on nothing that has something to say. */
function rest(target: HTMLElement | null) {
    if (target === on) return;
    hide();
    on = target;
    if (target) waiting = window.setTimeout(() => show(target), TOOLTIP_DELAY);
}

/** The control `target` is of, or else the text it is of that may be cut short. */
const pointed = ({ target }: Event) =>
    target instanceof Element
        ? (target.closest<HTMLElement>(POINTED) ?? target.closest<HTMLElement>('[data-whole]'))
        : null;

/** Shows the tooltips of `page`'s controls, those made later too, until destroyed. */
export function showTooltips(page: Document) {
    const listening = new AbortController();
    const { signal } = listening;
    page.addEventListener('pointerover', (event) => rest(pointed(event)), { signal });
    // A finger lifted leaves too: what it pressed on goes on saying why.
    page.documentElement.addEventListener(
        'pointerleave',
        (event) => {
            if (event.pointerType !== 'touch') rest(null);
        },
        { signal },
    );
    // The keyboard on a control itself: not on one within what says something, as a field being
    // typed in.
    page.addEventListener(
        'focusin',
        (event) => {
            const target = pointed(event);
            if (target === event.target && target?.matches(':focus-visible')) rest(target);
        },
        { signal },
    );
    const left = (event: Event) => {
        if (event.target === on) rest(null);
    };
    page.addEventListener('focusout', left, { signal });
    page.addEventListener(
        'pointerdown',
        (event) => {
            hide();
            on = pointed(event);
            if (on && whyAt(on)) show(on);
        },
        { capture: true, signal },
    );
    page.addEventListener('keydown', hide, { capture: true, signal });
    return { destroy: () => listening.abort() };
}

/** A control's name with what its value is for, as its tooltip says them: "Size, for the selected
 * text". */
export const nameFor = (name: string, use: string) => (use ? `${name}, ${use}` : name);

/** Marks `element`'s text as one that may be cut short: while it is, its tooltip says it whole. */
export const saysWhole = (element: HTMLElement) => setAttribute(element, 'data-whole', '');

/** Gives `target` its tooltip's text: its name, or what it does. */
export const tooltip = (target: HTMLElement, text: string) =>
    setAttribute(target, 'data-tooltip', text);
