// The journey error rule's negative control: every error a page reports reaches `b.errors` in
// both browsers, in one form, so a journey that requires no errors fails on the same evidence in
// Chrome and Firefox. A loopback fixture reports deliberate errors from the page, a same-site
// frame, a cross-site (out-of-process) frame and dedicated workers in each; warnings and ordinary
// messages are not errors. argv: [worker] browser (the worker is not used).
import assert from 'node:assert/strict';
import http from 'node:http';
import { withEditorBrowser } from './editor_browser_driver.mjs';

const browser = process.argv.at(-1);
const script = (name) =>
    `console.error('${name} console.error', 2);` +
    `console.assert(false, '${name} failed assert');` +
    `console.assert(true, '${name} passing assert');` +
    `console.warn('${name} warning');console.log('${name} log');console.info('${name} info');` +
    `Promise.reject(Error('${name} rejection'));` +
    `setTimeout(()=>{throw Error('${name} uncaught')});`;
const pages = {
    '/clean': '<p>No errors</p><script>console.log("clean");console.warn("clean warning")</script>',
    '/': `<iframe src="/frame"></iframe><iframe id="remote"></iframe><script>
        remote.src = location.href.replace('127.0.0.1', 'localhost') + 'remote';
        new Worker('/worker.js?page');${script('page')}</script>`,
    '/frame': `<script>${script('frame')}</script>`,
    '/remote': `<script>new Worker('/worker.js?remote');${script('remote frame')}</script>`,
};
const server = http.createServer((req, res) => {
    const url = new URL(req.url, 'http://127.0.0.1');
    if (url.pathname === '/worker.js') {
        res.writeHead(200, { 'Content-Type': 'text/javascript' });
        res.end(script(`${url.search.slice(1)} worker`));
    } else if (url.pathname in pages) {
        res.writeHead(200, { 'Content-Type': 'text/html' });
        // No favicon request: this fixture's only failed loads are the deliberate ones.
        res.end(`<!doctype html><link rel="icon" href="data:,">${pages[url.pathname]}`);
    } else {
        res.writeHead(404);
        res.end();
    }
});
await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', resolve);
});
const origin = `http://127.0.0.1:${server.address().port}`;
// The rule each journey applies to its page's errors (`check(!b.errors.length, ...)`).
const journeyRule = (b) => assert(!b.errors.length, JSON.stringify(b.errors));
const sources = ['page', 'frame', 'remote frame', 'page worker', 'remote worker'];
const expected = sources
    .flatMap((name) => [
        `${name} console.error 2`,
        `${name} failed assert`,
        `Error: ${name} rejection`,
        `Error: ${name} uncaught`,
    ])
    .sort();
try {
    await withEditorBrowser(browser, async (b) => {
        await b.navigate(`${origin}/clean`);
        await b.evaluate('new Promise((resolve) => setTimeout(resolve, 200))');
        journeyRule(b);
        await b.navigate(`${origin}/`);
        await b.wait(() => b.errors.length >= expected.length);
        const entries = b.errors.map((e) => e.params);
        for (const entry of entries) {
            assert.equal(entry.level, 'error');
            assert(['console', 'javascript'].includes(entry.type), JSON.stringify(entry));
        }
        const texts = entries.map((e) => e.text);
        assert.deepEqual(texts.sort(), expected, JSON.stringify(entries));
        assert.throws(() => journeyRule(b), /page console\.error/);
        // A failed load the page asks for: Chrome logs it, and Firefox's log records none.
        await b.evaluate(`fetch('/missing').then((r) => r.status)`);
        if (!b.firefox) {
            await b.wait(() => b.errors.length > expected.length);
            assert.equal(b.errors.length, expected.length + 1);
            assert.equal(b.errors.at(-1).params.type, 'network');
            assert.match(b.errors.at(-1).params.text, /status of 404/);
        }
        console.log(
            JSON.stringify({
                browser: b.version,
                recorded: b.errors.length,
                sources,
                rule: 'a journey requiring no errors fails',
            }),
        );
    });
} finally {
    await new Promise((resolve) => server.close(resolve));
}
