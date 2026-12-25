// A right click on a page's text opens the text menu (EDITOR_APP "Text menu"); one an object took
// opened its own, and Shift keeps the browser's. Its press goes the page's own way for a press
// (`menuPress`), at once or in its turn behind what was typed or pressed before it: outside the
// selection it puts the caret where it was made, as Word does; on the selection it leaves it, for
// the menu to act on. The menu takes its turn after the press (commands/text_menu_commands.ts).

/** Where the text menu opens, in the window, and how the keyboard goes back to the page. */
type Open = (x: number, y: number, back: () => void) => void;

/** The page's text input given the keyboard again, as a menu closing returns it. */
function backToPage(frame: HTMLIFrameElement) {
    const p = frame.contentWindow?.litrynPreview;
    frame.focus({ preventScroll: true });
    p?.focusInput(p.publication);
}

/** Listens for the right click on each page document `frame` shows, once a document. */
export function textMenuPress(frame: () => HTMLIFrameElement, open: Open) {
    const pages = new WeakSet<Document>();
    return (page: Document | null) => {
        if (!page || pages.has(page)) return;
        pages.add(page);
        page.addEventListener('contextmenu', (event) => {
            if (!event.isTrusted || event.defaultPrevented || event.shiftKey) return;
            if (!(event.target as Element | null)?.closest?.('svg.page')) return;
            event.preventDefault();
            const f = frame(),
                p = f.contentWindow?.litrynPreview;
            p?.menuPress?.(p.publication, event);
            const r = f.getBoundingClientRect();
            open(r.left + event.clientX, r.top + event.clientY, () => backToPage(f));
        });
    };
}
