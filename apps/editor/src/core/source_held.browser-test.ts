import { type ChangeSpec, type Extension, Text } from '@codemirror/state';
import { keymap } from '@codemirror/view';
import { assert, test } from '../testing/browser_harness';
import { createSourceService, type SourceDeps } from './source';

/** What waits, in order, behind something given and not answered yet, null while there is nothing;
 * whether it was given in Source; how many edits the session was given; and what was said. */
interface Told {
    held: (() => void)[] | null;
    inSource: boolean;
    queued: number;
    readonly messages: string[];
}

/** The source pane over a session that tells `pane`, with the view's own `extensions`. */
function sourceOver(pane: Told, host: HTMLElement, extensions: Extension[]) {
    const session = {
        current: null,
        busy: false,
        pending: [],
        unanswered: null,
        disconnected: false,
        typingRuns: 2,
        sourceMoves: 0,
        queueSource: () => void pane.queued++,
        get givenInSource() {
            return pane.inSource;
        },
        pump: async () => {},
    };
    const deps = {
        host,
        session,
        publication: { retire() {} },
        input: {
            active: false,
            behind: (run: () => void) => !!pane.held?.push(run),
            refreshFormats: async () => {},
        },
        views: {
            extensions,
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
function sourcePane(root: HTMLElement, text: string, ...extensions: Extension[]) {
    const pane: Told = { held: null, inSource: false, queued: 0, messages: [] };
    const source = sourceOver(pane, root, extensions);
    source.create(Text.of([text]));
    const { view } = source;
    return Object.assign(pane, {
        source,
        /** The text the pane shows; `shown` once what waits is shown in it. */
        text: () => view.state.doc.toString(),
        shown: async () => {
            await Promise.resolve();
            return view.state.doc.toString();
        },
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
        /** A press of the pointer. */
        press: (anchor: number, head = anchor) =>
            view.dispatch({ selection: { anchor, head }, userEvent: 'select.pointer' }),
        /** The command is answered: its change, the place it names if any, then what waited. */
        answer(changes: ChangeSpec, from?: number, to = from) {
            source.applyRemote(source.view.state.changes(changes));
            if (from !== undefined) source.select(from, to!);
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
    assert.equal(await p.shown(), 'One tpasted w three', 'shown where the caret stands');
    assert.equal(p.queued, 0, 'and not sent before the step');
    // Undo brings back the word that "tw" had been typed over, selected.
    p.answer({ from: 4, to: 6, insert: 'four' }, 4, 8);
    assert.equal(p.text(), 'Onepasted   three', 'x over the word, gone again, then a place left');
    assert.equal(p.queued, 3, 'each edit is the person’s own');
    p.held = null;
    p.type('!');
    assert.equal(p.text(), 'Onepasted !  three', 'typed at once');
});

test('a selection inside what a command writes anew becomes the caret behind it', (root) => {
    const p = sourcePane(root, 'One two three'),
        selected = () => {
            const { from, to } = p.source.view.state.selection.main;
            return JSON.stringify([from, to]);
        };
    p.put(5, 6);
    p.held = [];
    p.answer({ from: 4, to: 7, insert: 'four' });
    assert.equal(selected(), '[8,8]', 'none of the words it was in');
    p.put(4, 8);
    p.held = [];
    p.answer({ from: 4, to: 8, insert: 'two' });
    assert.equal(selected(), '[4,7]', 'what it was written over whole stays selected');
});

test('a press of the pointer behind an Undo is where what is typed next goes', (root) => {
    const p = sourcePane(root, 'One two three');
    p.held = [];
    p.press(0);
    assert.equal(p.caret(), 0, 'the caret moves at once');
    p.type('A');
    p.answer({ from: 3, insert: ',' }, 0);
    assert.equal(p.text(), 'AOne, two three', 'typed where it was put');
});

test('a press that waits leaves the keyboard to the page the person has gone to since', async (root) => {
    const p = sourcePane(root, 'One two three'),
        elsewhere = document.createElement('input');
    root.append(elsewhere);
    p.source.focus();
    p.held = [];
    p.type('A');
    p.press(4, 7);
    p.type('B');
    elsewhere.focus();
    assert.equal(await p.shown(), 'AOne B three', 'what waits is shown');
    assert.ok(document.activeElement === elsewhere, 'shown, it takes no keyboard');
    p.answer({ from: 3, insert: ',' });
    assert.equal(p.text(), 'AOne, B three', 'and made where its text is');
    assert.ok(document.activeElement === elsewhere, 'nor when it is made');
});

test('a press behind something done here that waits is made in its turn, where its text then is', async (root) => {
    const p = sourcePane(root, 'One two three');
    p.put(3);
    p.held = [];
    p.type(',');
    assert.equal(await p.shown(), 'One, two three', 'the pane shows it');
    for (const [at, typed] of [
        [9, 'A'],
        [3, 's'],
        [5, 'b'],
        [5, 'u'],
    ] as const) {
        p.press(at);
        await p.shown();
        p.type(typed);
        await p.shown();
    }
    assert.equal(p.text(), 'Ones,ub two Athree', 'each where it was put, in what is shown so too');
    // The letter typed on the page before them, in the first word.
    p.answer({ from: 1, insert: 'x' });
    assert.equal(p.text(), 'Oxnes,ub two Athree', 'and goes there');
});

test('what reads the source or changes it does so without what waits, which Save has', async (root) => {
    const p = sourcePane(root, 'One two three');
    const { source } = p;
    p.put(3);
    p.held = [];
    p.type(' and');
    assert.equal(await p.shown(), 'One and two three', 'the pane shows it');
    assert.equal(source.text(), 'One two three', 'the session has the text without it');
    assert.equal(source.selection().to, 3, 'and its caret');
    assert.equal(await p.shown(), 'One and two three', 'the pane shows it still');
    source.edit({ from: 13, insert: '.' }, undefined, 'input.fix');
    assert.equal(source.draft(), 'One and two three.', 'both are saved');
    const made = source.ahead()!.toJSON();
    assert.equal(JSON.stringify(made), '[3,[0," and"],11]', 'what makes it of the source');
    assert.equal(p.queued, 1, 'the command’s edit alone is given to the session');
    // Another document takes the place of the one it was typed in.
    const late = p.held.splice(0);
    source.reset(Text.of(['Other']));
    for (const run of late) run();
    assert.equal(await p.shown(), 'Other', 'it goes nowhere else');
    assert.equal(source.ahead(), null, 'nor is it kept');
    assert.equal(p.queued, 1, 'nor given');
});

test('a press behind a command given here leaves it the selection it was given at', async (root) => {
    const p = sourcePane(root, 'One two three');
    const { source } = p;
    p.put(4, 7);
    p.held = [];
    p.inSource = true;
    p.press(0);
    await p.shown();
    assert.equal(p.caret(), 0, 'the pane shows the press');
    assert.equal(source.selection().to, 7, 'which waits');
    // A command that shows a place for the edit it makes there goes there at once.
    source.show(8, 13, true);
    assert.equal(source.selection().to, 13, 'the command goes there');
    source.show(4, 7);
    assert.equal(source.selection().to, 13, 'another place shown waits');
    p.inSource = false;
    p.answer({ from: 4, to: 7, insert: '2' });
    assert.equal(p.text(), 'One 2 three', 'the command’s change');
    assert.equal(p.caret(), 5, 'then the place shown last, with its text');
});

test('keys with nothing to do at the start of the text shown wait for what is typed there', async (root) => {
    const p = sourcePane(root, '');
    p.held = [];
    p.type('xy');
    await p.key('Backspace', 8);
    await p.key('ArrowLeft', 37);
    p.type('z');
    assert.equal(await p.shown(), 'zx', 'each acts where the one before left the caret');
    p.answer([]);
    assert.equal(p.text(), 'zx', 'and so once their turn comes');
    p.held = null;
    await p.key('Backspace', 8);
    assert.equal(p.text(), 'x', 'and acts once when nothing waits');
});

/** A list offering `name` for the word that ends at 7, which Enter takes while it is open. */
function listOf(name: string) {
    let open = true;
    return keymap.of([
        {
            key: 'Enter',
            run(view) {
                if (!open) return false;
                const changes = { from: 4, to: 7, insert: name };
                view.dispatch({ changes, userEvent: 'input.complete' });
                open = false;
                return true;
            },
        },
    ]);
}

test('a completion taken behind an Undo completes the word begun, where it still stands', async (root) => {
    const begun = (text: string) => {
        const p = sourcePane(root, text, listOf('\\heading'));
        p.put(7);
        p.held = [];
        return p;
    };
    const p = begun('One \\he two');
    await p.key('Enter', 13);
    assert.equal(await p.shown(), 'One \\heading two', 'the pane shows it');
    p.answer({ from: 0, insert: 'x' });
    assert.equal(p.text(), 'xOne \\heading two', 'and Enter breaks no line in its turn');
    assert.equal(p.caret(), 13, 'the caret is after it');
    const gone = begun('One \\he two');
    await gone.key('Enter', 13);
    await gone.shown();
    gone.answer({ from: 4, to: 7, insert: 'and' }, 7);
    assert.equal(gone.text(), 'One and two', 'no other word is taken for it');
    assert.equal(gone.messages.length, 1, 'which is said');
});

test('an edit behind an Undo that goes over no selection says so, and a command goes on', async (root) => {
    const p = sourcePane(root, 'One two three');
    p.put(3);
    p.held = [];
    p.edit({ from: 4, to: 7, insert: 'Two' }, 'input.drop');
    assert.equal(await p.shown(), 'One two three', 'it is not made');
    assert.equal(p.messages.length, 1, 'and says why');
    p.source.edit({ from: 13, insert: '.' }, undefined, 'input.fix');
    assert.equal(p.text(), 'One two three.', 'a command’s own edit waits its own turn');
});
