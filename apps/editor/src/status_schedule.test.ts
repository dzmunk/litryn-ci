import { test } from 'node:test';
import assert from 'node:assert/strict';
import { STALL_MS, statusSchedule } from './status_schedule';
import { createStoreMirror } from './core/store_mirror';
import { createRegistry } from './commands/registry';
import type { CommandServices } from './commands/services';
import { commandSpecs } from './commands/specs';
import { createEvents } from './state/events';
import { initialState } from './state/slices';
import { createStore } from './state/store';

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

test('an installation that stalls holds the rebuild for at most STALL_MS', async () => {
    const paint = frames();
    let rebuilt = 0;
    let clock = 0;
    const typing = { continuation: { active: true }, installation: {} as object | null };
    const status = statusSchedule(
        () => rebuilt++,
        typing,
        undefined,
        () => clock,
    );
    status();
    await paint();
    clock += STALL_MS - 1;
    await paint();
    assert.equal(rebuilt, 0, 'held while the installation may still land');
    clock += 1;
    await paint();
    assert.equal(rebuilt, 1, 'a stalled transfer no longer holds the status bar');
    status();
    await paint();
    assert.equal(rebuilt, 1, 'a new request is held afresh');
});

test('Undo is enabled at the commit acknowledgment while the typed page never lands', async () => {
    const paint = frames();
    const { store, writers } = createStore(initialState());
    const registry = createRegistry(
        commandSpecs,
        {
            services: {} as CommandServices,
            switchPane: () => {},
            sourcePane: () => {},
            zoom: () => {},
            stepPage: () => {},
            workspace: writers.workspace,
            state: () => store.get(),
            events: createEvents(),
            notify: () => {},
        },
        store,
        writers.feedback,
    );
    const mirror = createStoreMirror(writers.session, writers.publication);
    // The session as the edit's acknowledgment leaves it: one step taken, nothing in flight.
    const session = {
        current: null as null | { cursor: number; steps: number; truncated: number },
        pending: [],
        busy: false,
        connection: 'connected' as const,
        historyWaiting: 0,
        disconnected: false,
    };
    const typing = { continuation: { active: true }, installation: {} as object | null };
    let rebuilt = 0;
    const status = statusSchedule(
        () => rebuilt++,
        typing,
        () => mirror.commit(session as unknown as Parameters<typeof mirror.commit>[0], false),
    );
    assert.equal(registry.present('edit.undo', store.get()).disabled, 'Nothing to undo');
    session.current = { cursor: 1, steps: 1, truncated: 0 };
    status(); // The acknowledgment is adopted; the typed page's installation never lands.
    assert.equal(registry.present('edit.undo', store.get()).disabled, '', 'at once');
    await paint();
    assert.equal(rebuilt, 0, 'the visual shell still waits for the typed page');
    assert.equal(registry.present('edit.undo', store.get()).disabled, '');
});
