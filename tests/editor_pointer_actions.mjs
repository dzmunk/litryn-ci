// Clicks by count at (x, y) with modifiers held (Control, Shift, Alt, Meta): a double click
// (count 2), a triple click, a Ctrl+click, a Shift+click; with `to`, the last press drags there
// before it is released (a double click's drag). Real input in both browsers: WebDriver BiDi
// pointer actions in Firefox, whose presses in one sequence count as one multiple click, and
// Chrome's mouse events with their click count.
const MODIFIER_KEYS = { Alt: '\uE00A', Control: '\uE009', Meta: '\uE03D', Shift: '\uE008' };
export async function clicksBidi(
    call,
    context,
    x,
    y,
    { count = 1, modifiers = [], to = null, button = 0 } = {},
) {
    const keys = (type) =>
        modifiers.length &&
        call('input.performActions', {
            context,
            actions: [
                {
                    type: 'key',
                    id: 'keyboard',
                    actions: modifiers.map((m) => ({ type, value: MODIFIER_KEYS[m] })),
                },
            ],
        });
    await keys('keyDown');
    const at = (p, duration = 0) => ({
        type: 'pointerMove',
        x: Math.round(p.x),
        y: Math.round(p.y),
        duration,
    });
    const presses = [];
    for (let n = 0; n < count; ++n)
        presses.push(
            { type: 'pointerDown', button },
            ...(n + 1 === count && to ? [at(to, 150)] : []),
            { type: 'pointerUp', button },
        );
    try {
        await call('input.performActions', {
            context,
            actions: [
                {
                    type: 'pointer',
                    id: 'mouse',
                    parameters: { pointerType: 'mouse' },
                    actions: [at({ x, y }), ...presses],
                },
            ],
        });
    } finally {
        await keys('keyUp');
    }
}
// A drag from the pixel nearest `a`, `dx` right and `dy` down: how a thing is moved or sized.
// Firefox's pointer stands on whole pixels, the ones nearest the two points of a `drag`, so how far
// that goes hangs on where in a pixel the page lies; this goes as far wherever it lies.
const byDistance = (drag) => (a, dx, dy) => {
    const from = { x: Math.round(a.x), y: Math.round(a.y) };
    return drag(from, { x: from.x + dx, y: from.y + dy });
};
/** Firefox's pointer by WebDriver BiDi: moved, a drag made at once, and a press held across steps,
 * so that a page can be read amid a gesture. */
