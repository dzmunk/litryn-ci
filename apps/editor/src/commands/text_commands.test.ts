// A format command at the selection (`toggleFormat`), over the input service the editor runs
// (core/visual_input.ts): a range in Source names the source the session holds, so it is formatted
// while the page installs a publication, as after an Undo whose page is on its way; the page's own
// range waits for its page.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { WRAPPERS } from '../../host/protocol_constants.mjs';
import { createVisualInputService } from '../core/visual_input';
import type { CommandContext } from './registry';
import { toggleFormat } from './text_commands';

Object.assign(globalThis, { window: globalThis, document: {} });

/** Revision 7 of document 1 is the session's, its page on its way unless `upToDate`; Source's
 * range is 6–11; every question for the states of a range answers each mark off. */
function setup({ onPage = false, upToDate = false } = {}) {
    const asked: [string, unknown][] = [],
        sent: [string, unknown][] = [],
        said: string[] = [];
    const session = {
        current: { document: '1', revision: '7', preview: 'current' },
        busy: false,
        querying: false,
        disconnected: false,
        pending: [],
        following: [],
        wantedRender: false,
        renderSchedule: { pending: false },
        sourceBoundary: 0,
        follow() {},
        ask: (run: () => Promise<unknown>) => run(),
        turn: async () => {},
        waitSlot: async () => {},
        async command(name: string, body: unknown) {
            sent.push([name, body]);
            return { status: 0, committed: true, revision: '8' };
        },
    };
    const publication = {
        frame: { contentWindow: {} },
        adoptingFrame: false,
        upToDate: () => upToDate,
    };
    const source = { ready: true, composing: false, selection: () => ({ from: 6, to: 11 }) };
    const input = createVisualInputService({
        session,
        publication,
        source,
        rest: { typing: false },
        onPage: () => onPage,
        objectChosen: () => false,
        async ask(route: string, body: { wrappers: number[] }) {
            asked.push([route, body]);
            const off = { status: 0, state: 1, on: true, off: true, reason: 0 };
            return { document: '1', revision: '7', formats: body.wrappers.map(() => off) };
        },
        showFormats() {},
        message() {},
    } as never);
    const context = {
        services: { input, session, publication, source, onPage: () => onPage },
        notify: (text: string) => void said.push(text),
    } as unknown as CommandContext;
    return { input, context, asked, sent, said };
}

const range = { visual: false, target: Array<string>(10).fill('0'), from: 6, to: 11 };

test('a range in Source is formatted while the page installs a publication', async () => {
    const { context, asked, sent, said } = setup();
    await toggleFormat(context, 'subscript');
    assert.deepEqual(said, [], 'nothing refused');
    const [route, question] = asked[0] ?? [];
    assert.equal(route, 'format-state');
    assert.deepEqual(
        question,
        {
            document: '1',
            revision: '7',
            kind: 'format',
            ...range,
            wrappers: [...WRAPPERS.keys()],
            state: 1,
        },
        "its marks' states read for Source's range at the session's revision",
    );
    assert.deepEqual(
        sent,
        [['format', { ...range, wrapper: WRAPPERS.indexOf('subscript'), state: 1 }]],
        'the subscript made over it',
    );
});

test("the page's range is named only while the page shows the session's revision", () => {
    assert.equal(setup({ onPage: true }).input.selectionCommand(), null);
    // In Source the same range is named whether the page is on its way or shown.
    assert.deepEqual(setup().input.selectionCommand(), range);
    assert.deepEqual(setup({ upToDate: true }).input.selectionCommand(), range);
});
