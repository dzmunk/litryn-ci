import { EditorView } from '@codemirror/view';
import type { ProblemFix } from './core/problem_fixes';
import type { EditorPorts } from './editor_ports';
import type { Problem, Snapshot } from './protocol';
import { statusLists } from './status_lists';
import { assert, frames, test, until } from './testing/browser_harness';

const LINE = '\\nosuch{a}\n';

/** The fix that takes the call at `problem` away from round its text. */
const unwrapped = ({ from, to }: Problem): ProblemFix => ({
    kind: 'remove-command',
    label: 'Remove the command and keep its text',
    changes: [
        { from, to: to - 2, insert: '' },
        { from: to - 1, to, insert: '' },
    ],
    caret: from + 1,
});

/** The problems of `count` calls to no command, a line each from line `line` on. */
const calls = (count: number, line = 0): Problem[] =>
    Array.from({ length: count }, (_, i) => {
        const from = (line + i) * LINE.length,
            length = LINE.length - 1;
        return { key: i, code: 2005, at: from, length, from, to: from + length };
    });

const documentOf = (problems: readonly Problem[], revision: number) =>
    ({
        document: '1',
        revision: `${revision}`,
        preview: 'current',
        problems,
        usage: { lineDetails: [] as unknown[] },
    }) as Snapshot;

/** A question about problems: the document and revision it is asked of, and their lines. */
const question = (
    problems: readonly Problem[],
    { document, revision }: { document: string; revision: string },
) => ({
    at: `${document}:${revision}`,
    lines: problems.map(({ from }) => from / LINE.length),
});

/** Problems in its closed pane over a document of `count` such calls, with the questions asked
 * about them. */
function setup(root: HTMLElement, count: number) {
    const pane = document.createElement('div'),
        list = document.createElement('div'),
        select = document.createElement('select'),
        mended: ReturnType<typeof question>[] = [],
        told: typeof mended = [],
        resting: (() => void)[] = [];
    pane.id = 'problems';
    list.id = 'problem-list';
    pane.hidden = true;
    pane.append(list);
    root.append(pane, select);
    const view = new EditorView({ doc: LINE.repeat(count), parent: root });
    let current = documentOf(calls(count), 1);
    const ports = {
        view,
        get current() {
            return current;
        },
        pending: [] as unknown[],
        sourceComposition: false,
        rest: {
            typing: false,
            rested: () => new Promise<void>((rested) => resting.push(rested)),
        },
        async queryProblems(...asked: Parameters<typeof question>) {
            told.push(question(...asked));
            return asked[0].map(({ from }) => ({ command: from, stands: 'text' }));
        },
        async queryFixes(...asked: Parameters<typeof question>) {
            mended.push(question(...asked));
            return asked[0].map((problem) => [unwrapped(problem)]);
        },
    };
    const show = () => lists.show(current, !ports.pending.length);
    const lists = statusLists(list, select, ports as unknown as EditorPorts, show);
    return {
        pane,
        view,
        told,
        mended,
        ports,
        show,
        /** Nobody types from now on. */
        rest() {
            ports.rest.typing = false;
            for (const rested of resting.splice(0)) rested();
        },
        next(problems: readonly Problem[]) {
            current = documentOf(problems, Number(current.revision) + 1);
            show();
        },
        items: () => [...list.querySelectorAll<HTMLElement>('[data-test="problem.item"]')],
        fixes: () => [...list.querySelectorAll<HTMLElement>('[data-test="problem.fix"]')],
    };
}
/** The line in Source an item names. */
const lineOf = (item: HTMLElement) => item.querySelector('.problem-item__line')!.textContent;

test('of many problems, those near the view are drawn, and those in it given their fixes', async (root) => {
    const { pane, told, mended, show, items, fixes } = setup(root, 1000);
    show();
    await until(() => pane.querySelectorAll('ul').length > 1, 'the list, once its texts are here');
    await frames();
    assert.equal(items().length + told.length + mended.length, 0, 'drawn while the pane is closed');
    pane.hidden = false;
    await until(() => fixes().length > 0, 'fixes for the problems in view');
    await document.fonts.ready; // As high as they stay.
    await frames();
    const drawn = items().length;
    assert.ok(drawn > 1 && drawn < 200, `those near the view, ${drawn}`);
    assert.equal(
        items().map(lineOf).join(),
        items()
            .map((_, i) => `Line ${i + 1}`)
            .join(),
        'first',
    );
    assert.equal(told.length, 1, 'questions of what is said');
    const lines = mended.flatMap((question) => question.lines),
        questions = mended.length;
    assert.ok(lines.length > 1 && lines.length < drawn, `fixes for those in view, ${lines.length}`);
    assert.equal(lines.join(), [...lines.keys()].join(), 'the first ones, each once');
    assert.equal(fixes().length, lines.length, 'fixes, one for each');
    show();
    await frames();
    assert.equal(told.length + mended.length, 1 + questions, 'questions, the same shown again');
    // The whole scrolls as if it were drawn, and what is passed over never is.
    const whole = pane.scrollHeight;
    pane.scrollTop = whole;
    await until(() => lineOf(items().at(-1)!) === 'Line 1000', 'the last');
    pane.scrollTop = pane.scrollHeight;
    await until(
        () =>
            items()
                .at(-1)!
                .contains(fixes().at(-1) ?? null),
        'its fix',
    );
    await frames();
    assert.ok(items().length < 200, `rows once the first are out of view, ${items().length}`);
    assert.ok(told.flatMap((question) => question.lines).length < 400, 'those passed over asked');
    const height = pane.scrollHeight / whole;
    assert.ok(height > 0.6 && height < 1.6, `the height, by ${height}`);
    pane.scrollTop = 0;
    await until(() => items()[0] && lineOf(items()[0]!) === 'Line 1', 'the first again');
});

