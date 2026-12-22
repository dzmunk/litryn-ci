// A right click on a page's text opens the text menu (EDITOR_APP "Text menu"); one an object took
// opened its own, and Shift keeps the browser's. A right click outside the selection first puts the
// caret where it was pressed, as Word does, through the page's own route for a press that took its
// turn (`moveCaret`); one inside the selection leaves it, for the menu to act on.

/** Where the text menu opens, in the window, and how the keyboard goes back to the page. */
type Open = (x: number, y: number, back: () => void) => void;

/** The page's text input given the keyboard again, as a menu closing returns it. */
function backToPage(frame: HTMLIFrameElement) {
    const p = frame.contentWindow?.litrynPreview;
    frame.focus({ preventScroll: true });
    p?.focusInput(p.publication);
}

function pressForMenu(frame: HTMLIFrameElement, page: Document, event: MouseEvent) {
    const p = frame.contentWindow?.litrynPreview;
    const { clientX: x, clientY: y } = event;
    const inside = [...page.querySelectorAll('[data-native-edit="range"]')].some((r) => {
        const b = r.getBoundingClientRect();
        return x >= b.left && x <= b.right && y >= b.top && y <= b.bottom;
    });
    const svg = (event.target as Element).closest<SVGSVGElement>('svg.page');
    const toPage = svg?.getScreenCTM()?.inverse();
    if (inside || !p || !svg || !toPage) return;
    const at = new DOMPoint(x, y).matrixTransform(toPage);
    const index = [...page.querySelectorAll('svg.page')].indexOf(svg);
    p.moveCaret?.(p.publication, {
        key: 'press',
        shift: false,
        unit: false,
        press: { page: index, x: at.x, y: at.y, count: 1, keys: {} },
    });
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
            const f = frame();
            pressForMenu(f, page, event);
            const r = f.getBoundingClientRect();
            open(r.left + event.clientX, r.top + event.clientY, () => backToPage(f));
        });
    };
}
