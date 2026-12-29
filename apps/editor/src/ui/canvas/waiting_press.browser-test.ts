import { assert, test } from '../../testing/browser_harness';
import {
    gestureState,
    type CanvasContext,
    type Carrier,
    type Gestures,
    type Press,
} from './installation';
import { textPresses } from './text_press';
import { treeShape } from '../../edits/geometry';
import type { PublishingState } from '../../protocol';
import {
    carryPress,
    endPress,
    followPress,
    pressLife,
    takePress,
    waitAgain,
} from './waiting_press';

const POINTER = 7;
const NO_KEYS = { shiftKey: false, altKey: false, ctrlKey: false, metaKey: false };

/** A page frame in `root`, as a publication's page is: its own document. */
function page(root: HTMLElement) {
    const frame = document.createElement('iframe');
    root.append(frame);
    return frame.contentDocument!;
}

function gestures(): Gestures {
    const g: Gestures = gestureState(() => {
        const press = g.waiting;
        if (!press) return;
        g.waiting = null;
        endPress(g, press);
    });
    return g;
}

/** A press made on `on` while its publication was on its way, waiting as an object's does. */
function waiting(g: Gestures, on: Document): Press {
    const press: Press = {
        kind: 'object',
        key: 'lead',
        shape: '',
        ordinals: '',
        document: 'd',
        context: {} as CanvasContext,
        layer: on.documentElement as unknown as SVGGraphicsElement,
        pointer: POINTER,
        x: 10,
        y: 10,
        resize: false,
        down: true,
        keyboard: true,
        timer: setTimeout(() => {}, 0),
        restore() {},
        ...pressLife(on),
    };
    g.waiting = press;
    followPress(g, press, on);
    return press;
}

function carrier() {
    const seen: string[] = [];
    let live = true;
    const c: Carrier & { seen: string[]; stop(): void } = {
        seen,
        stop: () => (live = false),
        live: () => live,
        move: (e) => void seen.push(`move ${e.clientX},${e.clientY}`),
        end: (e) => {
            live = false;
            seen.push(`end ${e.clientX},${e.clientY}`);
        },
        cancel: () => {
            live = false;
            seen.push('cancel');
        },
    };
    return c;
}

const pointer = (on: Document, type: string, x: number, y: number, buttons: number) =>
    on.body.dispatchEvent(
        new (on.defaultView as unknown as typeof window).PointerEvent(type, {
            pointerId: POINTER,
            clientX: x,
            clientY: y,
            buttons,
            bubbles: true,
        }),
    );

test('a waiting press hears its release on a page drawn after it, before it is taken', (root) => {
    const g = gestures(),
        old = page(root);
    const press = waiting(g, old);
    pointer(old, 'pointermove', 20, 20, 1);
    // A new page frame is installed while the session still reads: the press is not taken yet.
    const fresh = page(root);
    followPress(g, press, fresh);
    pointer(fresh, 'pointerup', 30, 25, 0);
    assert.equal(press.down, false, 'the release on the new page says it came up');
    assert.equal(JSON.stringify(press.to), '{"x":30,"y":25}', 'where it came up');
    g.release();
    assert.ok(press.ended.signal.aborted, 'released, nothing hears it');
});

test('a press taken, then a new-frame install, then the release on the new handle', (root) => {
    const g = gestures(),
        old = page(root);
    const press = waiting(g, old);
    // Taken still down by the installation on the old page.
    g.waiting = null;
    const first = carrier();
    carryPress(g, old, press, first);
    pointer(old, 'pointermove', 20, 20, 1);
    assert.equal(first.seen.join('; '), 'move 20,20', 'the old page carries it');
    // A new page frame replaces the installation: the press waits again, still down, and is
    // heard on the new page; the new installation adopts it.
    assert.ok(waitAgain(g), 'the carried press waits for the next installation');
    assert.equal(g.waiting, press, 'waiting again');
    assert.ok(!press.ended.signal.aborted, 'the installation ending does not end the press');
    const fresh = page(root);
    followPress(g, press, fresh);
    pointer(fresh, 'pointermove', 24, 22, 1);
    assert.equal(JSON.stringify(press.to), '{"x":24,"y":22}', 'heard while it waits');
    clearTimeout(press.timer);
    g.waiting = null;
    const second = carrier();
    carryPress(g, fresh, press, second);
    assert.equal(g.carried, press, 'adopted');
    pointer(fresh, 'pointerup', 30, 25, 0);
    assert.equal(second.seen.join('; '), 'move 30,25; end 30,25', 'it lands where released');
    assert.equal(first.seen.length, 1, 'the old carrier hears nothing more');
    assert.ok(press.ended.signal.aborted, 'released, it ends');
    assert.equal(g.carried, null, 'nothing is carried');
    pointer(fresh, 'pointerup', 40, 40, 0);
    assert.equal(second.seen.length, 2, 'it lands once');
});

