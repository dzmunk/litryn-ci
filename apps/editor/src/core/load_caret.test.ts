// Where a document's caret rests, and how it goes back there (EDITOR_APP "The caret"): the worker
// tells its place in the source, asked again of the page that replaces the one it was asked of, and
// what is typed while that place is found again waits for the caret there.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { sha256 } from '../sha256';
import { createLoadCaret } from './load_caret';

const TEXT = 'The text of the document';
const pause = () => new Promise<void>((resolve) => setTimeout(resolve));

/** The caret of a document of `TEXT` shown on `page`, with what else the test gives. */
function caretOn(page: object, given: object) {
    const win = { litrynPreview: page, frameElement: {} } as never as Window;
    const host = Object.assign(new EventTarget(), {
        activeElement: null,
        visibilityState: 'visible',
        defaultView: new EventTarget(),
    });
    const load = createLoadCaret({
        current: () => ({ document: 'd', revision: '1' }) as never,
        text: () => TEXT,
        length: () => TEXT.length,
        sourceOf: async () => null,
        pageOf: async () => null,
        askPage: async () => {},
        takePage() {},
        takeKeys() {},
        inTurn: (find) => find(),
        page: () => win,
        onRest() {},
        typing: () => false,
        storage: null,
        host: host as never,
        dialogOpen: () => false,
        ...given,
    });
    load.place(win);
    return { load, win, host };
}

type Place = { from: number; to: number } | null;

/** A document shown on publication 1, the publications the worker is asked of the caret on (`asked`)
 * and what it tells. */
function shown() {
    const asked: string[] = [];
    const told: ((at: Place) => void)[] = [];
    let rests = () => {},
        typing = false,
        kept = '[]',
        publication: string | null = '1';
    const page = {
        isActive: () => true,
        focusOwner: () => true,
        commandSelection: () => publication && ['d', publication],
    };
    const { load, win } = caretOn(page, {
        sourceOf([, on]: string[]) {
            asked.push(on!);
            return new Promise<Place>((resolve) => told.push(resolve));
        },
        onRest: (listener: () => void) => void (rests = listener),
        typing: () => typing,
        storage: { getItem: () => '[]', setItem: (_: string, all: string) => void (kept = all) },
    });
    return {
        asked,
        rest: () => ((typing = false), rests()),
        type: () => void (typing = true),
        /** Publication `next` shows, or, null, none that has a caret. */
        shows(next: string | null) {
            publication = next;
            if (next) load.place(win);
        },
        /** The worker tells the place asked for first, or that there is none. */
        async tells(from: number | null) {
            told.shift()!(from === null ? null : { from, to: from });
            await pause();
        },
        /** Where the caret rested, as the document is left. */
        kept: () => (load.begin(), JSON.parse(kept)[0]?.from),
    };
}

test('a caret is asked of again on the page that replaces the one it was asked of', async () => {
    const page = shown();
    page.rest();
    page.shows('2');
    await page.tells(null);
    assert.deepEqual(page.asked, ['1', '2']);
    await page.tells(9);
    assert.equal(page.kept(), 9);
});

test('and on the one that comes once the worker has told no place', async () => {
    const page = shown();
    page.rest();
    await page.tells(null);
    assert.deepEqual(page.asked, ['1']);
    page.shows('2');
    assert.deepEqual(page.asked, ['1', '2']);
    await page.tells(9);
    assert.equal(page.kept(), 9);
});

test('typing that rests before its page shows is asked of on that page', async () => {
    const page = shown();
    page.shows(null);
    page.rest();
    assert.deepEqual(page.asked, []);
    page.shows('2');
    await page.tells(9);
    assert.equal(page.kept(), 9);
});

test('a place told is not asked for again, nor any while typing goes on', async () => {
    const page = shown();
    page.rest();
    await page.tells(4);
    page.shows('2');
    assert.deepEqual(page.asked, ['1']);
    page.rest();
    await page.tells(null);
    page.type();
    page.shows('3');
    assert.deepEqual(page.asked, ['1', '2']);
    page.rest();
    assert.deepEqual(page.asked, ['1', '2', '3']);
});

const KEPT = Array.from(sha256(new TextEncoder().encode(TEXT)), (byte) =>
    byte.toString(16).padStart(2, '0'),
).join('');

/** What has happened (`log`), once it is `count` things. */
const happened = (log: string[]) => async (count: number) => {
    for (let turn = 0; log.length < count; turn++) {
        if (turn > 10000) throw Error(`only ${log.join(', ')}`);
        await pause();
    }
    return log;
};

/** A document opened again whose caret rested on page 7, still pending until `come` is called. */
function reopened() {
    const log: string[] = [];
    let come = () => {},
        pending = true;
    const exact = new Promise<void>((resolve) => (come = () => ((pending = false), resolve())));
    const caret =
        (what: string) =>
        (_: string, ...rest: unknown[]) => {
            log.push(`${what}${rest.at(-1) ? ' with the keyboard' : ''}`);
            return true;
        };
    const page = {
        publication: 'p',
        identity: { publication: 'p' },
        isActive: () => true,
        focusOwner: caret('caret at the start'),
        revealSelection: caret('caret where it rested'),
        commandSelection: () => null,
    };
    const field = {};
    const kept = [{ length: TEXT.length, sha256: KEPT, from: 4, to: 4 }];
    const place = [...Array(4).fill(''), 'p', '', '', 'story', '1', '1'];
    const { load, win, host } = caretOn(page, {
        pageOf: async () => (pending ? 7 : place),
        askPage: (at: number) => (log.push(`page ${at} asked`), exact),
        takeKeys: () => void log.push('the page has the keyboard'),
        inTurn: (find: () => Promise<void>) =>
            find().then(() => void log.push('what waited goes on')),
        storage: { getItem: () => JSON.stringify(kept) },
    });
    /** The keyboard comes to `to`. */
    const focus = (to: object) => {
        const event = new Event('focusin');
        Object.defineProperty(event, 'target', { value: to });
        host.dispatchEvent(event);
    };
    return { log, happened: happened(log), load, come, focus, frame: win.frameElement!, field };
}

const FOUND = ['the page has the keyboard', 'page 7 asked'];

test('what is typed waits for the caret where it rested, on a page still pending too', async () => {
    const { happened, come, focus, frame } = reopened();
    focus(frame);
    assert.deepEqual(await happened(2), FOUND);
    come();
    const there = ['caret where it rested with the keyboard', 'what waited goes on'];
    assert.deepEqual(await happened(4), [...FOUND, ...there]);
});

test('a caret the person places stands: nothing waits longer, and none comes over it', async () => {
    const { log, happened, load, come } = reopened();
    await happened(2);
    load.moved();
    assert.deepEqual(await happened(3), [...FOUND, 'what waited goes on']);
    come();
    await pause();
    assert.equal(log.length, 3);
});

test('nothing waits once the keyboard is elsewhere, and the caret still comes', async () => {
    const { happened, come, focus, field } = reopened();
    await happened(2);
    focus(field);
    const goesOn = [...FOUND, 'what waited goes on'];
    assert.deepEqual(await happened(3), goesOn);
    come();
    assert.deepEqual(await happened(4), [...goesOn, 'caret where it rested with the keyboard']);
});
