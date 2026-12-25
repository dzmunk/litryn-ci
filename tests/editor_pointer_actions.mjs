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
