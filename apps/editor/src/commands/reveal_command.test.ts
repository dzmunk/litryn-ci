import { test } from 'node:test';
import assert from 'node:assert/strict';
import { showOnPage } from './text_place';
import { settle } from './settle';
import { reveal } from './reveal_command';
import type { CommandContext } from './registry';

function preview(asked: string[], shown: string, complete: () => boolean) {
    return {
        focusInput: () => asked.push('focus'),
        publication: 'token',
        identity: { publication: shown },
        pendingPages: () => (complete() ? null : { exact: 2, pages: 9 }),
        revealSelection: () => true,
    };
}

/** A Show on Page context over a page with `pending` pages left pending (PUBLISHING "Pending
 * pages"), whose place for the source caret is on pending page 3 when `onPending` (the worker
 * names it), and has no stop at all when `stopless`. */
function setup(pending: boolean, onPending: boolean, shown = '7', stopless = false) {
    const said: string[] = [];
    const asked: string[] = [];
    let complete = !pending;
    const renderSchedule = { pending: false };
    const page = preview(asked, shown, () => complete);
    const context = {
        services: {
            session: {
                current: { document: '1', revision: '4', preview: 'current' },
                pending: [],
                busy: false,
                renderSchedule,
                wantedRender: false,
                disconnected: false,
                waitSlot: async () => {},
                ask: async <T>(run: () => Promise<T>) => run(),
                completePages: async () => asked.push('every page'),
                askPage: async (at: number) => {
                    asked.push(`ask ${at}`);
                    complete = true;
                },
                // The publication the session adopted reaches the page.
                settled: async () => {
                    asked.push('settled');
                    page.identity.publication = '7';
                },
            },
            input: {
                continuation: { active: false },
                formatKey: '',
                refreshFormats: async () => {},
            },
            source: { composing: false, selection: () => ({ from: 5, to: 5 }) },
            publication: {
                frame: { contentWindow: { litrynPreview: page } },
                upToDate: () => true,
            },
            revealSubject: () => false,
            showFormats() {},
            showSource() {},
            showPage: () => asked.push('page shown'),
            usePane: (pane: string) => asked.push(`pane ${pane}`),
            post: async (route: string) => {
                asked.push(route);
                if (stopless) return { status: 3 };
                // The worker names the pending page its place is on.
                if (onPending && !complete) return { status: 3, revealPage: 3 };
                return {
                    postSelection: { from: 5, to: 5 },
                    reveal: [, , , , '7', , , '1', '5', '5'],
                };
            },
        },
        notify: (text: string) => said.push(text),
    } as unknown as CommandContext;
    return { context, said, asked, renderSchedule };
}

test('Show on Page to an exact page completes no pending page', async () => {
    const { context, said, asked } = setup(true, false);
    await reveal(context, false);
    assert.deepEqual(asked, ['reveal', 'page shown']);
    assert.deepEqual(said, []);
});

test('Show on Page to a pending page asks for that page alone, then asks again', async () => {
    const { context, said, asked } = setup(true, true);
    await reveal(context, false);
    assert.deepEqual(asked, ['reveal', 'ask 3', 'reveal', 'page shown']);
    assert.deepEqual(said, []);
});

test('Show on Page found in a publication still on its way to the page shows it once there', async () => {
    // A completion adopted as the reveal was asked: the worker answers in publication 7 while the
    // page still shows 6.
    const { context, said, asked } = setup(false, false, '6');
    await reveal(context, false);
    assert.deepEqual(asked, ['reveal', 'settled', 'page shown']);
    assert.deepEqual(said, []);
});

test('Show on Page to a place the worker finds no stop for says so and completes no page', async () => {
    const { context, said, asked } = setup(true, false, '7', true);
    await reveal(context, false);
    assert.deepEqual(asked, ['reveal']);
    assert.equal(said.length, 1);
});

test('Returning the caret after an edit waits for its scheduled page, even before rendering starts', async () => {
    const { context, renderSchedule, asked } = setup(false, false);
    const { services } = context;
    const { session } = services;
    renderSchedule.pending = true;
    session.current!.preview = 'stale';
    services.publication.upToDate = () => session.current!.preview === 'current';
    assert.equal(await settle(services, 'queue'), null, 'the source edit has landed');
    let polls = 0;
    session.waitSlot = async () => {
        if (++polls === 2) {
            renderSchedule.pending = false;
            session.current!.preview = 'current';
        }
    };
    assert.equal(await showOnPage(context, 5, 5), true);
    assert.deepEqual(asked, ['reveal', 'pane document', 'focus']);
});
