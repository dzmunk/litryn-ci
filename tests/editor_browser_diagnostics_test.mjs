import assert from 'node:assert/strict';
import { EventEmitter } from 'node:events';
import {
    browserDiagnostics,
    chromeLogEntry,
    firefoxLoadLeft,
    inputRing,
    redactBrowserText,
} from './editor_browser_diagnostics.mjs';

const secret = '12345678-1234-1234-1234-123456789abc';
for (const url of [
    `http://user:password@127.0.0.1:1234/${secret}/?cookie=secret#hash`,
    `ws://127.0.0.1:1234/${secret}`,
    `file:///private/${secret}`,
    `chrome-extension://private/secret`,
]) {
    const redacted = redactBrowserText('Failure at ' + url);
    for (const value of [secret, 'password', 'cookie=secret', '/private/', '//private/'])
        assert(!redacted.includes(value), redacted);
}
for (const header of [
    'Cookie: private=value',
    'Set-Cookie: private=value; HttpOnly',
    'Authorization: Bearer private',
])
    assert.equal(redactBrowserText(header), '<redacted-header>');
assert(!redactBrowserText('/' + 'ab'.repeat(24) + '/command').includes('ab'.repeat(24)));
const child = new EventEmitter();
child.stderr = new EventEmitter();
child.pid = process.pid;
const diagnostics = browserDiagnostics(child, 'owned-profile');
diagnostics.endpoint('ws://127.0.0.1:1234/devtools/browser/private', { id: 'selected' });
diagnostics.navigation(`http://127.0.0.1:1235/${secret}/`);
for (let id = 0; id < 110; id++) diagnostics.note('send', { id, method: 'Page.navigate' });
child.stderr.emit('data', 'x'.repeat(20000) + ` error http://127.0.0.1:1235/${secret}/`);
child.emit('exit', 9, null);
const originalFetch = globalThis.fetch,
    originalError = console.error;
const output = [],
    probes = [];
globalThis.fetch = async (url, options) => {
    probes.push(url);
    assert(options.signal);
    assert.equal(options.redirect, 'manual');
    throw Error(`probe failed ${url}`);
};
console.error = (line) => output.push(line);
try {
    const error = Error(`navigation failed http://127.0.0.1:1235/${secret}/?private=yes`);
    const ring = [{ route: 'command', kind: 'undo', revision: '4', sent: 10, answered: 22 }];
    await diagnostics.report(error, { readyState: 3 }, { pageRequests: ring });
    await diagnostics.report(error, { readyState: 3 });
} finally {
    globalThis.fetch = originalFetch;
    console.error = originalError;
}
assert.equal(output.length, 1, 'one report, not repeated by cleanup');
assert.equal(probes.length, 4, 'bounded independent read-only probes');
assert(!output[0].includes(secret));
assert(!output[0].includes('private=yes'));
const report = JSON.parse(output[0]).browserBoundary;
assert(report.resources.pid1);
assert(report.resources.memory);
assert.equal(report.history.length, 96);
assert.equal(report.history.at(-1).kind, 'browser-exit');
assert(report.stderr.length <= 16384);
assert.equal(report.socketState, 3);
assert.deepEqual(report.pageRequests, [
    { route: 'command', kind: 'undo', revision: '4', sent: 10, answered: 22 },
]);
assert(report.error.startsWith('navigation failed'));
assert(report.http.error.startsWith('probe failed'));
console.log(
    'PASS browser boundary: bounded history/stderr, URL/credential redaction, independent probes, first report retained',
);

// The keys and presses a page heard, run as the browser runs it: in a page of its own.
{
    const page = new EventTarget();
    const heard = page.addEventListener.bind(page);
    let focused = true;
    page.performance = { now: () => 12.4 };
    const field = { nodeName: 'TEXTAREA', id: 'litryn-input' };
    new Function('top', 'document', 'addEventListener', `(${inputRing})()`)(
        page,
        { hasFocus: () => focused },
        heard,
    );
    const send = (type, more) => {
        const event = Object.assign(new Event(type), more);
        Object.defineProperty(event, 'target', { value: field });
        page.dispatchEvent(event);
    };
    send('keydown', { key: 'Q' });
    focused = false;
    send('beforeinput', { inputType: 'insertText', data: 'Q' });
    const on = 'textarea#litryn-input';
    assert.deepEqual(JSON.parse(JSON.stringify(page.litrynInputRing)), [
        { at: 12, event: 'keydown', on, key: 'character' },
        { at: 12, event: 'beforeinput', on, input: 'insertText', unfocused: true },
    ]);
    for (let i = 0; i < 70; ++i) send('keydown', { key: 'ArrowLeft' });
    assert.equal(page.litrynInputRing.length, 64);
    assert.equal(page.litrynInputRing[0].key, 'ArrowLeft');
    assert(!JSON.stringify(page.litrynInputRing).includes('"Q"'), 'no character typed is named');
    console.log('PASS the keys, presses and focus a page heard: bounded, no character named');
}

