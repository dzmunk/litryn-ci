import { assert, test } from '../../testing/browser_harness';
import { installFreeHandles } from './free_handles';
import { installInTextHandles } from './in_text_handles';
import type { CanvasContext, Gestures, Installation, ObjectPress } from './installation';
import { KeptElements } from './kept';
import { svgFactory } from './svg';
import { endPress, followPress, pressHandle, takePress, waitAgain } from './waiting_press';

const NS = 'http://www.w3.org/2000/svg';
const POINTER = 5;

function gestures(): Gestures {
    const g: Gestures = {
        drag: null,
        crop: null,
        drawing: false,
        proposing: 0,
        waiting: null,
        carried: null,
        selected: '',
        focusFrame: '',
        starts: new Map(),
        release() {
            const press = g.waiting;
            if (!press) return;
            g.waiting = null;
            endPress(g, press);
        },
    };
    return g;
}

/** A page ten pixels to the inch holding `body 1`, an object standing in its line, and `body 2`,
 * one standing free. */
function page(root: HTMLElement) {
    const svg = document.createElementNS(NS, 'svg');
    svg.setAttribute('class', 'page');
    svg.setAttribute('viewBox', '0 0 8 10');
    svg.setAttribute('width', '80');
    svg.setAttribute('height', '100');
    for (const [key, y, free] of [
        ['body 1', 1, false],
        ['body 2', 4, true],
    ] as const) {
        const shape = document.createElementNS(NS, 'g');
        shape.setAttribute('data-object', key);
        if (free) shape.setAttribute('data-free', 'move');
        const paint = document.createElementNS(NS, 'rect');
        for (const [name, value] of Object.entries({ x: 1, y, width: 2, height: 1 }))
            paint.setAttribute(name, String(value));
        shape.append(paint);
        svg.append(shape);
    }
    root.append(svg);
    return svg;
}

type Canvas = {
    svg: SVGSVGElement;
    g: Gestures;
    sent: { kind: string; target?: string[] }[];
    reported: string[];
    kept: boolean;
    inst: Installation;
    lifetime: AbortController;
    drawn: KeptElements;
};

/** The handles of publication `key` on `c`'s page, as the Text tool's installation draws them. */
function install(c: Canvas, key: string) {
    const context = {
        key,
        document: 'd',
        revision: key,
        // A page the graph does not name: its size is its viewport's.
        graph: { frames: [], stories: [], graphics: [], images: [], layers: [], pages: [] },
        root: document,
        guidesOnly: true,
        // Each reading of the objects in text is a new map, as the session's is.
        inText: new Map([
            ['body 1', 'rectangle'],
            ['body 2', 'rectangle'],
        ]),
    } as unknown as CanvasContext;
    c.inst = {
        context,
        pages: [c.svg],
        near: new Set([c.svg]),
        held: new Set(),
        signal: c.lifetime.signal,
        svg: svgFactory(document),
        ports: {
            change: async (change: Canvas['sent'][number]) => (c.sent.push(change), true),
            selectInText() {},
        } as unknown as Installation['ports'],
        report: (message) => void c.reported.push(message),
        current: () => c.kept,
        kept: () => c.kept,
        take: (parent, key, name) => c.drawn.take(parent, key, name),
        keepCopy: (parent, key, copy) => c.drawn.keepCopy(parent, key, copy),
        add() {},
    };
    c.drawn.begin(c.inst.svg);
    installFreeHandles(c.inst, c.g, true);
    installInTextHandles(c.inst, c.g, true);
    c.drawn.settle();
}

/** The canvas on one page as overlay.ts draws it, on a publication not yet the session's
 * (`kept`). */
function canvas(root: HTMLElement) {
    const c = {
        svg: page(root),
        g: gestures(),
        sent: [],
        reported: [],
        kept: false,
        lifetime: new AbortController(),
        drawn: new KeptElements(),
    } as unknown as Canvas;
    install(c, 'first');
    return c;
}

/** `c`'s handles drawn again for publication `key`, as overlay.ts `clear` then `install` do: what
 * was drawn stays for the new installation to take, a carried drag waits again, heard on the
 * page, and the new installation's part of its key takes it. */
function again(c: Canvas, key: string) {
    const { g } = c;
    waitAgain(g);
    g.drag = null;
    g.drawing = false;
    c.lifetime.abort();
    c.lifetime = new AbortController();
    g.starts = new Map();
    const press = g.waiting;
    if (press) followPress(g, press, document);
    install(c, key);
    if (press?.kind === 'object')
        takePress(g, press, c.inst.context, (m) => void c.reported.push(m));
}

/** Client point (x, y) in inches on `svg`. */
function client(svg: SVGSVGElement, x: number, y: number) {
    const p = new DOMPoint(x, y).matrixTransform(svg.getScreenCTM()!);
    return { clientX: p.x, clientY: p.y };
}

const pointer = (type: string, at: { clientX: number; clientY: number }, buttons: number) =>
    document.body.dispatchEvent(
        new PointerEvent(type, { pointerId: POINTER, ...at, buttons, bubbles: true }),
    );

const box = (svg: SVGSVGElement, key: string) =>
    Number(
        svg
            .querySelector(`[data-publishing-in-text="${key}"], [data-publishing-free="${key}"]`)
            ?.querySelector('rect[data-outline]')
            ?.getAttribute('x'),
    );

// The page's drop caret while `run` runs: every point is on text.
async function onText(run: () => void) {
    const preview = window as unknown as { litrynPreview?: unknown };
    const shown = preview.litrynPreview;
    preview.litrynPreview = {
        publication: 'p',
        dropAt: (_: string, x: number | null) => (x === null ? null : ['at']),
    };
    try {
        run();
    } finally {
        preview.litrynPreview = shown;
    }
}