export function pointerBidi(call, context) {
    const act = (...actions) =>
        call('input.performActions', {
            context,
            actions: [
                { type: 'pointer', id: 'mouse', parameters: { pointerType: 'mouse' }, actions },
            ],
        });
    const down = { type: 'pointerDown', button: 0 };
    const up = { type: 'pointerUp', button: 0 };
    const to = (at, duration) => ({
        type: 'pointerMove',
        x: Math.round(at.x),
        y: Math.round(at.y),
        duration,
    });
    const drag = (a, b) => act(to(a, 0), down, to(b, 150), up);
    return {
        move: (x, y) => act(to({ x, y }, 0)),
        drag,
        dragBy: byDistance(drag),
        // The second press of a double click (`count`) stands where the first did: Firefox counts
        // the clicks itself, anew after any move.
        hold: (at, count = 1) => act(...(count > 1 ? [] : [to(at, 50)]), down),
        // A zero duration dispatches one move. Otherwise BiDi interpolates the path.
        holdMove: (at, duration = 50) => act(to(at, duration)),
        // A hand lets go where the pointer stands, with no move first: a gesture is not helped by a
        // last move it did not make. `move` moves to `at` first, for a journey that says why.
        release: (at, move = false) => act(...(move ? [to(at, 50)] : []), up),
    };
}
/** Chrome's pointer, with the same gestures: it stands wherever it is put. */
export function pointerChrome(call) {
    const button = 'left';
    const mouse = (type, at, more) => call('Input.dispatchMouseEvent', { type, ...at, ...more });
    const holdMove = (at) => mouse('mouseMoved', at, { button, buttons: 1 });
    // Enters the origin before pressing, as the real Firefox action sequence does. Without that
    // movement, the hyphenation control observed a native-frame press followed by a release
    // delivered to the source pane. Keep real routing; do not synthesize DOM events or retry a
    // missed gesture. Chrome takes the click count as given: 2 for a double click's second press.
    const hold = async (at, clickCount = 1) => {
        await mouse('mouseMoved', at, { buttons: 0 });
        await mouse('mousePressed', at, { button, clickCount });
    };
    const release = async (at, move = false, clickCount = 1) => {
        if (move) await holdMove(at);
        await mouse('mouseReleased', at, { button, clickCount });
    };
    const drag = async (a, b) => {
        await hold(a);
        await release(b, true);
    };
    return {
        move: (x, y) => mouse('mouseMoved', { x, y }),
        drag,
        dragBy: byDistance(drag),
        hold,
        holdMove,
        release,
    };
}
// A wheel turn at (x, y) with modifiers held: Ctrl+wheel is how Chrome, Edge and Firefox deliver
// a touchpad pinch (deltaY < 0 spreads the fingers). WebDriver BiDi's wheel source beside a key
// source in Firefox, a mouse wheel event in Chrome.
export async function wheelBidi(call, context, x, y, deltaY, modifiers = []) {
    const keys = modifiers.map((m) => MODIFIER_KEYS[m]);
    await call('input.performActions', {
        context,
        actions: [
            {
                type: 'key',
                id: 'keyboard',
                actions: [
                    ...keys.map((value) => ({ type: 'keyDown', value })),
                    { type: 'pause', duration: 0 },
                    ...keys.map((value) => ({ type: 'keyUp', value })),
                ],
            },
            {
                type: 'wheel',
                id: 'wheel',
                actions: [
                    ...keys.map(() => ({ type: 'pause', duration: 0 })),
                    {
                        type: 'scroll',
                        x: Math.round(x),
                        y: Math.round(y),
                        deltaX: 0,
                        deltaY: Math.round(deltaY),
                        duration: 0,
                    },
                    ...keys.map(() => ({ type: 'pause', duration: 0 })),
                ],
            },
        ],
    });
}
/** A wheel turn at (x, y); `made` (milliseconds since the epoch) is when the event says it was
 * made, as one the page was too busy to take at once arrives after its time. */
export const wheelChrome = (call, x, y, deltaY, modifiers = [], made = undefined) =>
    call('Input.dispatchMouseEvent', {
        type: 'mouseWheel',
        x,
        y,
        deltaX: 0,
        deltaY,
        modifiers: modifiers.reduce(
            (n, m) => n + ({ Control: 2, Meta: 4, Shift: 8, Alt: 1 }[m] || 0),
            0,
        ),
        ...(made === undefined ? {} : { timestamp: made / 1000 }),
    });
export async function clicksChrome(call, x, y, { count = 1, modifiers = [], to = null } = {}) {
    const mask = modifiers.reduce(
        (n, m) => n + ({ Control: 2, Meta: 4, Shift: 8, Alt: 1 }[m] || 0),
        0,
    );
    await call('Input.dispatchMouseEvent', { type: 'mouseMoved', x, y, buttons: 0 });
    for (let n = 1; n <= count; ++n) {
        const common = { button: 'left', clickCount: n, modifiers: mask };
        await call('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, ...common });
        const end = n === count && to ? to : { x, y };
        if (end !== null && (end.x !== x || end.y !== y)) {
            for (let k = 1; k <= 4; ++k)
                await call('Input.dispatchMouseEvent', {
                    type: 'mouseMoved',
                    x: x + ((end.x - x) * k) / 4,
                    y: y + ((end.y - y) * k) / 4,
                    button: 'left',
                    buttons: 1,
                    modifiers: mask,
                });
        }
        await call('Input.dispatchMouseEvent', { type: 'mouseReleased', ...end, ...common });
    }
}

export async function rightClickChrome(call, x, y, { shift = false } = {}) {
    await call('Input.dispatchMouseEvent', { type: 'mouseMoved', x, y });
    for (const type of ['mousePressed', 'mouseReleased'])
        await call('Input.dispatchMouseEvent', {
            type,
            x,
            y,
            button: 'right',
            buttons: type === 'mousePressed' ? 2 : 0,
            clickCount: 1,
            modifiers: shift ? 8 : 0,
        });
}
