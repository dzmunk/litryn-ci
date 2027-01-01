// The one message line (docs/EDITOR_APP.md "Messages"): a confirmation stands in the
// status bar, a refusal beside the place it concerns (the caret on the page or in Source, or the
// selected object), else in the status bar. It keeps its place in the bar, which never changes
// height, and stays until the person acts again or another message replaces it; no timer
// removes it.
import type { MessageKind } from '../../messages/say';
import { tooltip } from '../kit/tooltip';
import { wholeSentences } from './whole_sentences';

/** Where the person works: the page's caret, else the selected object's handles, in the page
 * frame's window; or the caret in `source`, Source's pane. */
export function placeOf(frame: HTMLIFrameElement, page: boolean, source: Element): DOMRect | null {
    if (!page) {
        const cursor = source.querySelector('.cm-cursor-primary, .cm-cursor');
        const r = cursor?.getBoundingClientRect();
        return r && r.height ? r : null;
    }
    const doc = frame.contentDocument;
    if (!doc) return null;
    const box = frame.getBoundingClientRect();
    const caret = doc.querySelector('[data-native-edit=caret]');
    const rects = caret
        ? [caret.getBoundingClientRect()]
        : [...doc.querySelectorAll('[data-publishing-resize]')].map((e) =>
              e.getBoundingClientRect(),
          );
    if (!rects.length) return null;
    const left = Math.min(...rects.map((r) => r.left)),
        top = Math.min(...rects.map((r) => r.top)),
        right = Math.max(...rects.map((r) => r.right)),
        bottom = Math.max(...rects.map((r) => r.bottom));
    // Only a place the person can see: one scrolled out of the frame has none.
    if (bottom < 0 || top > box.height || right < 0 || left > box.width) return null;
    return new DOMRect(box.left + left, box.top + top, right - left, bottom - top);
}

/** From `pane`'s left to its right, less the side panels, which stand over it in a narrow window. */
function clearOfPanels(pane: Element) {
    let { left, right } = pane.getBoundingClientRect();
    const middle = (left + right) / 2;
    const workspace = pane.closest('#authoring-workspace');
    for (const panel of workspace?.querySelectorAll('#pages-panel, #publishing-panel') ?? []) {
        const r = panel.getBoundingClientRect();
        if (!r.width) continue;
        if (r.left > middle) right = Math.min(right, r.left);
        else left = Math.max(left, r.right);
    }
    return { left, right };
}

/** Shows `text` as a message of `kind`, beside `at` for a refusal that has a place, within the
 * pane that holds it (`pane`): never over the side panels, whose controls it would cover. */
export function showNotice(
    notice: HTMLElement,
    text: string,
    kind: MessageKind,
    at: DOMRect | null,
    pane: Element,
) {
    tooltip(notice, text);
    notice.hidden = !text;
    notice.dataset.kind = kind;
    const beside = !!text && kind === 'refusal' && !!at;
    // Beside its place it is read whole; in the bar, in its whole sentences (whole_sentences.ts).
    if (beside) notice.textContent = text;
    else wholeSentences(notice)(text);
    notice.classList.toggle('status-bar__notice--beside', beside);
    if (!beside) {
        notice.style.left = notice.style.top = '';
        return;
    }
    const gap = 6,
        { left, right } = clearOfPanels(pane),
        width = Math.min(360, right - left - 16);
    notice.style.maxWidth = `${width}px`;
    notice.style.left = `${Math.max(left + 8, Math.min(at!.left, right - width - 8))}px`;
    // Below the place, or above it when the window ends first.
    const below = at!.bottom + gap;
    notice.style.top = `${below + 60 > window.innerHeight ? Math.max(8, at!.top - gap - 48) : below}px`;
}

/** A refusal is read once the person acts again: their next key or click removes it, but for a
 * press on it, which opens the whole of it, or in its whole text (whole_text.ts). */
export function dismissOnAction(notice: HTMLElement) {
    const read = (event: Event) => {
        const target = event.target as Element;
        if (notice.contains(target) || target.closest?.('.whole-text')) return;
        if (!notice.hidden && notice.dataset.kind === 'refusal') {
            notice.hidden = true;
            notice.textContent = '';
        }
    };
    window.addEventListener('keydown', read, true);
    window.addEventListener('pointerdown', read, true);
}
