import { assert, test } from '../../testing/browser_harness';
import type { CanvasContext, Carrier, Gestures, Press } from './installation';
import { carryPress, endPress, followPress, pressLife, waitAgain } from './waiting_press';

const POINTER = 7;

/** A page frame in `root`, as a publication's page is: its own document. */
function page(root: HTMLElement) {
    const frame = document.createElement('iframe');
    root.append(frame);
    return frame.contentDocument!;
}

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

/** A press made on `on` while its publication was on its way, waiting as an object's does. */
function waiting(g: Gestures, on: Document): Press {
    const press: Press = {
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

test('a carried press ends where it went at another press, and gives up at a cancel', (root) => {
    const g = gestures(),
        on = page(root);
    let press = waiting(g, on);
    g.waiting = null;
    const pressed = carrier();
    carryPress(g, on, press, pressed);
    pointer(on, 'pointermove', 15, 12, 1);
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
