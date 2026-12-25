// The format states the shell's format buttons show (core/visual_formats.ts): a range's marks are one
// question, its answer naming the document and revision it describes, each mark with its own status. One read before a letter landed, a revision since replaced, changes nothing shown; the
// states are read again at the new revision. A selection is named by its ends' places in the text,
// so a page completed meanwhile, which numbers its stops apart, asks nothing again.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { formatsAt, holdFormats } from './caret_formats';
import { visualCommand } from './visual_continue';
import { caretPlace, refreshFormats, selectionCommand } from './visual_formats';
import { createVisualInputState } from './visual_input_state';

Object.assign(globalThis, { window: globalThis, document: {} });

type Fact = { pressed: boolean | 'mixed' | null; disabled: boolean; reason: string };
type Shown = { state: string; strong?: Fact; emphasis?: Fact; superscript?: Fact };
/** One wrapper's answer: on or off, or the status the worker refused it with. */
type Answer = { pressed?: boolean; status?: number };
type Question = {
    revision: string;
    /** The publication and stops the question names. */
    target: string[];
    wrappers: number[];
    answer: (each: (wrapper: number) => Answer) => void;
};
/** The page shown: its revision and publication, and its selection, if `selected`, by its stops in
 * that publication and by its ends' places in the text. */
type Page = {
    revision: number;
    publication: string;
    selected: boolean;
    collapsed: boolean;
    /** A letter typed is on its way: the page gives a command no selection meanwhile. */
    typing?: boolean;
    /** Reading what it has selected fails. */
    unread?: boolean;
    stops: string[];
    places: { target: number; page: number; logical: number; after: boolean }[] | null;
};

const end = (logical: number) => ({ target: 0, page: 1, logical, after: false });

/** The page's preview, as the native bridge shows it. */
const previewOf = (page: Page) => ({
    get publication() {
        return page.publication;
    },
    isActive: () => true,
    get identity() {
        return { revision: String(page.revision), publication: page.publication };
    },
    selectionState: () => {
        if (page.unread) throw Error('no such stop');
        return {
            nativeSelection: page.selected
                ? {
                      collapsed: page.collapsed,
                      target: page.stops[0],
                      anchor: page.stops[1],
                      focus: page.stops[2],
                  }
                : null,
            places: page.selected ? page.places : null,
        };
    },
    commandSelection: () =>
        page.selected && !page.typing
            ? ['1', 'g', String(page.revision), '0', page.publication, '', '', ...page.stops]
            : null,
});

/** Each format-state question, held until answered: `answer(each)` gives it, read at the revision
 * it asked about, `each` saying how each wrapper is. */
const asking =
    (questions: Question[]) =>
    (
        _: string,
        body: { document: string; revision: string; wrappers: number[]; target: string[] },
    ) =>
        new Promise((resolve) =>
            questions.push({
                revision: body.revision,
                target: body.target,
                wrappers: body.wrappers,
                answer: (each) =>
                    resolve({
                        document: body.document,
                        revision: body.revision,
                        formats: body.wrappers.map((wrapper) => {
                            const { pressed = false, status = 0 } = each(wrapper);
                            const state = pressed ? 2 : 1;
                            return { status, state, on: true, off: true, reason: 0 };
                        }),
                    }),
            }),
        );

/** A range standing on the page of document 1, its format states asked of `asking`. */
function setup() {
    const page: Page = {
        revision: 1,
        publication: 'p',
        selected: true,
        collapsed: false,
        stops: ['0', '0', '4'],
        places: [end(0), end(4)],
    };
    const questions: Question[] = [];
    const shown: Shown[] = [];
    const v = createVisualInputState({
        session: {
            get current() {
                return { document: '1', revision: String(page.revision), preview: 'current' };
            },
            busy: false,
            querying: false,
            pending: [],
            sourceBoundary: 0,
            ask: (run: () => Promise<unknown>) => run(),
            turn: async () => {},
        },
        publication: {
            frame: { contentWindow: { litrynPreview: previewOf(page) } },
            adoptingFrame: false,
            upToDate: () => true,
        },
        source: { ready: true, composing: false },
        rest: { typing: false },
        onPage: () => true,
        objectChosen: () => false,
        ask: asking(questions),
        showFormats: (formats: Shown) => void shown.push(formats),
        message() {},
    } as never);
    return { v, page, questions, shown };
}

const tick = () => new Promise<void>((resolve) => setTimeout(resolve, 0));
/** Waits for `done`, a few hundred turns of the event loop at most: a reader that never gets
 * there fails the test rather than holding it. */
async function until(done: () => boolean, what: string) {
    for (let turns = 0; !done(); turns++) {
        if (turns > 500) throw Error(`Never ${what}`);
        await tick();
    }
}
/** Reads the selection's states as a format command does, answering its question, if one is
 * asked, with every wrapper off; how many questions were asked by then. */
async function readNow(c: ReturnType<typeof setup>) {
    const asked = c.questions.length;
    const reading = refreshFormats(c.v, true);
    await tick();
    if (c.questions.length > asked) c.questions.at(-1)!.answer(() => ({}));
    await reading;
    return c.questions.length;
}
/** The marks' wrapper numbers. */
const MARKS = [0, 1, 2, 3, 4, 5];
const STRONG = 0,
    EMPHASIS = 1,
    SUPERSCRIPT = 3;

