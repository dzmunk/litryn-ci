// What the gallery's groups share: a titled group of controls and the log they report to. The
// gallery adopts its own stylesheet: a development page's styles stay out of the shell's.
import galleryCss from './gallery.css?text';
import galleryTokensCss from './tokens.css?text';
import { adoptSheet } from '../kit/adopt_sheet';

adoptSheet(galleryTokensCss);
adoptSheet(galleryCss);

/** Reports what a control did to the gallery's log (tests/editor_kit_browser.mjs reads it). */
export type Say = (text: string) => void;

export function group(title: string, ...items: Node[]) {
    const section = document.createElement('section');
    section.className = 'gallery__group';
    const h = document.createElement('h2');
    h.textContent = title;
    const row = document.createElement('div');
    row.className = 'gallery__row';
    row.append(...items);
    section.append(h, row);
    return section;
}
