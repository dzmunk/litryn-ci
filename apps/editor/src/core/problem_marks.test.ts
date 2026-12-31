import { test } from 'node:test';
import assert from 'node:assert/strict';
import { Text } from '@codemirror/state';
import type { Problem, ProblemDetails } from '../protocol';
import type { ProblemActions } from '../ui/shell/problem_item';
import type { ProblemFix } from './problem_fixes';
import {
    createProblemMarks,
    type ProblemOffer,
    markBoxes,
    utf16Offset,
    utf8Offsets,
} from './problem_marks';

// The reference: each offset's UTF-8 offset by encoding the text up to it, as the browser does.
const encoder = new TextEncoder();
const reference = (text: string, offsets: readonly number[]) =>
    new Map(offsets.map((at) => [at, encoder.encode(text.slice(0, at)).length]));

// A small deterministic generator, so a failure names its seed.
function random(seed: number) {
    return () => {
        seed = (seed * 1103515245 + 12345) & 0x7fffffff;
        return seed / 0x80000000;
    };
}

const pieces = ['a', ' ', '\n', 'é', 'ß', '€', '中', '😀', '\u{10ffff}', '\ud800', '\udc00', '\0'];

test('one pass gives each offset what encoding the text up to it gives, in any order', () => {
    const text = 'a😀b𐀀\udc00\ud800€';
    const offsets = [...Array(text.length + 3).keys()].reverse();
    assert.deepEqual(utf8Offsets(text, offsets), reference(text, offsets));
    for (let seed = 1; seed <= 200; seed++) {
        const next = random(seed);
        const varied = Array.from(
            { length: Math.floor(next() * 60) },
            () => pieces[Math.floor(next() * pieces.length)],
        ).join('');
        const some = Array.from({ length: Math.floor(next() * 12) }, () =>
            Math.floor(next() * (varied.length + 2)),
        );
        const held = (offsets: ReadonlyMap<number, number>) =>
            [...offsets].sort(([a], [b]) => a - b);
        assert.deepEqual(
            held(utf8Offsets(varied, some)),
            held(reference(varied, some)),
            `seed ${seed}`,
        );
    }
});

test('a problem no text stands in for is boxed at its bytes, a warning never', () => {
    const mark = {
        page: 2,
        frame: null,
        box: [1, 2, 3, 4] as [number, number, number, number],
    };
    const problem = { key: 1, code: 3380, at: 7, length: 5, from: 3, to: 4, mark };
    assert.deepEqual(
        markBoxes([
            problem,
            { ...problem, key: 2, code: 4005 },
            { ...problem, key: 3, mark: undefined },
        ]),
        [{ ...mark, invocation: [7, 5] }],
    );
});

test('the UTF-8 byte offsets of a page range map to UTF-16', () => {
    const text = 'é😀\\x';
    assert.equal(utf16Offset(text, 2), 1);
    assert.equal(utf16Offset(text, 6), 3);
    assert.equal(utf16Offset(text, 99), text.length);
});

test('an atom counts its own bytes, both ways', () => {
    // Source bytes: a E9 b FF FE c, shown as a�b�c; a genuine U+FFFD counts three.
    const text = 'a�b�c�',
        atoms = [1, 1, 1, 3, 3, 2];
    const bytes = utf8Offsets(text, [0, 1, 2, 3, 4, 5, 6], atoms);
    assert.deepEqual([...bytes.values()], [0, 1, 2, 3, 5, 6, 9]);
    for (const [unit, byte] of bytes) assert.equal(utf16Offset(text, byte, atoms), unit);
});

/** A problem of code `code` at [at, at + length) of a text without other than ASCII. */
const problemAt = (key: number, code: number, at: number, length: number): Problem => ({
    key,
    code,
    at,
    length,
    from: at,
    to: at + length,
});

const removal: ProblemFix = {
    kind: 'remove',
    label: 'Remove',
    changes: [{ from: 0, to: 7, insert: '' }],
    caret: 0,
};