test('formats read before a letter landed change nothing shown, and are read again', async () => {
    const { v, page, questions, shown } = setup();
    const reading = refreshFormats(v, true);
    await until(() => questions.length > 0, 'asked');
    // A letter lands while the answer is on its way: revision 2 is current.
    page.revision = 2;
    // The answer for revision 1 says Strong is on.
    questions[0]!.answer((w) => ({ pressed: w === STRONG }));
    await until(() => questions.length > 1, 'asked again');
    questions[1]!.answer(() => ({}));
    await reading;
    await until(() => shown.at(-1)?.state === 'ready', 'shown');
    assert.deepEqual(
        questions.map((q) => [q.revision, q.wrappers]),
        [
            ['1', MARKS],
            ['2', MARKS],
        ],
        'one question for the marks at revision 1, then one at revision 2',
    );
    assert(
        !shown.some((s) => s.state === 'ready' && s.strong?.pressed === true),
        `nothing shown from the answer for revision 1: ${JSON.stringify(shown)}`,
    );
    assert.equal(shown.at(-1)?.strong?.pressed, false, 'what revision 2 answered is shown');
});

test('a format command read while the states are asked takes their answer', async () => {
    const { v, questions, shown } = setup();
    const showing = refreshFormats(v, true);
    await until(() => questions.length > 0, 'asked');
    // A format command pressed now reads the same selection's states.
    const command = refreshFormats(v, true);
    await tick();
    assert.equal(questions.length, 1, 'asked once');
    questions[0]!.answer((w) => ({ pressed: w === STRONG }));
    await Promise.all([showing, command]);
    assert.equal(questions.length, 1, 'and not again once answered');
    assert.equal(shown.at(-1)?.strong?.pressed, true);
});

test('a selection is its places: other stop numbers ask nothing again, other places do', async () => {
    const c = setup();
    assert.equal(await readNow(c), 1);
    // The next publication of revision 1 completed pages before the range: its stops are other.
    Object.assign(c.page, { publication: 'q', stops: ['7', '7', '11'] });
    assert.equal(await readNow(c), 1, 'the same places in the text: nothing asked');
    // Other text, whose stops in this publication are the numbers the first range had.
    Object.assign(c.page, { stops: ['0', '0', '4'], places: [end(9), end(13)] });
    assert.equal(await readNow(c), 2, 'other places: asked');
    assert.deepEqual(c.questions[1]!.target.slice(4), ['q', '', '', '0', '0', '4']);
});

test('a range whose places are not known is named by its stops, never as no selection', async () => {
    const c = setup();
    c.page.selected = false;
    await refreshFormats(c.v, true);
    assert.equal(c.shown.at(-1)?.state, 'none', 'no selection: nothing to read');
    Object.assign(c.page, { selected: true, places: null });
    assert.equal(await readNow(c), 1, 'a range is read');
    assert.equal(c.shown.at(-1)?.state, 'ready');
    c.page.stops = ['0', '2', '4'];
    assert.equal(await readNow(c), 2, 'another range, by its stops, is read again');
});

test('a wrapper the worker refuses reads as neither on nor off, and the others stand', async () => {
    const { v, questions, shown } = setup();
    const reading = refreshFormats(v, true);
    await until(() => questions.length > 0, 'asked');
    const on = [STRONG, SUPERSCRIPT];
    questions[0]!.answer((w) => (w === EMPHASIS ? { status: 9 } : { pressed: on.includes(w) }));
    await reading;
    const last = shown.at(-1)!;
    assert.equal(last.state, 'ready');
    assert.deepEqual(last.strong, { pressed: true, disabled: false, reason: '' });
    assert.equal(last.superscript?.pressed, true);
    assert.equal(last.emphasis?.disabled, true, 'Emphasis is refused');
    assert.equal(last.emphasis?.pressed, null);
    assert.notEqual(last.emphasis?.reason, '');
});

test('what is chosen at a caret is chosen there by its place, whatever pages complete', () => {
    const { v, page } = setup();
    const chosen = [{ wrapper: STRONG, on: true }];
    Object.assign(page, { collapsed: true, stops: ['0', '4', '4'], places: [end(4), end(4)] });
    holdFormats(v, selectionCommand(v)!.target, chosen);
    // The next publication of revision 1 completed pages before the caret: its stops are other.
    Object.assign(page, { publication: 'q', stops: ['7', '11', '11'] });
    assert.deepEqual(caretPlace(v)?.chosen, chosen);
    // The letter typed there takes it.
    const { target } = selectionCommand(v)!;
    page.typing = true;
    assert.deepEqual(formatsAt(v, target), chosen);
    page.typing = false;
    // Another caret, whose stop in this publication is the number the first one had.
    Object.assign(page, { stops: ['0', '4', '4'], places: [end(9), end(9)] });
    assert.deepEqual(caretPlace(v)?.chosen, []);
});

test('a cut and a typed letter go where what the page has selected cannot be read', async () => {
    const { v, page } = setup();
    const { target } = selectionCommand(v)!;
    const sent: object[] = [];
    Object.assign(v.deps.session, {
        command: async (_: string, body: object) => void sent.push(body),
    });
    const { error } = console;
    let faults = 0;
    console.error = () => void faults++;
    try {
        page.unread = true;
        // With nothing chosen it is not asked.
        await visualCommand(v, target, 0, '', false);
        assert.equal(faults, 0);
        page.unread = false;
        holdFormats(v, target, [{ wrapper: STRONG, on: true }]);
        page.unread = true;
        // What was chosen there cannot be told to be this caret's: the letter goes without it,
        // and the failure is reported.
        await visualCommand(v, target, 0, 'x', true);
        assert.equal(faults, 1);
    } finally {
        console.error = error;
    }
    assert.equal(v.state.caretFormats, null);
    assert.deepEqual(sent, [
        { target, action: 0, text: '' },
        { target, action: 0, text: 'x', typing: 1 },
    ]);
});
