import { ordinalsOf, STEPS } from '../../edits/geometry';
import type { PublishingState } from '../../protocol';
import { assert, test } from '../../testing/browser_harness';
import { installDrawTool } from './draw_tool';
import {
    holding,
    type CanvasContext,
    type Gestures,
    type Installation,
    type ObjectPress,
} from './installation';
import { KeptElements } from './kept';
import { svgFactory } from './svg';
import { pressLife, takePress } from './waiting_press';

function gestures(): Gestures {
    return {
        drag: null,
        crop: null,
        drawing: false,
        proposing: 0,
        waiting: null,
        carried: null,
        selected: '',
        focusFrame: '',
        starts: new Map(),
        release() {},
    };
}

/** A page of the publication in `root`: 8 by 10 inches at 10 pixels an inch, below `top` pixels. */
function page(root: HTMLElement, top = 0) {
    const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
    svg.classList.add('page');
    svg.setAttribute('viewBox', '0 0 8 10');
    svg.setAttribute('width', '80');
    svg.setAttribute('height', '100');
    Object.assign(svg.style, { position: 'absolute', left: '0', top: `${top}px` });
    root.append(svg);
    return svg;
}

/** A graph of the pages `ids`, each its own owner (an id-less one's `@pageN`). */
const pagesOf = (ids: string[]) =>
    ({
        outcome: 0,
        nodes: [],
        frames: [],
        pages: ids.map((id) => ({ id, flow: null })),
        owners: ids.map((id) => ({ kind: 'page', id: id.startsWith('@') ? '' : id })),
    }) as unknown as PublishingState;

/** `tool`'s installation on `pages`, whose graph names them `ids`, its proposals given to
 * `create`; it draws over the pages `near` (all of them unless given) and those `held` hold. */
function drawTool(
    pages: SVGSVGElement[],
    ids: string[],
    create: NonNullable<Installation['ports']['create']>,
    tool = 'image',
    { near = pages, held = [] }: { near?: SVGSVGElement[]; held?: string[] } = {},
) {
    const graph = pagesOf(ids);
    const context = {
        key: 'k',
        document: 'd',
        revision: '1',
        graph,
        root: document,
        tool,
    } as unknown as CanvasContext;
    const reported: string[] = [];
    const drawn = new KeptElements();
    drawn.begin(svgFactory(document));
    const inst: Installation = {
        context,
        pages,
        near: new Set(near),
        held: new Set(held),
        signal: new AbortController().signal,
        svg: svgFactory(document),
        ports: { create } as unknown as Installation['ports'],
        report: (message) => void reported.push(message),
        current: () => true,
        kept: () => true,
        take: (parent, key, name) => drawn.take(parent, key, name),
        keepCopy: (parent, key, copy) => drawn.keepCopy(parent, key, copy),
        add() {},
    };
    return { inst, context, reported };
}

const frame = () => new Promise<void>((resolve) => requestAnimationFrame(() => resolve()));

test('an image drawn while a completion waits lands before the completion is adopted', async (root) => {
    const g = gestures();
    let read = () => {};
    const outcome = { adopted: false, placed: '' };
    // The session's side, as publishing.ts createObject is: the image's bytes are read after the
    // drag, then the change is handed to the session.
    const svg = page(root);
    const { inst } = drawTool([svg], ['p'], (_page, _bounds, _context, handed) => {
        void new Promise<void>((resolve) => (read = resolve)).then(() => {
            outcome.placed = outcome.adopted ? 'cancelled' : 'placed';
            handed();
        });
    });
    installDrawTool(inst, g);
    // A drag made while the publication was on its way, released before it was taken.
    const box = svg.getBoundingClientRect();
    g.starts.get('draw/p')!({
        down: false,
        x: box.left + 10,
        y: box.top + 10,
        to: { x: box.left + 40, y: box.top + 30 },
    } as ObjectPress);
    // The completion's reply arrives now and is adopted once no gesture holds it.
    const completion = (async () => {
        while (holding(g)) await frame();
        outcome.adopted = true;
    })();
    await frame();
    await frame();
    assert.equal(outcome.adopted, false, 'the completion waits for the proposal');
    read();
    await completion;
    assert.equal(
        outcome.placed,
        'placed',
        'the image is placed on the publication it was drawn on',
    );
    assert.equal(g.proposing, 0, 'nothing holds the completion once the session has the change');
});