// The offer's controls, loaded once `ready` is called: the problems they were last given to show,
// what more there is to say of them and what acts on them, and how often they were closed.
function offerControls(calls: string[]) {
    let closed = 0;
    const presented = {
        problems: [] as readonly Problem[],
        details: [] as readonly ProblemDetails[],
        acts: null as ProblemActions | null,
    };
    let ready!: () => void;
    const loading = new Promise<void>((resolve) => (ready = resolve));
    const offer: ProblemOffer = {
        contains: () => false,
        close: () => void closed++,
        show(problems, details, acts, left, top) {
            Object.assign(presented, { problems, details, acts });
            calls.push('show ' + left + ' ' + top);
        },
    };
    const load = async () => {
        calls.push('load');
        await loading;
        return offer;
    };
    // What a press on a control does: it acts while the problem's source stands.
    const press = (act: (acts: ProblemActions, problem: Problem) => void) => {
        if (presented.acts!.current()) act(presented.acts!, presented.problems[0]!);
    };
    return {
        presented,
        ready,
        closed: () => closed,
        load,
        showSource: () => press((acts, problem) => acts.show(problem)),
        fix: () => press((acts) => acts.fix!(removal)),
    };
}

/** What there is to say of problems: told at once, or, `waiting`, once what that gave is called. */
function telling() {
    let told = Promise.resolve();
    return {
        async details(problems: readonly Problem[]) {
            await told;
            return problems.map(({ code }) => ({ note: `about ${code}` }));
        },
        waiting() {
            let tell!: () => void;
            told = new Promise((resolve) => (tell = resolve));
            return tell;
        },
    };
}

function fixture() {
    // The session's document and revision, whether the page's marks stand for the source, and the
    // problems listed.
    let revision: string | null = 'a:1';
    let current = true;
    let problems = [problemAt(1, 2005, 0, 7)];
    const calls: string[] = [];
    const controls = offerControls(calls);
    const { details, waiting } = telling();
    const document = new EventTarget();
    const frame = {
        ownerDocument: document,
        getBoundingClientRect: () => ({ left: 10, top: 15 }),
    } as unknown as HTMLIFrameElement;
    const doc = Text.of(['\\nosuch ']);
    const marks = createProblemMarks({
        frame: () => frame,
        rest: { typing: false, typed() {}, onRest: () => () => {} },
        upToDate: () => current,
        revision: () => revision,
        marksCurrent: () => current,
        problems: () => problems,
        details,
        async fixes(problems) {
            calls.push('ask');
            return problems.map(() => [removal]);
        },
        sourceFocused: () => false,
        source: {
            doc: () => doc,
            text: () => doc.toString(),
            atoms: () => [],
            selection: () => ({ from: 0, to: 0 }),
            edit: () => calls.push('fix'),
        },
        revealSource: () => calls.push('source'),
        ontoPage: () => calls.push('move'),
        loadOffer: controls.load,
        report: (e) => assert.equal(e, null),
    });
    marks.draw();
    return {
        ...controls,
        calls,
        document,
        marks,
        change: (to: string | null) => void (revision = to),
        waiting,
        // Another publication of the revision drawn, the problems listed then `listed`: while it
        // is on its way to the pages, and once they show it.
        publish(listed: Problem[]) {
            problems = listed;
            current = false;
            marks.draw();
            current = true;
            marks.draw();
        },
    };
}

test('a later press supersedes the first mark while the controls load', async () => {
    const { marks, calls, ready, showSource } = fixture();
    const first = marks.open([0, 7], 1, 2);
    const second = marks.open([0, 7], 4, 6);
    ready();
    await Promise.all([first, second]);
    assert.deepEqual(calls, ['load', 'show 14 33']);
    showSource();
    assert.deepEqual(calls.slice(2), ['source']);
});

