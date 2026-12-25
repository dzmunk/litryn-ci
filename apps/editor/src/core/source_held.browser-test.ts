import type { ChangeSpec } from '@codemirror/state';
import { assert, test } from '../testing/browser_harness';
import { createSourceService, type SourceDeps } from './source';

/** What waits, in order, behind an Undo or a Redo not answered yet, null while there is none; how
 * many edits the session was given; and what was said. */
interface Told {
    held: (() => void)[] | null;
    queued: number;
    readonly messages: string[];
}

/** The source pane over a session that tells `pane`. */
function sourceOver(pane: Told, host: HTMLElement) {
    const session = {
        current: null,
        busy: false,
        pending: [],
        following: [],
        sourceBoundary: 0,
        sourceMoves: 0,
        queueSource: () => void pane.queued++,
        giving: false,
        behindGiven: (run: () => void) => !!pane.held?.push(run),
        pump: async () => {},
    };
    const deps = {
        host,
        session,
        publication: { retire() {} },
        input: { active: false, refreshFormats: async () => {} },
        views: {
            extensions: [],
            findBar: () => ({ dom: document.createElement('div') }),
            openReplace() {},
            highlight: { module: null, style: () => null },
            typed() {},
        },
        rest: { typed() {}, typing: false, onRest() {} },
        stepHistory() {},
        focused() {},
        caretMoved() {},
        message: (said: string) => void pane.messages.push(said),
        showPosition() {},
        status() {},
    };
    return createSourceService(deps as unknown as SourceDeps);
}

/** The source pane showing `text`, and what a person does in it. */
function sourcePane(root: HTMLElement, text: string) {
    const pane: Told = { held: null, queued: 0, messages: [] };
    const source = sourceOver(pane, root);
    source.create(text);
    const { view } = source;
    return Object.assign(pane, {
        source,
        text: () => view.state.doc.toString(),
        caret: () => view.state.selection.main.head,
        put: (anchor: number, head = anchor) => view.dispatch({ selection: { anchor, head } }),
        /** Text typed, or pasted, over the selection. */
        type: (typed: string, userEvent = 'input.type') =>
            view.dispatch(view.state.replaceSelection(typed), { userEvent }),
        edit: (changes: ChangeSpec, userEvent: string) => view.dispatch({ changes, userEvent }),
        key: async (key: string, keyCode: number) => {
            const pressed = { key, code: key, keyCode, bubbles: true, cancelable: true };
            view.contentDOM.dispatchEvent(new KeyboardEvent('keydown', pressed));
            await Promise.resolve();
        },
        /** The step is answered: its change, the place it restores, then what waited. */
        answer(changes: ChangeSpec, from: number, to = from) {
            source.applyRemote(view.state.changes(changes));
            source.select(from, to);
            for (const run of pane.held!.splice(0)) run();
        },
    });
}

test('typed keys behind an Undo go on from the place it restores', async (root) => {
    const p = sourcePane(root, 'One tw three');
    p.put(6);
    p.held = [];
    p.type('x');
    await p.key('Backspace', 8);
    await p.key('ArrowLeft', 37);
    p.type('pasted ', 'input.paste');
    assert.equal(p.text(), 'One tw three', 'nothing is shown before the step');
    assert.equal(p.queued, 0, 'nor sent');
    // Undo brings back the word that "tw" had been typed over, selected.
    p.answer({ from: 4, to: 6, insert: 'four' }, 4, 8);
    assert.equal(p.text(), 'Onepasted   three', 'x over the word, gone again, then a place left');
    assert.equal(p.queued, 3, 'each edit is the person’s own');
    p.held = null;
    p.type('!');
    assert.equal(p.text(), 'Onepasted !  three', 'typed at once');
});

test('a press of the pointer behind an Undo is where what is typed next goes', (root) => {
    const p = sourcePane(root, 'One two three');
    p.held = [];
    p.source.view.dispatch({ selection: { anchor: 0 }, userEvent: 'select.pointer' });
    assert.equal(p.caret(), 0, 'the caret moves at once');
    p.type('A');
    p.answer({ from: 3, insert: ',' }, 0);
    assert.equal(p.text(), 'AOne, two three', 'typed where it was put');
});

test('an edit behind an Undo that goes over no selection says so, and a command goes on', (root) => {
    const p = sourcePane(root, 'One two three');
    p.put(3);
    p.held = [];
    p.edit({ from: 0, to: 3, insert: 'Two' }, 'input.complete');
    assert.equal(p.text(), 'One two three', 'it is not made');
    assert.equal(p.messages.length, 1, 'and says why');
    p.source.edit({ from: 13, insert: '.' }, undefined, 'input.fix');
    assert.equal(p.text(), 'One two three.', 'a command’s own edit waits its own turn');
});
