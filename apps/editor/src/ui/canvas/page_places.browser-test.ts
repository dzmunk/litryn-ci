import { assert, test } from '../../testing/browser_harness';
import { PagePlaces, type PageSet } from './page_places';

const NS = 'http://www.w3.org/2000/svg';

/** Two pages of 5 by 4 inches at 40 pixels an inch, the second 24 pixels under the first, which
 * holds a rectangle hanging off it past its right edge and its foot, over the second page's top;
 * the document as tall again as the view below them, so that it scrolls. `centred`: the pages
 * stand in the middle of the view's width, as the editor's page frame shows them. */
function twoPages(root: HTMLElement, centred = false) {
    const doc = root.ownerDocument;
    const column = doc.createElement('div');
    column.style.display = 'flex';
    column.style.flexDirection = 'column';
    column.style.alignItems = centred ? 'center' : 'flex-start';
    column.style.gap = '24px';
    column.style.paddingBottom = `${doc.defaultView!.innerHeight}px`;
    const pages = [0, 1].map(() => {
        const page = doc.createElementNS(NS, 'svg');
        page.classList.add('page');
        for (const [name, value] of Object.entries({
            width: '200',
            height: '160',
            viewBox: '0 0 5 4',
        }))
            page.setAttribute(name, value);
        page.style.overflow = 'visible';
        column.append(page);
        return page;
    });
    const hanging = doc.createElementNS(NS, 'rect');
    for (const [name, value] of Object.entries({ x: '4.5', y: '3.5', width: '1', height: '2' }))
        hanging.setAttribute(name, value);
    pages[0]!.append(hanging);
    root.append(column);
    const set = {
        pages,
        context: { root: doc, graph: { pages: [{ id: 'p1' }, { id: 'p2' }] } },
    } as unknown as PageSet;
    return { set, pages };
}

/** The point `x`, `y` pixels from page `page`'s corner, in the view. */
const at = (page: Element, x: number, y: number) => {
    const box = page.getBoundingClientRect();
    return { clientX: box.left + x, clientY: box.top + y };
};

const frames = (view: Window) =>
    new Promise((done) => view.requestAnimationFrame(() => view.requestAnimationFrame(done)));

/** A page frame of 600 by 300 pixels that has drawn, its window and its document's body: a new
 * frame hears of its size in its first step. */
async function pageFrame(root: HTMLElement) {
    const frame = document.createElement('iframe');
    frame.style.cssText = 'width: 600px; height: 300px; border: 0';
    root.append(frame);
    const view = frame.contentWindow!;
    const body = frame.contentDocument!.body;
    body.style.margin = '0';
    await frames(view);
    return { frame, view, body };
}

/** Whether two points of a page are one, to within the rounding of their matrices. */
const near = (a: { x: number; y: number }, b: { x: number; y: number }) =>
    Math.abs(a.x - b.x) < 1e-6 && Math.abs(a.y - b.y) < 1e-6;

test('the page under a point is the one whose box holds it, whatever is drawn there', async (root) => {
    const { frame, view, body } = await pageFrame(root);
    const { set, pages } = twoPages(body);
    const [first, second] = pages as [SVGSVGElement, SVGSVGElement];
    const places = new PagePlaces(() => true);
    places.press(set, first, at(first, 100, 80));
    assert.equal(places.under(set, at(first, 100, 80)), 0, 'inside the first page');
    assert.equal(
        places.under(set, at(second, 190, 10)),
        1,
        "inside the second page's top, under what hangs off the first",
    );
    assert.equal(places.under(set, at(first, 210, 150)), -1, 'off both, over what hangs off one');
    assert.equal(places.under(set, at(first, 100, 172)), -1, 'between them');
    const { x, y } = places.point(set, second, at(second, 190, 10));
    assert.ok(
        Math.abs(x - 4.75) < 1e-6 && Math.abs(y - 0.25) < 1e-6,
        `the point in the second page's inches: ${x}, ${y}`,
    );
    // Scrolled, the pages are read again: the point that was between them is on the second now.
    const between = at(first, 100, 172);
    view.scrollTo(0, 50);
    await frames(view);
    assert.equal(places.under(set, between), 1, 'read again after a scroll');
    frame.remove();
});

test('pages their frame moves move no gesture, and a scroll is followed', async (root) => {
    const { frame, view, body } = await pageFrame(root);
    const { set, pages } = twoPages(body, true);
    const first = pages[0]!;
    // What the gesture hears first, the event is heard after it.
    const heard = (type: string) =>
        new Promise((done) => view.addEventListener(type, done, { once: true }));
    const places = new PagePlaces(() => true);
    const pressed = at(first, 100, 80);
    places.press(set, first, pressed);
    const start = places.point(set, first, pressed);
    // The frame narrows: its pages, in its middle, move left under the pointer, which stays where
    // it pressed.
    const resized = heard('resize');
    frame.style.width = '400px';
    await resized;
    assert.equal(at(first, 100, 80).clientX, pressed.clientX - 100, 'the page moved');
    const still = places.point(set, first, pressed);
    assert.ok(near(still, start), `still on the point pressed: ${still.x}, ${still.y}`);
    assert.equal(places.under(set, pressed), 0, 'and on the page pressed');
    const moved = places.point(set, first, { ...pressed, clientX: pressed.clientX + 40 });
    assert.ok(near(moved, { x: start.x + 1, y: start.y }), `an inch to the right: ${moved.x}`);
    // Scrolled, the view moves under the pointer, and the gesture follows what it is then over.
    const scrolled = heard('scroll');
    view.scrollTo(0, 40);
    await scrolled;
    const followed = places.point(set, first, pressed);
    assert.ok(near(followed, { x: start.x, y: start.y + 1 }), `an inch down: ${followed.y}`);
    frame.remove();
});
