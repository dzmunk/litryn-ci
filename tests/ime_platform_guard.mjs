// Refusal controls only: no browser, IBus connection or desktop input mutation.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import {
    withFirefoxIme,
    navigationFailure,
    redactNavigation,
    viewportFailure,
} from './ime_platform_driver.mjs';
import { withChromeIme } from './ime_platform_chrome_driver.mjs';
delete process.env.LITRYN_ALLOW_DESKTOP_IME;
for (const driver of [withFirefoxIme, withChromeIme])
    await assert.rejects(() => driver(() => assert.fail('No browser may start')), /BLOCKED/);
for (const args of [
    ['engine', 'anthy'],
    ['keys', 'unused', 'anthy', 'a'],
]) {
    const result = spawnSync('python3', ['tests/ime_platform_keys.py', ...args], {
        encoding: 'utf8',
    });
    assert.notEqual(result.status, 0);
    assert.match(result.stderr, /BLOCKED/);
}
console.log(
    'PASS desktop IME consent guards: both browser drivers and direct engine/key helpers refuse',
);

// Navigation diagnostics keep the original failure even if observation fails.
const secret = 'a'.repeat(48),
    url = `http://127.0.0.1:12345/${secret}/`;
const original = Error('original BiDi error'),
    stack = original.stack;
assert.equal(
    await navigationFailure(
        original,
        {
            requested: redactNavigation(url),
            command: { id: 5, method: 'browsingContext.navigate' },
        },
        async () => {
            throw Error('probe failed ' + url);
        },
    ),
    original,
);
assert.match(original.message, /original BiDi error/);
assert.match(original.message, /probe failed/);
assert.match(original.message, /12345/);
assert(!original.message.includes(secret));
assert.equal(original.stack, stack);
assert(!redactNavigation('about:neterror?u=' + encodeURIComponent(url)).includes(secret));
console.log('PASS navigation failure context, redaction and failed-probe preservation');

// Viewport diagnostics are bounded and preserve the original error and stack.
for (const probe of [
    async () => {
        throw Error('probe failed ' + url);
    },
    () => new Promise(() => {}),
]) {
    const failure = Error('original viewport timeout'),
        stack = failure.stack;
    assert.equal(
        await viewportFailure(
            failure,
            {
                requested: { viewport: { width: 1440, height: 1000 }, devicePixelRatio: 1 },
                stderr: url,
            },
            probe,
        ),
        failure,
    );
    assert.match(failure.message, /original viewport timeout/);
    assert.match(failure.message, /Viewport diagnostics/);
    assert(failure.viewport.pageError);
    assert(!failure.message.includes(secret));
    assert.equal(failure.stack, stack);
}
console.log('PASS bounded viewport diagnostics and failed-probe preservation');
const quoted = Error('original quoted diagnostic');
assert.equal(
    await viewportFailure(quoted, { stderr: 'URL ' + url + '"quoted"' }, async () => ({
        url: url + '"quoted"',
    })),
    quoted,
);
assert(!quoted.message.includes(secret));
assert.match(quoted.viewport.stderr, /"quoted"/);
assert.match(quoted.viewport.page.url, /"quoted"/);
console.log('PASS viewport redaction preserves quoted diagnostic strings');
