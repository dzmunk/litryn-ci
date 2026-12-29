import { defaultKeymap } from '@codemirror/commands';
import { EditorState } from '@codemirror/state';
import { EditorView, keymap, lineNumbers, runScopeHandlers } from '@codemirror/view';
import { assert, test } from '../../testing/browser_harness';
import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { sourceWrapping } from './wrapping';

const words = 'A paragraph is one line of the source, however many words it holds. ';
const doc = ['\\paginate{', `    ${words.repeat(6)}`, words, `\t  ${words.repeat(3)}`, '}'].join(
    '\n',
);
const settled = () =>
    new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve)));

/** The source editor in a pane 400 pixels wide. */
function sourceEditor(root: HTMLElement) {
    root.style.width = '400px';
    const { store, writers } = createStore(initialState());
    let view: EditorView | null = null;
    const wrapping = sourceWrapping(store, () => view);
    const state = () =>
        EditorState.create({
            doc,
            extensions: [
                lineNumbers(),
                keymap.of(defaultKeymap),
                EditorView.theme({ '.cm-content': { fontFamily: 'monospace' } }),
                wrapping.extension,
            ],
        });
    view = new EditorView({ state: state(), parent: root });
    return { view, store, writers, state };
}

/** The rows line `n` stands on: where each begins and how many there are. */
function rows(view: EditorView, n: number) {
    const line = view.state.doc.line(n);
    const { node } = view.domAtPos(line.from);
    const block = (node instanceof Element ? node : node.parentElement!).closest('.cm-line')!;
    const range = document.createRange();
    range.selectNodeContents(block);
    const tops = new Map<number, number>();
    for (const { left, top, width } of range.getClientRects())
        if (width) tops.set(Math.round(top), Math.min(left, tops.get(Math.round(top)) ?? left));
    return [...tops].sort(([a], [b]) => a - b).map(([, left]) => left);
}

const column = (view: EditorView, pos: number) => view.coordsAtPos(pos)!.left;

test('a long line of Source goes on over rows as far in as its own text', async (root) => {
    const { view } = sourceEditor(root);
    await settled();
    assert.ok(view.lineWrapping, 'wrapped before anything is chosen');
    const { scrollDOM } = view;
    assert.equal(scrollDOM.scrollWidth, scrollDOM.clientWidth, 'nothing to scroll sideways to');
    // Four spaces, none, and a tab with two spaces after it, whose rows begin at the tab's stop.
    for (const [n, place] of [
        [2, 4],
        [3, 0],
        [4, 1],
    ] as const) {
        const { from } = view.state.doc.line(n);
        const found = rows(view, n);
        assert.ok(found.length > 1, `line ${n} takes ${found.length} rows`);
        const start = column(view, from + place);
        for (const left of found.slice(1))
            assert.ok(
                Math.abs(left - start) < 1,
                `line ${n}: a row begins at ${left}, not at ${start}`,
            );
    }
    const numbers = [...root.querySelectorAll('.cm-lineNumbers .cm-gutterElement')]
        .filter((e) => (e as HTMLElement).style.visibility !== 'hidden')
        .map((e) => e.textContent);
    assert.equal(numbers.join(' '), '1 2 3 4 5', 'the numbers count lines');
    view.destroy();
});

test('Home and End go to the ends of the row, then of the line', async (root) => {
    const { view } = sourceEditor(root);
    await settled();
    const { from, to } = view.state.doc.line(2);
    const press = (key: string) => {
        runScopeHandlers(view, new KeyboardEvent('keydown', { key }), 'editor');
        return view.state.selection.main.head;
    };
    view.dispatch({ selection: { anchor: from + 150 } });
    const top = () => view.coordsAtPos(view.state.selection.main.head)!.top;
    const row = top();
    const home = press('Home');
    assert.ok(home > from && home < from + 150, `Home: ${home - from} in its line`);
    assert.equal(top(), row, 'the start of the row the caret is in');
    const end = press('End');
    assert.ok(end > from + 150 && end < to, `End: ${end - from} in its line`);
    press('End');
    assert.ok(press('Home') < to, 'back at a row');
    view.destroy();
});

test('each workspace keeps its own choice to wrap', async (root) => {
    const { view, writers, state } = sourceEditor(root);
    const { scrollDOM } = view;
    const wraps = async () => {
        await settled();
        assert.equal(
            view.lineWrapping,
            scrollDOM.scrollWidth === scrollDOM.clientWidth,
            'its look',
        );
        return view.lineWrapping;
    };
    writers.workspace.set({ wrapSource: { write: true, design: false, review: true } });
    assert.equal(await wraps(), false, 'off in Design');
    view.setState(state());
    assert.equal(await wraps(), false, 'off still in the next document');
    writers.workspace.set({ workspace: 'write' });
    assert.equal(await wraps(), true, 'on in Write');
    writers.workspace.set({ workspace: 'design' });
    assert.equal(await wraps(), false, 'off in Design as it was left');
    view.destroy();
});
