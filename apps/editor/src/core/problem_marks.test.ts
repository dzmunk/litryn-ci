import { test } from 'node:test';
import assert from 'node:assert/strict';
import { Text } from '@codemirror/state';
import type { DeclaredCommand } from '../edits/command_schema';
import type { Problem } from '../protocol';
import type { ProblemActions } from '../ui/shell/problem_item';
import {
    createProblemMarks,
    type ProblemOffer,
    markBoxes,
    utf16Offset,
    utf8Offsets,
} from './problem_marks';

// The reference: each offset's UTF-8 offset by encoding the text up to it, as the browser does.
const encoder = new TextEncoder();
const reference = (problems: readonly Problem[], text: string) =>
    problems.flatMap((p) => {
        if (!p.mark || p.code >= 4000) return [];
        const utf8 = (at: number) => encoder.encode(text.slice(0, at)).length;
        const start = utf8(p.from);
        return [{ ...p.mark, invocation: [start, utf8(p.to) - start] }];
    });

const mark = (page: number) => ({
    page,
    frame: null,
    box: [1, 2, 3, 4] as [number, number, number, number],
});

// A small deterministic generator, so a failure names its seed.
function random(seed: number) {
    return () => {
        seed = (seed * 1103515245 + 12345) & 0x7fffffff;
        return seed / 0x80000000;
    };
}

const pieces = ['a', ' ', '\n', 'é', 'ß', '€', '中', '😀', '\u{10ffff}', '\ud800', '\udc00', '\0'];

test('one pass gives each offset what encoding the text up to it gives', () => {
    const text = 'a😀b𐀀\udc00\ud800€';
    const offsets = [...Array(text.length + 3).keys()].reverse();
    const one = utf8Offsets(text, offsets);
    for (const at of offsets)
        assert.equal(one.get(at), encoder.encode(text.slice(0, at)).length, `${at}`);
});

test('marked boxes equal the encoded ones over varied text, surrogates and unsorted boxes', () => {
    for (let seed = 1; seed <= 200; seed++) {
        const next = random(seed);
        const text = Array.from(
            { length: Math.floor(next() * 60) },
            () => pieces[Math.floor(next() * pieces.length)],
        ).join('');
        const problems: Problem[] = Array.from({ length: Math.floor(next() * 12) }, (_, i) => {
            const a = Math.floor(next() * (text.length + 2)),
                b = Math.floor(next() * (text.length + 2));
            return {
                code: next() < 0.2 ? 4001 : 3000 + i,
                from: Math.min(a, b),
                to: Math.max(a, b),
                ...(next() < 0.8 ? { mark: mark(i) } : {}),
            };
        });
        assert.deepEqual(markBoxes(problems, text), reference(problems, text), `seed ${seed}`);
    }
});

test('many boxes over a long source take one pass over it', () => {
    // A megabyte of mixed text and twenty thousand marked problems: encoding the text up to each
    // offset would encode gigabytes; one pass reads the text once.
    const text = 'Ünïcode 😀 text, '.repeat(64 * 1024);
    const problems: Problem[] = Array.from({ length: 20000 }, (_, i) => {
        const at = (i * 7919) % (text.length - 10);
        return { code: 3001, from: at, to: at + 9, mark: mark(i) };
    });
    const started = performance.now();
    const boxes = markBoxes(problems, text);
    const elapsed = performance.now() - started;
    assert.equal(boxes.length, problems.length);
    const sample = problems.filter((_, i) => i % 997 === 0);
    assert.deepEqual(
        markBoxes(sample, text),
        reference(sample, text),
        'a sample agrees with the encoded offsets',
    );
    assert(elapsed < 1500, `${elapsed.toFixed(0)} ms for ${problems.length} boxes`);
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
    const problem = { code: 3380, from: 3, to: 4, mark: mark(0) };
    assert.deepEqual(markBoxes([problem], text, atoms)[0].invocation, [3, 2]);
});

// The offer's controls, loaded once `ready` is called: the problems they were last given to show
// and what acts on them, and how often they were closed.
function offerControls(calls: string[]) {
    let closed = 0;
    const presented = { problems: [] as readonly Problem[], acts: null as ProblemActions | null };
    let ready!: () => void;
    const loading = new Promise<void>((resolve) => (ready = resolve));
    const offer: ProblemOffer = {
        contains: () => false,
        close: () => void closed++,
        show(problems, acts, left, top) {
            Object.assign(presented, { problems, acts });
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
        fix: () =>
            press((acts) =>
                acts.fix!({
                    kind: 'remove',
                    label: 'Remove',
                    change: { from: 0, to: 7, insert: '' },
                    caret: 0,
                }),
            ),
    };
}

function fixture() {
    // The session's document and revision, whether the page's marks stand for the source, the
    // problems listed, and the commands the document declares with what waits for them.
    let revision: string | null = 'a:1';
    let current = true;
    let problems: Problem[] = [{ code: 2005, from: 0, to: 7 }];
    let declared: readonly DeclaredCommand[] = [];
    let waiting = () => {};
    const calls: string[] = [];
    const controls = offerControls(calls);
    const document = new EventTarget();
    const frame = {
        ownerDocument: document,
        getBoundingClientRect: () => ({ left: 10, top: 15 }),
    } as unknown as HTMLIFrameElement;
    const doc = Text.of(['\\nosuch ']);
    const marks = createProblemMarks({
        frame: () => frame,
        rest: { typedAt: 0, typing: false, typed() {}, commanded() {}, onRest: () => () => {} },
        upToDate: () => current,
        revision: () => revision,
        marksCurrent: () => current,
        problems: () => problems,
        declared: (redraw) => ((waiting = redraw), declared),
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
        declare: (commands: readonly DeclaredCommand[]) => void ((declared = commands), waiting()),
        // Another publication of the revision drawn, the problems listed then `listed`: while it
        // is on its way to the pages, and once they show it.
        publish: (listed: Problem[]) => {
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

test('the offer is drawn again once the document says which commands it declares', async () => {
    const { marks, calls, ready, presented, declare, change } = fixture();
    ready();
    await marks.open([0, 7], 4, 6);
    const greet = [{ name: 'greet', options: [] }];
    declare(greet);
    assert.deepEqual(calls, ['load', 'show 14 33', 'show 14 33']);
    assert.deepEqual(presented.acts!.declared, greet);
    change('a:2');
    declare(greet);
    assert.equal(calls.length, 3, 'not for another revision');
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
    publish([
        { code: 2005, from: 0, to: 7 },
        { code: 3301, from: 2, to: 4 },
    ]);
    assert.equal(closed(), opened, 'it stays open');
    // One that no longer lists it closes the offer, whose actions then apply no more.
    publish([{ code: 3301, from: 2, to: 4 }]);
    assert.equal(closed(), opened + 1, 'closed once its problem is not listed');
    showSource();
    assert.deepEqual(calls, ['load', 'show 14 33'], 'its actions apply no more');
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
