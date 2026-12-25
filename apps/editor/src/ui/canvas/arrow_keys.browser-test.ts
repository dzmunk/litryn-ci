// Arrows on an object's focused handle (arrow_keys.ts), as each handle presses them: made at once
// while the handle is kept, else remembered and made by the object's handle once kept again, drawn
// anew or not. The handles stand in a page frame, as the canvas draws them; each records the
// changes it makes.
import { STEPS } from '../../edits/geometry';
import type { PublishingState } from '../../protocol';
import { assert, test } from '../../testing/browser_harness';
import { arrowHandle, arrowOf, dropArrows, pressArrow, takeArrows } from './arrow_keys';
import {
    gestureState,
    type Arrow,
    type ArrowHandle,
    type CanvasContext,
    type Gestures,
    type Installation,
} from './installation';

const STEP = STEPS / 64;
const RIGHT = { dx: STEP, dy: 0, resize: false };
const DOWN = { dx: 0, dy: STEP, resize: false };
const WIDER = { dx: STEP, dy: 0, resize: true };
const settle = () => new Promise((resolve) => setTimeout(resolve, 0));

/** A graph of tree `nodes` (none: an empty tree). */
const graphOf = (nodes = 0) =>
    ({
        outcome: 0,
        owners: [],
        frames: [],
        nodes: Array.from({ length: nodes }, (_, n) => ({
            ...{ kind: 'graphic', parent: null, owner: 0, id: `n${n}` },
        })),
    }) as unknown as PublishingState;

type Canvas = {
    doc: Document;
    g: Gestures;
    kept: boolean;
    chosen: boolean;
    inst: Installation;
    lifetime: AbortController;
    handle: ArrowHandle;
    made: { arrow: Arrow; key: string; by: ArrowHandle }[];
    said: string[];
};

/** The canvas drawn for publication `key` of document `document` with `graph`: the handle of
 * object `body 2`, unless `without`. */
function draw(c: Canvas, key: string, graph = graphOf(), document = 'd', without = false) {
    c.lifetime.abort();
    c.lifetime = new AbortController();
    const context = { key, document, graph, root: c.doc } as unknown as CanvasContext;
    const inst = {
        context,
        signal: c.lifetime.signal,
        report: (message: string) => void c.said.push(message),
        kept: () => c.kept,
    } as Partial<Installation> as Installation;
    c.inst = inst;
    if (without) return;
    const handle: ArrowHandle = arrowHandle(inst, c.g, {
        key: 'body 2',
        layer: c.doc.querySelector('[data-object]')!,
        chosen: () => c.chosen,
        make: (arrow) => void c.made.push({ arrow, key: inst.context.key, by: handle }),
    });
    c.handle = handle;
}

/** The canvas on a page in a page frame in `root`, the handle chosen and focused, on publication
 * `first`, kept. */
function canvas(root: HTMLElement) {
    const frame = document.createElement('iframe');
    root.append(frame);
    const doc = frame.contentDocument!;
    const layer = doc.createElementNS('http://www.w3.org/2000/svg', 'g');
    layer.setAttribute('data-object', 'body 2');
    layer.setAttribute('tabindex', '0');
    const svg = doc.createElementNS('http://www.w3.org/2000/svg', 'svg');
    svg.append(layer);
    doc.body.append(svg);
    const c = {
        doc,
        g: gestureState(() => {}),
        kept: true,
        chosen: true,
        lifetime: new AbortController(),
        made: [],
        said: [],
    } as unknown as Canvas;
    draw(c, 'first');
    layer.focus();
    return c;
}

const press = (c: Canvas, arrow: Arrow) => pressArrow(c.inst, c.g, c.handle, arrow);
/** What the canvas does once drawn, or kept again (overlay.ts `take`), then a turn. */
const taken = async (c: Canvas) => {
    takeArrows(c.g, () => c.kept);
    await settle();
};
const made = (c: Canvas) => JSON.stringify(c.made.map(({ arrow, key }) => [arrow, key]));

test('an arrow is the steps it presses: a sixty-fourth of an inch, Shift an eighth, Alt sizing', () => {
    const arrow = (key: string, held: KeyboardEventInit = {}) =>
        JSON.stringify(arrowOf(new KeyboardEvent('keydown', { key, ...held })));
    assert.equal(arrow('ArrowLeft'), JSON.stringify({ dx: -STEP, dy: 0, resize: false }), 'left');
    assert.equal(arrow('ArrowRight'), JSON.stringify(RIGHT), 'right');
    assert.equal(arrow('ArrowUp'), JSON.stringify({ dx: 0, dy: -STEP, resize: false }), 'up');
    assert.equal(
        arrow('ArrowDown', { shiftKey: true }),
        JSON.stringify({ ...DOWN, dy: STEPS / 8 }),
        'Shift',
    );
    assert.equal(arrow('ArrowRight', { altKey: true }), JSON.stringify(WIDER), 'Alt sizes');
    assert.equal(arrow('ArrowRight', { ctrlKey: true }), 'null', 'Ctrl+arrow is not one');
    assert.equal(arrow('Enter'), 'null', 'nor another key');
});

