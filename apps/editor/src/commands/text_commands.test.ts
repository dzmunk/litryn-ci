// A format command at the selection (`toggleFormat`), over the input service the editor runs
// (core/visual_input.ts): a range in Source names the source the session holds, so it is formatted
// while the page installs a publication, as after an Undo whose page is on its way; the page's own
// range waits for its page.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { WRAPPERS } from '../../host/protocol_constants.mjs';
import { createVisualInputService } from '../core/visual_input';
import type { CommandContext } from './registry';
import { ChangeRefused } from '../core/session_publishing';
import { paragraphKind, toggleFormat } from './text_commands';

Object.assign(globalThis, { window: globalThis, document: {} });

/** Revision 7 of document 1 is the session's, laid out unless `laid` is false, its page on its way
 * unless `upToDate`; Source's range is 6–11; every question for the states of a range answers each
 * mark off. */
function setup({ onPage = false, upToDate = false, laid = true } = {}) {
    const asked: [string, unknown][] = [],
        sent: [string, unknown][] = [],
        said: string[] = [],
        shown: string[] = [];
    const session = {
        current: { document: '1', revision: '7', preview: laid ? 'current' : 'stale' },
        busy: false,
        querying: false,
        disconnected: false,
        pending: [],
        wantedRender: !laid,
        renderSchedule: { pending: false },
        typingRuns: 2,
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
        async ask(route: string, body: { wrappers: number[] }) {
            asked.push([route, body]);
            const off = { status: 0, state: 1, on: true, off: true, reason: 0 };
            return { document: '1', revision: '7', formats: body.wrappers.map(() => off) };
        },
        showFormats: ({ state }: { state: string }) => void shown.push(state),
        message() {},
    } as never);
    const context = {
        services: { input, session, publication, source, onPage: () => onPage },
        notify: (text: string) => void said.push(text),
    } as unknown as CommandContext;
    /** The pages of the revision have come. */
    const lay = () => {
        session.current.preview = 'current';
        session.wantedRender = false;
    };
    return { input, context, asked, sent, said, shown, lay };
}

const range = { visual: false, target: Array<string>(10).fill('0'), from: 6, to: 11 };

test('Heading on a selection across header and body asks for one text at a time', async () => {
    const { context, said } = setup();
    const text = '\\paginate(t, header: {Head}){One}';
    Object.assign(context.services.source, {
        text: () => text,
        selection: () => ({ from: text.indexOf('Head'), to: text.indexOf('One') + 3 }),
    });
    Object.assign(context.services.session, {
        changePublishing: async () => {
            throw new ChangeRefused('refused');
        },
    });
    await paragraphKind(context, 'heading', 2);
    assert.equal(said.length, 1);
    assert.match(said[0]!, /a heading.*one body, header or footer/);
});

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

test('a mark pressed on text just typed in Source waits for its pages', async () => {
    const { input, context, asked, sent, said, shown, lay } = setup({ laid: false });
    await input.refreshFormats();
    assert.deepEqual([asked, shown], [[], ['busy']], 'its states are read once they come');
    const made = toggleFormat(context, 'strong');
    await new Promise((resolve) => setTimeout(resolve, 60));
    assert.deepEqual([asked, sent, said], [[], [], []], 'nothing refused meanwhile');
    lay();
    await made;
    assert.deepEqual(
        [sent, said],
        [[['format', { ...range, wrapper: WRAPPERS.indexOf('strong'), state: 1 }]], []],
    );
});

test("the page's range is named only while the page shows the session's revision", () => {
    assert.equal(setup({ onPage: true }).input.selectionCommand(), null);
    // In Source the same range is named whether the page is on its way or shown.
    assert.deepEqual(setup().input.selectionCommand(), range);
    assert.deepEqual(setup({ upToDate: true }).input.selectionCommand(), range);
});
