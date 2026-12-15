// The one message line (docs/EDITOR_APP.md "Messages"): a confirmation stands in the
// status bar, a refusal beside the place it concerns (the caret on the page or in Source, or the
// selected object), else in the status bar. It keeps its place in the bar, which never changes
// height, and stays until the person acts again or another message replaces it; no timer
// removes it.
import type { MessageKind } from '../../messages/say';

/** Where the person works: the page's caret, else the selected object's handles, in the page
 * frame's window; or Source's caret (`cursor`). */
export function placeOf(
    frame: HTMLIFrameElement,
    page: boolean,
    cursor: Element | null,
): DOMRect | null {
    if (!page) {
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

/** Shows `text` as a message of `kind`, beside `at` for a refusal that has a place. */
export function showNotice(
    notice: HTMLElement,
    text: string,
    kind: MessageKind,
    at: DOMRect | null,
) {
    notice.textContent = text;
    notice.title = text;
    notice.hidden = !text;
    notice.dataset.kind = kind;
    const beside = !!text && kind === 'refusal' && !!at;
    notice.classList.toggle('status-bar__notice--beside', beside);
    if (!beside) {
        notice.style.left = notice.style.top = '';
        return;
    }
    const gap = 6,
        width = Math.min(360, window.innerWidth - 16);
    notice.style.maxWidth = `${width}px`;
    notice.style.left = `${Math.max(8, Math.min(at!.left, window.innerWidth - width - 8))}px`;
    // Below the place, or above it when the window ends first.
    const below = at!.bottom + gap;
    notice.style.top = `${below + 60 > window.innerHeight ? Math.max(8, at!.top - gap - 48) : below}px`;
}

/** A refusal is read once the person acts again: their next key or click removes it. */
export function dismissOnAction(notice: HTMLElement) {
    const read = () => {
        if (!notice.hidden && notice.dataset.kind === 'refusal') {
            notice.hidden = true;
            notice.textContent = '';
        }
    };
    window.addEventListener('keydown', read, true);
    window.addEventListener('pointerdown', read, true);
}