// A stalled diagnostic HTTP endpoint has its own short deadline. It must not
// consume another CDP command timeout or replace the first failure.
const { createServer } = await import('node:http');
const server = createServer(() => {});
await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
const stalled = new EventEmitter();
stalled.stderr = new EventEmitter();
stalled.pid = process.pid;
const bounded = browserDiagnostics(stalled, 'owned-profile');
bounded.endpoint(`ws://127.0.0.1:${server.address().port}/private`, { id: 'selected' });
const stalledOutput = [];
console.error = (line) => stalledOutput.push(line);
try {
    await bounded.report(Error('original navigation failure'), { readyState: 1 });
    assert.equal(JSON.parse(stalledOutput[0]).browserBoundary.error, 'original navigation failure');
    assert(JSON.parse(stalledOutput[0]).browserBoundary.targets.error);
} finally {
    console.error = originalError;
    server.closeAllConnections();
    await new Promise((resolve) => server.close(resolve));
}
console.log('PASS stalled read-only probes abort independently and preserve the original error');

// Chrome's errors take Firefox's log entry form, so one journey rule (no entries) fails both.
const frames = { callFrames: [{ functionName: '', url: 'http://127.0.0.1:1/', lineNumber: 1 }] };
const logged = (text, extra = {}, target = 'page') => ({
    type: 'event',
    method: 'log.entryAdded',
    params: { ...extra, text, level: 'error', source: { target } },
});
assert.deepEqual(
    chromeLogEntry({
        method: 'Runtime.consoleAPICalled',
        params: {
            type: 'error',
            args: [
                { type: 'string', value: 'Render failed' },
                { type: 'number', value: 3, description: '3' },
                { type: 'object', subtype: 'error', description: 'Error: inner' },
                { type: 'undefined' },
                { type: 'number', unserializableValue: 'NaN', description: 'NaN' },
            ],
            stackTrace: frames,
        },
    }),
    logged('Render failed 3 Error: inner undefined NaN', {
        type: 'console',
        method: 'error',
        stackTrace: frames,
    }),
);
assert.deepEqual(
    chromeLogEntry(
        {
            method: 'Runtime.consoleAPICalled',
            sessionId: 'worker-session',
            params: { type: 'assert', args: [{ type: 'string', value: 'held' }] },
        },
        'worker',
    ),
    logged('held', { type: 'console', method: 'assert', stackTrace: undefined }, 'worker'),
);
for (const type of ['log', 'info', 'warning', 'debug', 'trace'])
    assert.equal(
        chromeLogEntry({
            method: 'Runtime.consoleAPICalled',
            params: { type, args: [{ type: 'string', value: 'not an error' }] },
        }),
        undefined,
        type,
    );
assert.deepEqual(
    chromeLogEntry({
        method: 'Runtime.exceptionThrown',
        params: {
            exceptionDetails: {
                text: 'Uncaught (in promise)',
                exception: {
                    type: 'object',
                    subtype: 'error',
                    description: 'Error: lost reply\n    at answer (http://127.0.0.1:1/app.js:4:9)',
                },
                stackTrace: frames,
            },
        },
    }),
    logged('Error: lost reply', { type: 'javascript', stackTrace: frames }),
);
assert.equal(
    chromeLogEntry({
        method: 'Runtime.exceptionThrown',
        params: {
            exceptionDetails: { text: 'Uncaught', exception: { type: 'string', value: 'x' } },
        },
    }).params.text,
    'x',
    'a thrown non-error value as itself',
);
assert.equal(
    chromeLogEntry({
        method: 'Runtime.exceptionThrown',
        params: { exceptionDetails: { text: 'Script error.' } },
    }).params.text,
    'Script error.',
    'an exception without a value by its text',
);
assert.deepEqual(
    chromeLogEntry({
        method: 'Log.entryAdded',
        params: {
            entry: {
                source: 'network',
                level: 'error',
                text: 'Failed to load resource: the server responded with a status of 404 (Not Found)',
                url: 'http://127.0.0.1:1/missing',
            },
        },
    }),
    logged('Failed to load resource: the server responded with a status of 404 (Not Found)', {
        type: 'network',
        url: 'http://127.0.0.1:1/missing',
        stackTrace: undefined,
    }),
);
for (const entry of [
    { source: 'intervention', level: 'warning', text: 'only a warning' },
    { source: 'worker', level: 'error', text: "the page's copy of a worker's error" },
])
    assert.equal(chromeLogEntry({ method: 'Log.entryAdded', params: { entry } }), undefined);
for (const method of ['Runtime.executionContextCreated', 'Page.loadEventFired', 'log.entryAdded'])
    assert.equal(chromeLogEntry({ method, params: { level: 'error' } }), undefined, method);
