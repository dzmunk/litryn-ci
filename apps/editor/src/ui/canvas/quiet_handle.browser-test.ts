import type { PageLine } from '../../native_bridge';
import { assert, test } from '../../testing/browser_harness';
import type { Installation } from './installation';
import { quietOutline, textOwns } from './quiet_handle';

const SVG = 'http://www.w3.org/2000/svg';
/** The next animation frame of `view`, a page's own: after those its handles asked for, as
 * they are called in the order asked. */
const frame = (view: Window) => new Promise((resolve) => view.requestAnimationFrame(resolve));

/** A handle over the first 100 pixels of `svg`, with the move cursor. */
function handle(svg: SVGSVGElement) {
    const layer = svg.ownerDocument.createElementNS(SVG, 'g');
    const paint = svg.ownerDocument.createElementNS(SVG, 'rect');
    for (const [name, value] of Object.entries({ width: 100, height: 100, fill: 'transparent' }))
        paint.setAttribute(name, String(value));
    layer.append(paint);
    layer.style.cursor = 'move';
    svg.append(layer);
    return { layer, paint };
}

test('a handle drawn again under a resting pointer shows what a press there does', async (root) => {
    // A page of its own, as a publication's is.
    const page = document.createElement('iframe');
    root.append(page);
    const doc = page.contentDocument!;
    // Only this test's pointer: the display's own, resting over the frame wherever it is, moves
    // nothing here (a browser sends a pointermove under it as the page changes).
    for (const type of [
        'pointermove',
        'pointerdown',
        'pointerout',
        'pointerover',
        'pointerenter',
        'pointerleave',
    ])
        page.contentWindow!.addEventListener(
            type,
            (event) => event.isTrusted && event.stopImmediatePropagation(),
            { capture: true },
        );
    doc.body.style.margin = '0';
    const svg = doc.createElementNS(SVG, 'svg');
    svg.setAttribute('width', '200');
    svg.setAttribute('height', '100');
    doc.body.append(svg);
    const owns = () => true;
    const first = handle(svg);
    const drawn = new AbortController();
    quietOutline(first.layer, drawn.signal, owns);
    first.paint.dispatchEvent(
        new PointerEvent('pointermove', { bubbles: true, clientX: 50, clientY: 50 }),
    );
    assert.equal(first.layer.style.cursor, 'text', 'the text owns a press where the pointer is');
    // The page drawn again under the pointer, which has not moved since.
    drawn.abort();
    first.layer.remove();
    const second = handle(svg);
    quietOutline(second.layer, new AbortController().signal, owns);
    await frame(page.contentWindow!);
    assert.equal(second.layer.style.cursor, 'text', 'the handle drawn again says so at once');
    // Gone from the page, the pointer rests on nothing there.
    second.paint.dispatchEvent(new PointerEvent('pointerout', { bubbles: true }));
    const third = handle(svg);
    quietOutline(third.layer, new AbortController().signal, owns);
    await frame(page.contentWindow!);
    assert.equal(third.layer.style.cursor, 'move', 'a pointer gone from the page points at none');
});

test('with the Text tool, text inked under the pointer owns the press once its page is painted', async (root) => {
    const page = document.createElement('iframe');
    root.append(page);
    const doc = page.contentDocument!;
    const view = page.contentWindow! as unknown as {
        litrynPreview: unknown;
        litrynPageLines: () => PageLine[] | null;
    };
    doc.body.style.margin = '0';
    const svg = doc.createElementNS(SVG, 'svg');
    svg.setAttribute('width', '720');
    svg.setAttribute('height', '720');
    svg.setAttribute('viewBox', '0 0 10 10');
    doc.body.append(svg);
    const { layer, paint } = handle(svg);
    paint.dataset.hit = 'wide';
    layer.dataset.reach = 'paint';
    // A line of text from 0.5in to 2in on a baseline at 1in, its glyphs 0.2in tall.
    let lines: PageLine[] | null = null;
    view.litrynPreview = { publication: 'p' };
    view.litrynPageLines = () => lines;
    const inst = { context: { root: doc, graph: { frames: [] } }, pages: [svg] };
    const owns = textOwns(inst as unknown as Installation, 0, layer, null);
    const at = {
        clientX: 72,
        clientY: 70,
        altKey: false,
        target: paint,
    } as unknown as PointerEvent;
    assert.equal(owns(at), false, 'nothing is inked while the page holds no paint of it');
    lines = [[0.5, 2, 1, 0.2, 'black']];
    assert.equal(owns(at), true, 'the text owns the press once its paint is there');
    // Entering the handle, the event names the handle, not the part of it under the pointer.
    const enter = { ...at, type: 'pointerenter', target: layer } as unknown as PointerEvent;
    assert.equal(owns(enter), true, 'entering where the text is inked, the text owns it');
    // Focus is no pointer: the handle focused shows its own cursor, asking nothing of the text.
    const errors: string[] = [];
    const heard = (event: ErrorEvent) => void errors.push(event.message);
    window.addEventListener('error', heard);
    quietOutline(layer, new AbortController().signal, owns);
    layer.dispatchEvent(new FocusEvent('focus'));
    assert.equal(layer.style.cursor, 'move', 'focused, the handle keeps its cursor');
    window.removeEventListener('error', heard);
    assert.equal(errors.join(), '', 'focus asks nothing of a point');
});