test('a drawing runs from one whole point of the page to another, as it is written', (root) => {
    const svg = page(root);
    const made: string[] = [];
    const points = (bounds: number[]) => bounds.map((n) => ((n * 72) / STEPS).toFixed(2)).join(' ');
    const { inst } = drawTool(
        [svg],
        ['p'],
        (_page, bounds) => void made.push(points(bounds)),
        'rectangle',
    );
    const g = gestures();
    installDrawTool(inst, g);
    // From 81.36pt across and 78.48pt down to 292.32pt across, past the page's foot at 720pt.
    const box = svg.getBoundingClientRect();
    g.starts.get('draw/p')!({
        down: false,
        x: box.left + 11.3,
        y: box.top + 10.9,
        to: { x: box.left + 40.6, y: box.top + 150 },
    } as ObjectPress);
    assert.equal(made.join(), '81.00 78.00 211.00 642.00', 'both corners on whole points');
});

// A box or a place in inches, as the steps a drawing is said in.
const steps = (...inches: number[]) => inches.map((n) => n * STEPS).join(',');

/** A rectangle dragged on a page from 1in, 1in to 3in, 2in while the next publication was on its
 * way, released before it came, the page standing 0 to 100 pixels down in `root` then: its press,
 * waiting for the page of `key` among the owners `owners`. */
function waitedDrawing(root: HTMLElement) {
    Object.assign(root.style, { position: 'relative', height: '240px' });
    const before = page(root);
    const drawnOn = before.getScreenCTM()!;
    const box = before.getBoundingClientRect();
    before.remove();
    const at = (inches: number) => inches * 10;
    return (key: string, owners: string[]): ObjectPress => ({
        kind: 'object',
        key,
        shape: '',
        ordinals: ordinalsOf(pagesOf(owners), key),
        document: 'd',
        context: {} as CanvasContext,
        layer: document.documentElement as unknown as SVGGraphicsElement,
        pointer: 1,
        x: box.left + at(1),
        y: box.top + at(1),
        to: { x: box.left + at(3), y: box.top + at(2) },
        resize: false,
        down: false,
        keyboard: false,
        drawnOn,
        timer: setTimeout(() => {}, 0),
        restore() {},
        ...pressLife(document),
    });
}

test('a drawing that waited goes on the page it was drawn on, where it was drawn there, or on the page under it', (root) => {
    // Drawn on page `b`; the publication now shows a page `n` where `b` was, and `b` below it.
    const press = waitedDrawing(root);
    const pages = [page(root, 0), page(root, 120)];
    const made: string[] = [];
    const { inst, context, reported } = drawTool(
        pages,
        ['n', 'b'],
        (index, bounds) => void made.push(`${index}:${bounds.join(',')}`),
        'rectangle',
    );
    const g = gestures();
    installDrawTool(inst, g);
    const report = (message: string) => void reported.push(message);
    takePress(g, press('draw/b', ['n', 'b']), context, report);
    assert.equal(made.at(-1), `1:${steps(1, 1, 2, 1)}`, 'on `b`, where it was drawn on it');
    // An id-less page's name, once a page is written before it, may name another: the drawing
    // goes on the page under it, where the pointer is on that page.
    const renumbered = press('draw/@page1', ['@page1']);
    assert.ok(renumbered.ordinals !== ordinalsOf(context.graph, 'draw/@page1'), 'owners changed');
    takePress(g, renumbered, context, report);
    assert.equal(made.at(-1), `0:${steps(1, 1, 2, 1)}`, 'on the page under it, `n`');
    // With no page under it, nothing is placed, and the canvas says so.
    const nowhere = press('draw/@page1', ['@page1']);
    nowhere.x = nowhere.y = -50;
    takePress(g, nowhere, context, report);
    assert.equal(made.length, 2, 'nothing placed');
    assert.equal(
        reported.at(-1),
        'The page changed under the drawing meanwhile: draw it again.',
        'said',
    );
});

test('a drawing that waited goes on the page it was drawn on, though the view has left that page', (root) => {
    // Drawn on page `b`; `n` now stands where `b` was, near the view, and `b` below it, which the
    // view no longer comes near: the press holds its page, drawn over wherever it stands.
    const press = waitedDrawing(root);
    const pages = [page(root, 0), page(root, 120)];
    const made: string[] = [];
    const { inst, context, reported } = drawTool(
        pages,
        ['n', 'b'],
        (index, bounds) => void made.push(`${index}:${bounds.join(',')}`),
        'rectangle',
        { near: [pages[0]!], held: ['draw/b'] },
    );
    const g = gestures();
    installDrawTool(inst, g);
    takePress(g, press('draw/b', ['n', 'b']), context, (message) => void reported.push(message));
    assert.equal(made.join(), `1:${steps(1, 1, 2, 1)}`, 'on `b`, where it was drawn on it');
    assert.equal(reported.length, 0, 'nothing said');
});
