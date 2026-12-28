// A status bar text shown in whole sentences (EDITOR_APP "Messages"): as many of its sentences, in
// order, as the room the bar gives it holds whole, never an ellipsis or part of one; the others stand
// unseen, still read by assistive technology as the press's name. A press opens the whole text in a
// small panel above the bar (whole_text.ts, loaded at the first press). Its mark stays where no
// sentence fits, as at a phone's width, so the press is still there.
import { heldPart, loadPart } from '../../state/code_parts';
import { make } from '../kit/dom';
import { prependIcon } from '../kit/icons';

/** `text`'s sentences: each ends where `.`, `!` or `?` meets a space, and a lead of one or two
 * words ending in `:` ("Try this:") stands alone. */
const sentencesOf = (text: string) =>
    text.split(/(?<=[.!?])\s+|(?<=^\S+(?: \S+)?:)\s+/).filter(Boolean);

/** `text` with the words between ** set bold, as the tool hints write their keys and gestures. */
const words = (text: string) =>
    text
        .split('**')
        .map((part, k) => (k % 2 ? make('b', '', part) : document.createTextNode(part)));

const panel = heldPart(() => loadPart(() => import('./whole_text')));
const kept = new WeakMap<HTMLElement, (text: string) => void>();

/** Shows the sentences of `lines` its room holds whole, in order: from the first it does not, wider
 * than what its line leaves or on a line below, none is seen. */
function fit(lines: Element) {
    const room = lines.getBoundingClientRect();
    let past = false;
    for (const sentence of lines.children) {
        const r = sentence.getBoundingClientRect();
        past ||= r.right > room.right + 0.5 || r.bottom > room.bottom + 0.5;
        sentence.toggleAttribute('data-unseen', past);
    }
}

/** The writer of `item`'s text in whole sentences, behind a press that opens the whole of it. */
export function wholeSentences(item: HTMLElement) {
    const known = kept.get(item);
    if (known) return known;
    const press = make('button', 'status-bar__press');
    press.type = 'button';
    press.setAttribute('aria-haspopup', 'dialog');
    press.setAttribute('aria-expanded', 'false');
    const lines = make('span', 'status-bar__lines');
    press.append(lines);
    // A sentence is new with its text and changes with the faces of the interface as they load, the
    // room with the window and with what else the bar shows. They are fitted as they are laid out,
    // before the paint: writing a text reads no layout.
    const laidOut = new ResizeObserver(() => fit(lines));
    laidOut.observe(lines);
    prependIcon(press, 'info');
    let text = '';
    press.addEventListener('click', () => {
        void panel().then((part) => part.toggleWholeText(press, words(text)));
    });
    const write = (next: string) => {
        if (next !== text || !lines.childElementCount) {
            text = next;
            for (const sentence of lines.children) laidOut.unobserve(sentence);
            // A space between sentences keeps the text as written; the bar's lines show none.
            const parts: Node[] = [];
            sentencesOf(next).forEach((sentence, k) => {
                if (k) parts.push(document.createTextNode(' '));
                const whole = make('span', 'status-bar__sentence');
                whole.append(...words(sentence));
                parts.push(whole);
                laidOut.observe(whole);
            });
            lines.replaceChildren(...parts);
        }
        if (press.parentElement !== item) item.replaceChildren(press);
    };
    kept.set(item, write);
    return write;
}