test('a press that waited is the gesture of the canvas that takes it, as one begun there is', (root) => {
    const g = gestures(),
        old = page(root);
    const press = waiting(g, old);
    pointer(old, 'pointermove', 20, 20, 1);
    // The canvas drawn for the publication the press waited for: its key is what a reading that
    // draws it again keeps (overlay.ts `clear`), and its graph what a later taking checks.
    const fresh = page(root);
    const graph = {
        outcome: 0,
        nodes: [{ kind: 'frame', parent: null, owner: 0, id: 'lead' }],
        owners: [{ kind: 'page', id: 'p' }],
        frames: [],
    } as unknown as PublishingState;
    const context = { key: 'd:2:5', document: 'd', graph } as unknown as CanvasContext;
    const handle = carrier();
    g.starts.set('lead', (taken) => carryPress(g, fresh, taken, handle));
    takePress(g, press as Extract<Press, { kind: 'object' }>, context, (message) => {
        throw Error(message);
    });
    assert.equal(g.carried, press, 'taken still down, it is carried');
    assert.ok(press.kind === 'object' && press.context === context, 'the canvas that took it');
    assert.equal(press.shape, treeShape(graph), 'found by the graph it was taken on');
    pointer(fresh, 'pointerup', 30, 25, 0);
    assert.equal(handle.seen.join('; '), 'move 30,25; end 30,25', 'it lands where released');
});

test('a carried press ends where it went at another press, and gives up at a cancel', (root) => {
    const g = gestures(),
        on = page(root);
    let press = waiting(g, on);
    g.waiting = null;
    const pressed = carrier();
    carryPress(g, on, press, pressed);
    pointer(on, 'pointermove', 15, 12, 1);
    // A second finger pressed while it is down, never the primary pointer, leaves it going.
    on.body.dispatchEvent(
        new (on.defaultView as unknown as typeof window).PointerEvent('pointerdown', {
            pointerId: POINTER + 1,
            isPrimary: false,
            clientX: 50,
            clientY: 50,
            buttons: 1,
            bubbles: true,
        }),
    );
    assert.equal(pressed.seen.join('; '), 'move 15,12', 'a second finger leaves it going');
    pointer(on, 'pointerdown', 50, 50, 1);
    assert.equal(pressed.seen.join('; '), 'move 15,12; end 15,12', 'ended where it went');
    press = waiting(g, on);
    g.waiting = null;
    const cancelled = carrier();
    carryPress(g, on, press, cancelled);
    pointer(on, 'pointercancel', 15, 12, 0);
    assert.equal(cancelled.seen.join('; '), 'cancel', 'a cancel commits nothing');
    assert.ok(press.ended.signal.aborted, 'cancelled, it ends');
    press = waiting(g, on);
    g.waiting = null;
    const stopped = carrier();
    carryPress(g, on, press, stopped);
    stopped.stop();
    pointer(on, 'pointerup', 15, 12, 0);
    assert.equal(stopped.seen.length, 0, 'a gesture that no longer runs hears nothing');
    assert.ok(press.ended.signal.aborted, 'and its press ends');
});

/** Presses in text held as the canvas holds them, what became of them recorded in `heard`. */
function inText(g: Gestures) {
    const heard: string[] = [];
    // As the overlay's release: a press in text is told why it ended.
    g.release = (message, escaped) => {
        const press = g.waiting;
        if (press?.kind !== 'text') return;
        g.waiting = null;
        clearTimeout(press.timer);
        press.restore();
        endPress(g, press);
        press.ends(escaped ? 'escape' : message ? 'late' : 'replaced');
    };
    const presses = textPresses(g, () => 'guides');
    const press = (on: Document, down = true) => {
        const at = { page: 0, x: 1, y: 1, keys: NO_KEYS };
        const described = { ...at, pointer: POINTER, client: [10, 10] as [number, number], down };
        presses.wait(described, on, {
            released: (page, x, y) =>
                void heard.push(`up ${page === on ? 'on its page' : 'on another'} ${x},${y}`),
            placed: () => void heard.push('placed'),
            ended: (why) => void heard.push(why),
        });
        return described;
    };
    return { heard, presses, press };
}

const busy = (on: Document) => on.documentElement.getAttribute('aria-busy') === 'true';

test('a press in text, busy at once, comes up on the page that replaced its own', (root) => {
    const g = gestures(),
        old = page(root);
    const { heard, presses, press } = inText(g);
    const described = press(old);
    assert.ok(busy(old), 'busy at once');
    pointer(old, 'pointermove', 20, 20, 1);
    const fresh = page(root);
    presses.follow(fresh);
    assert.ok(busy(fresh), 'busy on the page that replaced it');
    pointer(fresh, 'pointerup', 30, 25, 0);
    assert.equal(
        heard.join('; '),
        'up on another 30,25',
        'its release, on the page that replaced its own',
    );
    const taken = presses.take(described)!;
    assert.equal(JSON.stringify([taken.down, taken.to]), '[false,{"x":30,"y":25}]', 'came up');
    assert.ok(!busy(old) && !busy(fresh), 'taken, busy nowhere');
    assert.equal(g.waiting, null, 'it waits no longer');
    assert.equal(presses.take(described), null, 'taken once');
});