// The object `key` pressed while its publication is on its way, then read again mid-drag, and
// released: one change of `kind`.
function pressedThroughRefreshes(root: HTMLElement, key: string, kind: string) {
    const c = canvas(root);
    const y = key === 'body 1' ? 1.5 : 4.5;
    const layer = c.svg.querySelector<SVGGElement>(
        `[data-publishing-in-text="${key}"], [data-publishing-free="${key}"]`,
    )!;
    const at = client(c.svg, 1.5, y);
    // The handle's press while the publication is on its way, as its pointerdown handler makes
    // it of a trusted press.
    const event = new PointerEvent('pointerdown', { pointerId: POINTER, ...at, buttons: 1 });
    pressHandle(c.g, c.inst, layer, `in-text/${key}`, event, () => null);
    assert.equal(document.activeElement, layer, 'the handle takes the keyboard at the press');
    pointer('pointermove', client(c.svg, 1, y), 1);
    assert.equal(c.g.waiting?.kind, 'object', 'the press waits');
    c.kept = true;
    again(c, 'second');
    const press = c.g.carried as ObjectPress | null;
    assert.ok(press && !c.g.waiting, 'the publication that lands takes it, still down');
    assert.ok(c.g.drawing, 'the drag is a gesture under way');
    assert.equal(box(c.svg, key), 0.5, 'it went where the pointer went meanwhile');
    pointer('pointermove', client(c.svg, 0.5, y), 1);
    assert.equal(box(c.svg, key), 0, 'its box follows the pointer');
    // The objects in text are read again mid-drag: the handles are drawn anew.
    again(c, 'second');
    assert.equal(c.g.carried, press, 'the drag goes on through the reading');
    pointer('pointermove', client(c.svg, 1.25, y), 1);
    assert.equal(box(c.svg, key), 0.75, 'on the handle drawn anew');
    pointer('pointerup', client(c.svg, 1.25, y), 0);
    assert.equal(c.sent.map((s) => s.kind).join(), kind, 'one change, sent at the release');
    assert.equal(c.g.carried, null, 'nothing is carried after');
    assert.equal(c.g.drawing, false, 'no gesture holds the canvas');
    assert.equal(c.reported.filter(Boolean).join(), '', 'nothing refused');
}

test('in its line, a press during a refresh and a read landing mid-drag keep the drag', (root) =>
    onText(() => pressedThroughRefreshes(root, 'body 1', 'text-object-move')));

test('free, a press during a refresh and a read landing mid-drag keep the drag', (root) =>
    onText(() => pressedThroughRefreshes(root, 'body 2', 'free-move')));

test('free, a move the session refuses goes back as it was', async (root) => {
    const c = canvas(root);
    const shape = c.svg.querySelector<SVGGElement>('g[data-object="body 2"]')!;
    let answer: (landed: boolean) => void = () => {};
    onText(() => {
        const layer = c.svg.querySelector<SVGGElement>('[data-publishing-free="body 2"]')!;
        const at = client(c.svg, 1.5, 4.5);
        const event = new PointerEvent('pointerdown', { pointerId: POINTER, ...at, buttons: 1 });
        pressHandle(c.g, c.inst, layer, 'in-text/body 2', event, () => null);
        c.kept = true;
        again(c, 'second');
        // The session answers later: here, that it refused the move.
        c.inst.ports.change = (change) => {
            c.sent.push(change as Canvas['sent'][number]);
            return new Promise<boolean>((done) => (answer = done));
        };
        pointer('pointermove', client(c.svg, 2.5, 4.5), 1);
        pointer('pointerup', client(c.svg, 2.5, 4.5), 0);
    });
    assert.equal(c.sent.map((s) => s.kind).join(), 'free-move', 'one change, sent at the release');
    assert.equal(box(c.svg, 'body 2'), 2, 'its box stands where it was dropped meanwhile');
    assert.ok(shape.style.transform, 'and its paint');
    // Refused while the session holds its context a moment: the publication shown is still the
    // one the drop was drawn on.
    c.kept = false;
    answer(false);
    await new Promise((done) => setTimeout(done));
    assert.equal(box(c.svg, 'body 2'), 1, 'refused, its box goes back');
    assert.equal(shape.style.transform, '', 'and its paint');
});

test('drawn again for another publication, the handles stand as they were and nothing is written', (root) => {
    const c = canvas(root);
    const handles = '[data-publishing-in-text], [data-publishing-free]';
    const before = [...c.svg.querySelectorAll(handles)].flatMap((h) => [
        h,
        ...h.querySelectorAll('*'),
    ]);
    const seen: MutationRecord[] = [];
    const watch = new MutationObserver((records) => seen.push(...records));
    watch.observe(c.svg, { subtree: true, childList: true, attributes: true });
    // The objects in text read again: a new map, the same commands.
    again(c, 'second');
    seen.push(...watch.takeRecords());
    watch.disconnect();
    const after = [...c.svg.querySelectorAll(handles)].flatMap((h) => [
        h,
        ...h.querySelectorAll('*'),
    ]);
    assert.equal(after.length, before.length, 'as many parts');
    assert.ok(
        after.every((part, i) => part === before[i]),
        'each the element drawn before, so a press on it goes on',
    );
    const written = seen.map(
        (r) => `${r.type} ${r.attributeName ?? ''} ${(r.target as Element).localName}`,
    );
    assert.equal(written.join(', '), '', 'nothing written');
});
