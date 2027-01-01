import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createSessionService } from '../core/session';
import { initialState, type Formats } from '../state/slices';
import { createStore } from '../state/store';
import { steadyShow } from './command_services';

Object.assign(globalThis, { window: { addEventListener() {}, setTimeout } });

test('a letter waiting for a query keeps the caret’s formats until its page arrives', async () => {
    const session = createSessionService({ source: { composing: false }, status() {} } as never);
    const { store, writers } = createStore(initialState());
    const off = { pressed: false, disabled: false, reason: '' };
    const armed: Formats = {
        state: 'ready',
        caret: true,
        strong: { ...off, pressed: true },
        emphasis: off,
        underline: off,
        strike: off,
        superscript: off,
        subscript: off,
    };
    writers.publication.set({ current: true, id: 'p' });
    writers.selection.set({ subject: { kind: 'text', page: true }, formats: armed });
    let reads = 0;
    const show = steadyShow(
        {
            session,
            publication: { upToDate: () => true },
            input: { refreshFormats: async () => ++reads },
        } as never,
        (formats) => writers.selection.set({ formats }),
        store,
    );

    // The preview has taken the key and no longer offers the selection to commands.
    // The last page is still current while the key waits for the host slot.
    session.querying = true;
    const key = session.note();
    assert.equal(session.busy, false);
    assert.equal(session.pending.length, 0);
    show({ state: 'none' }, false);
    assert.equal(store.get().selection.formats, armed);
    session.querying = false;
    session.answered(key);
    writers.publication.set({ id: 'q' });
    await new Promise((resolve) => setTimeout(resolve, 0));
    assert.equal(reads, 1);

    // A query alone never keeps the marks of a selection the person left.
    session.querying = true;
    show({ state: 'none' }, false);
    assert.equal(store.get().selection.formats.state, 'none');
});