test('what stands under the problems is shown once they are drawn, where it stays', async (root) => {
    const { pane, ports, show, items } = setup(root, 2);
    const ask = ports.queryProblems;
    let tell = () => {};
    const told = new Promise<void>((resolve) => (tell = resolve));
    ports.queryProblems = async (...asked) => (await told, ask(...asked));
    const button = document.createElement('button');
    pane.append(button);
    const shown = () => getComputedStyle(button).visibility === 'visible',
        top = () => button.getBoundingClientRect().top;
    show();
    pane.hidden = false;
    await frames();
    await frames();
    assert.ok(!shown(), 'not while the problems are asked about');
    tell();
    await until(shown, 'it is shown');
    assert.equal(items().length, 2, 'with the problems drawn');
    const at = top();
    await frames();
    await frames();
    assert.equal(top(), at, 'it stays where it came');
    // Seen again, its rows gone while it was closed.
    pane.hidden = true;
    await until(() => !items().length, 'the closed list drops its rows');
    pane.hidden = false;
    assert.ok(!shown(), 'nor at once when it opens again');
    await until(shown, 'it is shown again');
    assert.equal(items().length, 2, 'with its problems again');
});

test('the rows of problems that stay are kept and moved while the source changes', async (root) => {
    const { pane, view, told, mended, ports, next, show, items, fixes } = setup(root, 40);
    pane.hidden = false;
    show();
    await until(() => fixes().length > 2, 'fixes');
    const [first, second, third] = items(),
        fix = third!.querySelector<HTMLElement>('[data-test="problem.fix"]')!;
    fix.focus();
    // An edit on its way: the rows stand, and act on nothing.
    ports.pending = [{}];
    view.dispatch({ changes: { from: 0, insert: LINE.replace('\\', '%') } });
    const text = view.state.doc.toString();
    show();
    fixes()[0]!.click();
    assert.equal(view.state.doc.toString(), text, 'the text');
    assert.equal(items()[0], first, 'the row of the first');
    // Told of: the same ones a line further on, but for the second, which is right now.
    const asked = [told.length, mended.length];
    ports.pending = [];
    next(calls(40, 1).filter(({ key }) => key !== 1));
    assert.equal(items()[0], first, 'the first keeps its row');
    assert.equal(items()[1], third, 'and so does the third');
    assert.ok(!second!.isConnected, 'the second is gone');
    assert.equal([first, third].map((row) => lineOf(row!)).join(), 'Line 2,Line 4', 'their lines');
    assert.equal(document.activeElement, fix, 'the keyboard where it was');
    await until(() => told.length > asked[0]! && mended.length > asked[1]!, 'asked about anew');
    assert.equal([...told, ...mended].at(-1)!.at, '1:2', 'in the new revision');
    await until(() => items().length === 32, 'one more at the end, for the one that is gone');
    fix.click();
    assert.equal(view.state.doc.line(4).text, 'a', 'its fix is the one for its place now');
});

test('while somebody types the list stands, and is told once typing rests', async (root) => {
    const { pane, told, ports, next, rest, show, items } = setup(root, 3);
    pane.hidden = false;
    show();
    await until(() => items().length === 3, 'the rows');
    const asked = told.length;
    ports.rest.typing = true;
    next(calls(4));
    next(calls(5));
    await frames();
    assert.equal(items().length, 3, 'rows while typing');
    rest();
    await until(() => items().length === 5, 'the rows of the last text');
    assert.equal(told.length, asked + 1, 'one question about them');
});

test('a fix changes the source it was made for, once', async (root) => {
    const { pane, view, show, fixes } = setup(root, 3);
    pane.hidden = false;
    show();
    await until(() => fixes().length === 3, 'a fix for each');
    fixes()[1]!.click();
    const mended = '\\nosuch{a}\na\n\\nosuch{a}\n';
    assert.equal(view.state.doc.toString(), mended, 'the second call gone from round its text');
    assert.equal(view.state.selection.main.head, 12, 'the caret behind it');
    fixes()[2]!.click();
    assert.equal(view.state.doc.toString(), mended, 'the text, which is another by now');
});