test('a press in text taken still down drags on; Escape gives one up; a newer replaces it', (root) => {
    const g = gestures(),
        on = page(root);
    const { heard, presses, press } = inText(g);
    const down = press(on);
    const seen: string[] = [];
    presses.take(down)!.carry({
        live: () => true,
        move: (x, y) => void seen.push(`move ${x},${y}`),
        end: (x, y) => void seen.push(`end ${x},${y}`),
    });
    assert.equal(g.carried?.kind, 'text', 'carried by no installation');
    assert.ok(!waitAgain(g), 'an installation ending leaves it carried');
    pointer(on, 'pointermove', 15, 12, 1);
    pointer(on, 'pointerup', 18, 14, 0);
    assert.equal(seen.join('; '), 'move 15,12; move 18,14; end 18,14', 'it drags on');
    assert.equal(g.carried, null, 'released, it ends');
    press(on);
    on.dispatchEvent(
        new (on.defaultView as unknown as typeof window).KeyboardEvent('keydown', {
            key: 'Escape',
        }),
    );
    assert.ok(!busy(on), 'given up');
    const first = press(on);
    press(on);
    assert.equal(heard.join('; '), 'escape; replaced', 'Escape, then the newer press');
    assert.equal(presses.take(first), null, 'the one replaced waits no longer');
    presses.drop();
    assert.equal(g.waiting, null, 'its continuation ended, it ends without a word');
    assert.equal(heard.length, 2, 'nothing more is heard');
});

test('a press in text whose pointer stays selects nothing, whatever comes under it', (root) => {
    const g = gestures(),
        old = page(root);
    const { heard, presses, press } = inText(g);
    const described = press(old);
    const fresh = page(root);
    presses.follow(fresh);
    pointer(fresh, 'pointermove', 11, 12, 1);
    pointer(fresh, 'pointerup', 12, 12, 0);
    assert.equal(heard.length, 0, 'it came up nowhere else');
    const taken = presses.take(described)!;
    assert.equal(JSON.stringify([taken.down, taken.to]), '[false,null]', 'a press where it was');
    const seen: string[] = [];
    const carried = () =>
        presses.take(press(old))!.carry({
            live: () => true,
            move: (x, y) => void seen.push(`move ${x},${y}`),
            end: (x, y) => void seen.push(`end ${x},${y}`),
        });
    carried();
    pointer(old, 'pointerup', 10, 10, 0);
    carried();
    pointer(old, 'pointermove', 11, 10, 0);
    assert.equal(seen.length, 0, 'taken still down, it drags nothing as it comes up');
    assert.equal(g.carried, null, 'and ends');
    carried();
    pointer(old, 'pointermove', 20, 10, 1);
    pointer(old, 'pointerup', 11, 10, 0);
    assert.equal(seen.join('; '), 'move 20,10; move 11,10; end 11,10', 'gone and back, it drags');
});

test('a press in text carried ends once its document is replaced', (root) => {
    const g = gestures(),
        on = page(root);
    const { presses, press } = inText(g);
    const described = press(on);
    let document = 'd';
    const seen: string[] = [];
    presses.take(described)!.carry({
        live: () => document === 'd',
        move: (x, y) => void seen.push(`move ${x},${y}`),
        end: (x, y) => void seen.push(`end ${x},${y}`),
    });
    pointer(on, 'pointermove', 15, 12, 1);
    document = 'e';
    pointer(on, 'pointermove', 16, 13, 1);
    pointer(on, 'pointerup', 18, 14, 0);
    assert.equal(seen.join('; '), 'move 15,12', 'nothing moves in another document');
    assert.equal(g.carried, null, 'it ended');
});

test('a press in text taken still down but given no carrier ends', async (root) => {
    const g = gestures(),
        on = page(root);
    const { presses, press } = inText(g);
    const described = press(on),
        held = g.waiting!;
    presses.take(described);
    await Promise.resolve();
    assert.ok(held.ended.signal.aborted, 'nothing hears its pointer any more');
    assert.ok(!busy(on) && !g.carried, 'neither busy nor carried');
});

test('Escape after a click that waits goes on to its object’s handle, one drawn again included', (root) => {
    const g = gestures(),
        on = page(root);
    // The object's handle drawn again by a page since the press, and one of another object.
    const drawn = (key: string) => {
        const handle = on.createElement('div');
        handle.dataset.publishingInText = key;
        on.body.append(handle);
        return handle;
    };
    const [again, other] = [drawn('lead'), drawn('other')];
    const escape = (at: Element) =>
        at.dispatchEvent(
            new (on.defaultView as unknown as typeof window).KeyboardEvent('keydown', {
                key: 'Escape',
                bubbles: true,
                cancelable: true,
            }),
        );
    waiting(g, on);
    pointer(on, 'pointerup', 10, 10, 0);
    assert.equal(escape(again), true, 'the handle drawn again hears it');
    assert.equal(g.waiting, null, 'the click is given up');
    waiting(g, on);
    pointer(on, 'pointerup', 10, 10, 0);
    assert.equal(escape(other), false, 'elsewhere the click takes Escape itself');
    assert.equal(g.waiting, null, 'and is given up');
    waiting(g, on);
    assert.equal(escape(again), false, 'a press still down takes Escape itself');
    assert.equal(g.waiting, null, 'and is given up');
});