const font = (status) => ({
    type: 'event',
    method: 'log.entryAdded',
    params: {
        type: 'javascript',
        level: 'error',
        text: `downloadable font: download failed (font-family: "Inter" style:normal weight:400 width:100 src index:0): status=${status} source: http://127.0.0.1:1/inter.woff2`,
    },
});
assert(firefoxLoadLeft(font(2152398850)), 'a font a reload stopped fetching is no failure');
assert(!firefoxLoadLeft(font(2152398878)), 'one the server refused is');
assert(!firefoxLoadLeft(logged('status=2152398850 ', {})), 'nor is any other error left out');
console.log(
    'PASS Chrome errors as Firefox log entries: console error and failed assert, uncaught exception, browser-logged error; warnings, worker copies and other events left out, and in Firefox a font whose page was left',
);

const { navigateChrome } = await import('./editor_browser_driver.mjs');
await assert.rejects(
    navigateChrome(async (method, params) => {
        assert.equal(method, 'Page.navigate');
        assert.equal(params.url, 'http://127.0.0.1:1234/private');
        return {
            frameId: 'current',
            errorText: 'net::ERR_CONNECTION_REFUSED http://127.0.0.1:1234/private?secret=yes',
        };
    }, 'http://127.0.0.1:1234/private'),
    (error) =>
        error.message ===
        'Browser navigation failed: net::ERR_CONNECTION_REFUSED http://127.0.0.1:1234/<redacted>',
);
await navigateChrome(
    async () => ({ frameId: 'current', loaderId: 'new' }),
    'http://127.0.0.1:1234/',
);
const transportError = Error('transport failed');
await assert.rejects(
    navigateChrome(async () => {
        throw transportError;
    }, 'http://127.0.0.1:1234/'),
    (error) => error === transportError,
);
console.log(
    'PASS actual Chrome navigation owner: errorText refuses, success resolves, transport failure remains original',
);

const { pointerBidi, pointerChrome } = await import('./editor_pointer_actions.mjs');
const dragCalls = [],
    a = { x: 10, y: 20 },
    b = { x: 30, y: 40 };
await pointerChrome(async (method, params) => {
    dragCalls.push([method, params]);
}).drag(a, b);
assert.deepEqual(dragCalls, [
    ['Input.dispatchMouseEvent', { type: 'mouseMoved', x: 10, y: 20, buttons: 0 }],
    [
        'Input.dispatchMouseEvent',
        { type: 'mousePressed', x: 10, y: 20, button: 'left', clickCount: 1 },
    ],
    ['Input.dispatchMouseEvent', { type: 'mouseMoved', x: 30, y: 40, button: 'left', buttons: 1 }],
    [
        'Input.dispatchMouseEvent',
        { type: 'mouseReleased', x: 30, y: 40, button: 'left', clickCount: 1 },
    ],
]);
let dragAttempts = 0;
const dragError = Error('pointer transport failed');
await assert.rejects(
    pointerChrome(async () => {
        if (++dragAttempts === 2) throw dragError;
    }).drag(a, b),
    (error) => error === dragError,
);
assert.equal(dragAttempts, 2, 'No automatic retry or later gesture after transport failure');
console.log(
    'PASS Chrome drag: explicit origin move, held-button transfer, exact release, unchanged failure',
);

// Firefox's pointer stands on whole pixels. A drag by a distance goes as far wherever in a pixel it
// starts; one between two points ends at the pixel nearest each.
for (const at of [100, 100.24, 100.5, 100.76]) {
    const moves = [];
    const pointer = pointerBidi(async (method, { actions }) => {
        assert.equal(method, 'input.performActions');
        for (const { type, x, y } of actions[0].actions)
            if (type === 'pointerMove') moves.push([x, y]);
    }, 'context');
    const from = { x: at, y: at };
    await pointer.dragBy(from, 28.3, -56.4);
    await pointer.drag(from, { x: at + 28.3, y: at - 56.4 });
    const start = Math.round(at);
    assert.deepEqual(moves, [
        [start, start],
        [start + 28, start - 56],
        [start, start],
        [Math.round(at + 28.3), Math.round(at - 56.4)],
    ]);
}
console.log('PASS Firefox drag by a distance: as far wherever in a pixel it starts');

const { stillScroll } = await import('./editor_browser_driver.mjs');
// Firefox can deliver a wheel before the compositor moves the view. A quiet
// starting position cannot count, nor can the first step of a moving scroll.
const positions = [5500, 5500, 5500, 4000, 3999, 3999, 3999];
assert.equal(
    await stillScroll(
        async () => positions.shift(),
        (at) => at < 5000,
    ),
    3999,
);
assert.equal(positions.length, 0);
console.log('PASS wheel scroll moves before two quiet polls count');