test('an action closes the offer, and its fix applies once', async () => {
    const { marks, calls, ready, fix, closed } = fixture();
    ready();
    await marks.open([0, 7], 4, 6);
    const before = closed();
    fix();
    assert.equal(closed(), before + 1);
    fix();
    assert.deepEqual(calls, ['load', 'show 14 33', 'fix']);
});

test('what mends the problems offered is asked while their source stands', async () => {
    const { marks, calls, ready, presented, change } = fixture();
    ready();
    await marks.open([0, 7], 4, 6);
    const { problems, acts } = presented;
    assert.deepEqual(await acts!.fixes!(problems), [[removal]]);
    change('a:2');
    assert.deepEqual(await acts!.fixes!(problems), []);
    assert.deepEqual(calls, ['load', 'show 14 33', 'ask']);
});

test('pressing outside a mark or pressing Escape cancels a late offer', async () => {
    for (const event of [
        new Event('pointerdown'),
        Object.assign(new Event('keydown'), { key: 'Escape' }),
    ]) {
        const { marks, calls, ready, document } = fixture();
        const opened = marks.open([0, 7], 1, 2);
        document.dispatchEvent(event);
        ready();
        await opened;
        assert.deepEqual(calls, ['load']);
    }
});

test('another document or revision retires the offer and its fixes', async () => {
    for (const revision of ['b:1', 'a:2', null]) {
        const { marks, calls, ready, showSource, fix, change, closed } = fixture();
        ready();
        await marks.open([0, 7], 4, 6);
        change(revision);
        showSource();
        fix();
        assert.deepEqual(calls, ['load', 'show 14 33']);
        const before = closed();
        marks.draw();
        assert.equal(closed(), before + 1, 'the next drawing closes it');
    }
});

test('another publication of the revision keeps the offer while its problem is listed', async () => {
    const { marks, calls, ready, showSource, publish, closed } = fixture();
    ready();
    await marks.open([0, 7], 4, 6);
    const opened = closed();
    // A completion of the revision lists the problem still, and a layout problem besides.
    publish([problemAt(1, 2005, 0, 7), problemAt(2, 3301, 2, 2)]);
    assert.equal(closed(), opened, 'it stays open');
    // One that no longer lists it closes the offer, whose actions then apply no more.
    publish([problemAt(2, 3301, 2, 2)]);
    assert.equal(closed(), opened + 1, 'closed once its problem is not listed');
    showSource();
    assert.deepEqual(calls, ['load', 'show 14 33'], 'its actions apply no more');
});

test('a mark offers the errors its bytes touch, each with what else there is to say', async () => {
    const { marks, ready, presented, publish } = fixture();
    ready();
    publish([
        problemAt(1, 3001, 0, 2),
        problemAt(2, 3002, 3, 1),
        problemAt(3, 3003, 9, 0),
        problemAt(4, 4005, 3, 1),
    ]);
    await marks.open([4, 3], 4, 6);
    assert.deepEqual(
        presented.problems.map(({ key }) => key),
        [2],
        'one that ends where the mark begins, no other and no warning',
    );
    assert.deepEqual(presented.details, [{ note: 'about 3002' }]);
    await marks.open([0, 9], 4, 6);
    assert.deepEqual(
        presented.problems.map(({ key }) => key),
        [1, 2, 3],
        'by their places',
    );
});

test('a change while what there is to say is asked discards the offer', async () => {
    const { marks, calls, ready, change, waiting } = fixture();
    ready();
    const tell = waiting(),
        opened = marks.open([0, 7], 1, 2);
    await new Promise((resolve) => setTimeout(resolve, 0));
    change('a:2');
    tell();
    await opened;
    assert.deepEqual(calls, ['load']);
});

test('a change while loading discards the offer before it reads any problem', async () => {
    const { marks, calls, ready, change } = fixture();
    const opened = marks.open([0, 7], 1, 2);
    change('a:2');
    ready();
    await opened;
    assert.deepEqual(calls, ['load']);
    await marks.open([0, 7], 1, 2);
    assert.deepEqual(calls, ['load', 'show 11 29']);
});
