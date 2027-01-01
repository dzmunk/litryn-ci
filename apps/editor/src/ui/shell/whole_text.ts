// The whole text of a status bar item shown in whole sentences (whole_sentences.ts), in a small
// panel standing against it (kit/stand_at.ts): a press elsewhere, Escape or the item's own press
// again closes it.
import css from './whole_text.css?text';
import { adoptSheet } from '../kit/adopt_sheet';
import { make } from '../kit/dom';
import { standAt } from '../kit/stand_at';

adoptSheet(css);

const panel = make('div', 'whole-text');
panel.dataset.test = 'status.whole-text';
panel.setAttribute('role', 'dialog');
panel.hidden = true;
let opener: HTMLElement | null = null;
let standing: AbortController | undefined;

function close() {
    panel.hidden = true;
    opener?.setAttribute('aria-expanded', 'false');
    opener = null;
    standing?.abort();
}

/** Opens the panel against `press` holding `text`, or closes it where it stands open there. */
export function toggleWholeText(press: HTMLElement, text: Node[]) {
    const own = opener === press;
    if (opener) close();
    if (own) return;
    panel.replaceChildren(...text);
    panel.setAttribute('aria-label', panel.textContent ?? '');
    if (!panel.isConnected) document.body.append(panel);
    panel.hidden = false;
    opener = press;
    press.setAttribute('aria-expanded', 'true');
    standing = standAt(panel, press, press, close);
}
