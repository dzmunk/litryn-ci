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

/** A document of `count` calls to no command, a line each. */
const documentOf = (count: number, revision: number) =>
    ({
        document: '1',
        revision: `${revision}`,
        preview: 'current',
        problems: Array.from({ length: count }, (_, i) => ({
            code: 2005,
            from: i * LINE.length,
            to: (i + 1) * LINE.length - 1,
        })),
        usage: { lineDetails: [] as unknown[] },
    }) as Snapshot;

/** Problems in its closed pane over such a document, with what was asked: the document and revision,
 * and the lines of the problems in each question. */
function setup(root: HTMLElement, count: number) {
    const pane = document.createElement('div'),
        list = document.createElement('div'),
        select = document.createElement('select'),
        asked: { at: string; lines: number[] }[] = [];
    pane.id = 'problems';
    list.id = 'problem-list';
    pane.hidden = true;
    pane.append(list);
    root.append(pane, select);
    const view = new EditorView({ doc: LINE.repeat(count), parent: root });
    let current = documentOf(count, 1);
    const ports = {
        view,
        get current() {
            return current;
        },
        pending: [],
        sourceComposition: false,
        async queryFixes(problems: readonly Problem[], at: { document: string; revision: string }) {
            const lines = problems.map(({ from }) => from / LINE.length);
            asked.push({ at: `${at.document}:${at.revision}`, lines });
            return problems.map((problem) => [unwrapped(problem)]);
        },
    } as unknown as EditorPorts;
    const show = () => lists.show(current, true);
    const lists = statusLists(list, select, ports, show);
    return {
        pane,
        view,
        asked,
        show,
        next() {
            current = documentOf(count, 2);
            show();
        },
        items: () => [...list.querySelectorAll('[data-test="problem.item"]')],
        fixes: () => [...list.querySelectorAll<HTMLElement>('[data-test="problem.fix"]')],
    };
}

test('of many problems, those in view are given their fixes, each once', async (root) => {
    const { pane, asked, show, next, items, fixes } = setup(root, 200);
    show();
    await until(() => items().length === 200, 'an item for each problem');
    await frames();
    assert.equal(asked.length, 0, 'questions while the pane is closed');
    pane.hidden = false;
    await until(() => fixes().length > 0, 'fixes for the problems in view');
    assert.equal(asked.length, 1, 'questions about them');
    const { lines } = asked[0]!;
    assert.ok(lines.length > 1 && lines.length < 100, `the problems in view, ${lines.length}`);
    assert.equal(lines.join(), [...lines.keys()].join(), 'the problems asked about');
    assert.equal(fixes().length, lines.length, 'fixes, one for each');
    assert.ok(items()[0]!.contains(fixes()[0]!), 'the first in its problem');
    show();
    await frames();
    assert.equal(asked.length, 1, 'questions once the same is shown again');
    pane.scrollTop = pane.scrollHeight;
    await until(() => items()[199]!.contains(fixes().at(-1)!), 'fixes for the last');
    const all = asked.flatMap((question) => question.lines);
    assert.equal(new Set(all).size, all.length, 'problems asked about, each once');
    assert.ok(all.length < 200, `not those passed over, ${all.length}`);
    // Another revision lists them anew: its questions are about it.
    const before = asked.length;
    next();
    await until(() => asked.length > before, 'the new list asked for');
    assert.equal([...new Set(asked.map(({ at }) => at))].join(), '1:1,1:2', 'of each revision');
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
