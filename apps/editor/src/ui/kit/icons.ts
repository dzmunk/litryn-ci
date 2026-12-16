// The interface's icons: Litryn's own (glyph_data.ts), drawn in a 16-unit frame, and the
// vendored Lucide set (dependencies/lucide, generated into icon_data.ts) in a 24-unit frame for
// the names Litryn's set lacks. The only module that writes markup: the names are fixed and the
// paths are the project's own or pinned upstream bytes, so no untrusted content reaches it. An
// unknown name draws nothing.
import { GLYPHS } from './glyph_data';
import { ICONS } from './icon_data';

const iconMarkup = (name: string) =>
    Object.hasOwn(GLYPHS, name)
        ? `<svg class="icon icon--glyph" viewBox="0 0 16 16" aria-hidden="true">${GLYPHS[name]}</svg>`
        : Object.hasOwn(ICONS, name)
          ? `<svg class="icon" viewBox="0 0 24 24" aria-hidden="true">${ICONS[name]}</svg>`
          : '';
/** Draws each `[data-icon]` element's named icon first inside it. */
export function installIcons(root: ParentNode = document) {
    for (const element of root.querySelectorAll<HTMLElement>('[data-icon]')) {
        const icon = iconMarkup(element.dataset.icon!);
        if (icon) element.insertAdjacentHTML('afterbegin', icon);
    }
}
/** Puts the named icon first in `target`. */
export function prependIcon(target: HTMLElement, name: string) {
    target.insertAdjacentHTML('afterbegin', iconMarkup(name));
}