test('an arrow on a handle kept is made at once; one while it is not waits for the handle kept again, never for an installation', async (root) => {
    const c = canvas(root);
    assert.ok(press(c, RIGHT), 'the handle takes it');
    assert.equal(made(c), JSON.stringify([[RIGHT, 'first']]), 'made at once');
    // The quiet completion of pending pages, which changes nothing the canvas shows: the session is
    // busy, then the same canvas is kept again.
    c.kept = false;
    assert.ok(press(c, RIGHT), 'the handle takes it while it is not kept');
    await taken(c);
    assert.equal(c.made.length, 1, 'nothing made while it is not kept');
    c.kept = true;
    await taken(c);
    assert.equal(
        made(c),
        JSON.stringify([
            [RIGHT, 'first'],
            [RIGHT, 'first'],
        ]),
        'made once kept',
    );
    assert.equal(c.said.join(), '', 'nothing said');
    await taken(c);
    assert.equal(c.made.length, 2, 'made once');
});

test('arrows pressed while the handle is not kept add up by kind, each kind made once by the handle drawn anew', async (root) => {
    const c = canvas(root);
    c.kept = false;
    for (const arrow of [RIGHT, RIGHT, DOWN, WIDER, WIDER, RIGHT]) press(c, arrow);
    assert.equal(c.said.join(), '', 'none says the document is still updating');
    const old = c.handle;
    // The publication the session was making lands: the handle drawn anew takes them.
    c.kept = true;
    draw(c, 'second');
    await taken(c);
    const moved = { dx: 2 * STEP, dy: STEP, resize: false };
    assert.equal(made(c), JSON.stringify([[moved, 'second']]), 'the moves added up, made once');
    assert.ok(c.made[0]!.by === c.handle && c.handle !== old, 'by the handle drawn anew');
    // That change is under way: what is left waits for the handle its publication draws.
    c.kept = false;
    await taken(c);
    assert.equal(c.made.length, 1, 'the next kind waits');
    c.kept = true;
    draw(c, 'third');
    await taken(c);
    draw(c, 'fourth');
    await taken(c);
    const sized = { dx: 2 * STEP, dy: 0, resize: true };
    assert.equal(
        made(c),
        JSON.stringify([
            [moved, 'second'],
            [sized, 'third'],
            [RIGHT, 'fourth'],
        ]),
        'in the order pressed, one change for each kind in turn',
    );
});

test('an arrow during the change of an earlier one is made after it, from the graph that change gives', async (root) => {
    const c = canvas(root);
    press(c, RIGHT);
    // The change is on its way.
    c.kept = false;
    press(c, RIGHT);
    press(c, RIGHT);
    await taken(c);
    assert.equal(made(c), JSON.stringify([[RIGHT, 'first']]), 'only the first, until it lands');
    c.kept = true;
    draw(c, 'second');
    await taken(c);
    const twice = { dx: 2 * STEP, dy: 0, resize: false };
    assert.equal(
        made(c),
        JSON.stringify([
            [RIGHT, 'first'],
            [twice, 'second'],
        ]),
        'then the rest',
    );
    // Kept, an arrow pressed before the remembered ones are made comes after them.
    c.kept = false;
    press(c, DOWN);
    c.kept = true;
    press(c, DOWN);
    await settle();
    const down = { dx: 0, dy: 2 * STEP, resize: false };
    assert.equal(c.made.at(-1)!.arrow.dy, down.dy, 'both made as one, at once');
    assert.equal(c.said.join(), '', 'nothing said');
});

test('Escape, a press, another choice or the keyboard elsewhere drops what is remembered; the object gone or the tree changed says so', async (root) => {
    const c = canvas(root);
    const layer = c.handle.layer as SVGGElement;
    const remembered = () => {
        c.kept = false;
        press(c, RIGHT);
        assert.ok(c.g.nudge, 'remembered');
        c.kept = true;
    };
    remembered();
    dropArrows(c.g);
    await taken(c);
    assert.equal(c.made.length, 0, 'Escape or a press drops it');
    remembered();
    c.chosen = false;
    await taken(c);
    assert.equal(c.made.length + c.said.length, 0, 'another choice drops it, saying nothing');
    c.chosen = true;
    remembered();
    layer.blur();
    await taken(c);
    assert.equal(c.made.length + c.said.length, 0, 'the keyboard elsewhere drops it');
    layer.focus();
    remembered();
    draw(c, 'second', graphOf(), 'another');
    await taken(c);
    assert.equal(c.made.length + c.said.length, 0, 'another document drops it, saying nothing');
    draw(c, 'back');
    remembered();
    draw(c, 'third', graphOf(1));
    await taken(c);
    assert.equal(c.made.length, 0, 'the tree changed: not made');
    assert.equal(c.said.join(), 'The document changed meanwhile. Try again.', 'and said');
    c.said.length = 0;
    remembered();
    draw(c, 'fourth', graphOf(1), 'd', true);
    await taken(c);
    assert.equal(c.made.length, 0, 'drawn anew with no handle for it, the object is gone');
    assert.equal(c.said.join(), 'The document changed meanwhile. Try again.', 'said');
});

test('while not kept, an arrow on a handle not chosen says the document is still updating', async (root) => {
    const c = canvas(root);
    c.kept = false;
    c.chosen = false;
    assert.ok(press(c, RIGHT), 'taken');
    assert.ok(!c.g.nudge, 'not remembered');
    assert.equal(c.said.join(), 'The document is still updating. Try again.', 'said');
    // A drag under way or a press waiting takes no arrow.
    c.g.drawing = true;
    assert.ok(!press(c, RIGHT), 'none during a drag');
    c.g.drawing = false;
    c.kept = true;
    await taken(c);
    assert.equal(c.made.length, 0, 'nothing made');
});
