import { test } from 'node:test';
import assert from 'node:assert/strict';
import { statusSchedule } from './status_schedule';

// Frames come when the test says; a frame's callbacks run as its paint would.
function frames() {
    let waiting: (() => void)[] = [];
    (globalThis as { requestAnimationFrame?: unknown }).requestAnimationFrame = (run: () => void) =>
        waiting.push(run);
    return async () => {
        const due = waiting;
        waiting = [];
        for (const run of due) run();
        await new Promise((done) => setTimeout(done, 0));
    };
}

test('outside typing on the page, reports in one task rebuild once, before the next task', async () => {
    frames();
    let rebuilt = 0;
    const status = statusSchedule(() => rebuilt++, {
        continuation: { active: false },
        installation: null,
    });
    status();
    status();
    await Promise.resolve();
    assert.equal(rebuilt, 1);
});

test('while typing lands, the shell is rebuilt once its page is installed and painted', async () => {
    const paint = frames();
    let rebuilt = 0;
    const typing = { continuation: { active: true }, installation: null as object | null };
    const status = statusSchedule(() => rebuilt++, typing);
    // The reply is adopted and the render's installation begins.
    status();
    typing.installation = {};
    status();
    await new Promise((done) => setTimeout(done, 0));
    assert.equal(rebuilt, 0, 'nothing before the frame');
    await paint();
    assert.equal(rebuilt, 0, 'nothing while the typed page is still being installed');
    typing.installation = null;
    await paint();
    assert.equal(rebuilt, 1, 'once, after the frame that paints the installed page');
    status();
    await paint();
    assert.equal(rebuilt, 2);
});
