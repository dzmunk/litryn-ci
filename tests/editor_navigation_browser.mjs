// Real navigation controls: HTTP refusal differs from browser/network rejection. They check the
// ordinary Firefox driver (ime_platform_driver.mjs, nested Xwayland): its navigation diagnostics and
// its command observer. The plain driver LITRYN_EDITOR_HEADLESS=1 selects has neither, so there
// the journey says so before it starts a browser.
import assert from 'node:assert/strict';
import http from 'node:http';
import { randomBytes } from 'node:crypto';
import { withEditorBrowser } from './editor_browser_driver.mjs';
const browser = process.argv[2] || 'firefox',
    secret = randomBytes(24).toString('hex');
if (process.env.LITRYN_EDITOR_HEADLESS === '1')
    throw Error(
        'editor_navigation_browser checks the ordinary Firefox driver: run it without LITRYN_EDITOR_HEADLESS',
    );
const statuses = [];
const server = http.createServer((req, res) => {
    const status = req.url === `/${secret}/` ? 200 : 403;
    statuses.push(status);
    res.writeHead(status, { 'Content-Type': 'text/html' });
    res.end('<title>Navigation control</title><p>Owned loopback fixture</p>');
});
await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', resolve);
});
const origin = `http://127.0.0.1:${server.address().port}`;
let closed = false;
try {
    await withEditorBrowser(browser, async (b) => {
        // Startup viewport completion must mean the requested CSS geometry and DPR.
        for (const [width, height] of [
            [1440, 1000],
            [1440, 1000],
            [1200, 850],
            [1440, 1000],
        ]) {
            await b.viewport(width, height);
            assert.deepEqual(
                await b.evaluate('({width:innerWidth,height:innerHeight,dpr:devicePixelRatio})'),
                { width, height, dpr: 1 },
            );
        }
        for (const params of [{ context: 'missing-viewport-context' }, {}])
            await assert.rejects(
                () =>
                    b.call('browsingContext.setViewport', {
                        ...params,
                        viewport: { width: 1440, height: 1000 },
                        devicePixelRatio: 1,
                    }),
                /no such frame|invalid argument/,
            );
        await b.navigate(`${origin}/${secret}/`);
        assert.equal(
            await b.evaluate('document.querySelector("p").textContent'),
            'Owned loopback fixture',
        );
        // An actual HTTP 403 document still completes navigation; no browser error.
        await b.navigate(`${origin}/refused`);
        assert.equal(await b.evaluate('location.pathname'), '/refused');
        assert(statuses.includes(200) && statuses.includes(403));
        await new Promise((resolve) => server.close(resolve));
        closed = true;
        const errors = [];
        for (const url of [`${origin}/${secret}/`, 'http://[invalid']) {
            await assert.rejects(
                () => b.navigate(url),
                (error) => {
                    assert.match(error.message, /Navigation diagnostics:/);
                    assert.match(error.message, /browsingContext.navigate/);
                    assert(!error.message.includes(secret));
                    errors.push(error.message);
                    return true;
                },
            );
        }
        console.log(
            JSON.stringify({
                browser: b.version,
                origin,
                live: true,
                httpRefusal: true,
                closedListener: true,
                invalidUrl: true,
                errors,
            }),
        );
    });
} finally {
    if (!closed) await new Promise((resolve) => server.close(resolve));
}
assert.equal(server.listening, false);

// One dropped outgoing viewport frame exercises the actual command deadline and
// failure observer in a real Firefox session. This is a transport negative control,
// not a reproduction or explanation of an intermittent browser resize failure.
await withEditorBrowser(browser, async (b) => {
    const send = WebSocket.prototype.send;
    let held;
    WebSocket.prototype.send = function (data) {
        const message = JSON.parse(data);
        if (message.method === 'browsingContext.setViewport') {
            assert.equal(held, undefined);
            held = message;
            return;
        }
        return send.call(this, data);
    };
    try {
        await assert.rejects(
            () => b.viewport(1440, 1000),
            (error) => {
                assert.match(error.message, /BiDi timeout browsingContext.setViewport/);
                assert.equal(error.command.id, held.id);
                const d = error.viewport;
                assert.deepEqual(d.requested, {
                    context: held.params.context,
                    viewport: { width: 1440, height: 1000 },
                    devicePixelRatio: 1,
                });
                assert.equal(d.socket.state, WebSocket.OPEN);
                assert.equal(d.browser.exit, null);
                assert.equal(d.display.exit, null);
                assert.equal(d.page.url, 'about:blank');
                assert.notDeepEqual([d.page.innerWidth, d.page.innerHeight], [1440, 1000]);
                assert.equal(d.commands.at(-1).outcome, 'timeout');
                console.log(JSON.stringify({ control: 'dropped viewport frame', diagnostic: d }));
                return true;
            },
        );
    } finally {
        WebSocket.prototype.send = send;
    }
});
