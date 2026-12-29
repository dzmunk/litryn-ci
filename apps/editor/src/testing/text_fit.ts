// Measures of the shell's texts at the window widths its layout is made for (EDITOR_APP "Size,
// naming and styles"), for the component tests that prove none is cut short: a text wider than its
// box, or an empty field's placeholder wider than the field, is cut; only a field's own value may
// scroll.
import { make } from '../ui/kit/dom';

export const WIDTHS = [1280, 1440, 1920];
export const settle = () => new Promise((resolve) => setTimeout(resolve, 0));
/** A frame laid out and painted, what changed with it fitted anew before it was. */
export const painted = () =>
    new Promise((resolve) => requestAnimationFrame(() => setTimeout(resolve, 0)));
/** The interface's faces loaded, so that each text is measured as the editor shows it. */
export const faces = () => Promise.all([...document.fonts].map((face) => face.load()));

/** Length token `name` in a window `width` pixels wide, as tokens.css spells it. */
export function tokenAt(name: string, width: number) {
    const spelled = getComputedStyle(document.documentElement).getPropertyValue(name);
    const frame = make('iframe');
    frame.style.width = `${width}px`;
    document.body.append(frame);
    const probe = frame.contentDocument!.createElement('div');
    probe.style.width = spelled;
    frame.contentDocument!.body.append(probe);
    const length = `${probe.getBoundingClientRect().width}px`;
    frame.remove();
    return length;
}

const named = (e: Element) => {
    const hooked = e.closest<HTMLElement>('[data-test]')?.dataset.test ?? '';
    return `<${e.localName}${hooked ? ` in ${hooked}` : ''}> ${JSON.stringify(e.textContent?.trim())}`;
};

/** How wide a cut text is, and its box. */
const widths = (e: Element) => `needs ${e.scrollWidth}px, has ${e.clientWidth}px`;

/** Whether `e` is drawn: shown, and no text for assistive technology alone, which is clipped away. */
function drawn(e: Element) {
    if (e.closest('svg') || !e.checkVisibility()) return false;
    for (let at: Element | null = e; at; at = at.parentElement)
        if (getComputedStyle(at).clipPath === 'inset(50%)') return false;
    return true;
}

/** Each text shown in `root` wider than its box, and each empty field whose placeholder is. */
export function cutTexts(root: Element) {
    const cut: string[] = [];
    for (const e of root.querySelectorAll<HTMLElement>('*')) {
        if (!drawn(e)) continue;
        if (e instanceof HTMLInputElement) {
            // A field's own value may scroll; its placeholder may not.
            if (e.value || !e.placeholder) continue;
            e.value = e.placeholder;
            if (e.scrollWidth > e.clientWidth)
                cut.push(`placeholder ${named(e)} ${e.placeholder} ${widths(e)}`);
            e.value = '';
        } else if (
            // An inline element has no box of its own to cut it (its width reads 0): the box it
            // stands in is measured.
            getComputedStyle(e).display !== 'inline' &&
            [...e.childNodes].some((n) => n.nodeType === 3 && n.textContent!.trim())
        )
            if (e.scrollWidth > e.clientWidth) cut.push(`${named(e)} ${widths(e)}`);
    }
    return cut;
}
