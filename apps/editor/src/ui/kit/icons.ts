// The interface's icons: the vendored Lucide set (dependencies/lucide, generated into
// icon_data.ts), drawn in one 24-unit frame with a 1.5 stroke. The only module that writes
// markup: the names are fixed and the paths are pinned upstream bytes, so no untrusted content
// reaches it. An unknown name draws nothing.
import { ICONS } from './icon_data';

const iconMarkup = (name: string) =>
    Object.hasOwn(ICONS, name)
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
