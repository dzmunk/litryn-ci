import { EditorState } from '@codemirror/state';
import { EditorView, runScopeHandlers } from '@codemirror/view';
import { assert, test } from '../../testing/browser_harness';
import { createCompletion } from './completion';

/** An answer that offers `names` in place of the text from `from` to `to`; one that ends in a colon
 * is an option's name. */
const offering = (from: number, to: number, ...names: string[]) => ({
    items: names.map((name) => ({
        label: name.replace(':', ''),
        detail: `What ${name} does.`,
        textEdit: {
            range: { start: { character: from }, end: { character: to } },
            newText: name.replace(/:$/, ': '),
        },
    })),
});

/** Source showing `marked` with the caret at its bar, over a service that answers when told to. */
function pane(root: HTMLElement, marked: string) {
    const head = marked.indexOf('|');
    const asked: { at: () => number | null; answer: (value: unknown) => void }[] = [];
    const list = createCompletion({
        view: () => view,
        composing: () => false,
        ask: (_, at) => new Promise((answer) => void asked.push({ at, answer })),
    });
    const view: EditorView = new EditorView({
        state: EditorState.create({
            doc: marked.replace('|', ''),
            selection: { anchor: head },
            extensions: [list.extensions],
        }),
        parent: root,
    });
    // The window of a test may not be the one in front.
    document.hasFocus = () => true;
    view.focus();
    const shown = () => root.querySelectorAll('[data-test="completion.list"] li');
    return {
        view,
        list,
        asked,
        text: () => view.state.doc.toString(),
        type: (text: string) =>
            view.dispatch(view.state.replaceSelection(text), { userEvent: 'input.type' }),
        ask: (held = false) => list.ask(view.state, held),
        /** The question waiting longest is sent, from where, and answered. */
        async answered(value: unknown) {
            const question = asked.shift()!,
                at = question.at();
            question.answer(at === null ? null : value);
            await new Promise((resolve) => setTimeout(resolve));
            return at;
        },
        press(key: string) {
            const event = new KeyboardEvent('keydown', { key });
            return runScopeHandlers(view, event, 'editor');
        },
        names: () => [...shown()].map((item) => item.querySelector('b')!.textContent).join(' '),
        chosen: () =>
            [...shown()].find((item) => item.getAttribute('aria-selected') === 'true')
                ?.firstElementChild?.textContent,
        about: () => root.querySelector<HTMLElement>('[data-test="completion.about"]')!,
    };
}

test('the list narrows as letters are typed and one of it is written in place of the word', async (root) => {
    const p = pane(root, 'A \\note(|)');
    p.ask();
    assert.equal(await p.answered(offering(8, 8, 'kind:', 'size:', 'skin:')), 8, 'asked where');
    assert.equal(p.names(), 'kind size skin', 'what may be written there');
    assert.equal(p.chosen(), undefined, 'none is chosen by itself');
    assert.ok(!p.press('Enter'), 'so that Enter is the text’s');
    p.type('k');
    assert.equal(p.names(), 'kind skin', 'those that begin with it, then those that hold it');
    assert.equal(p.chosen(), 'kind', 'the first is chosen');
    assert.equal(p.about().textContent, 'What kind: does.', 'and told of');
    p.press('ArrowDown');
    assert.equal(p.chosen(), 'skin', 'the next');
    assert.equal(
        p.view.contentDOM.getAttribute('aria-activedescendant'),
        root.querySelector('[aria-selected="true"]')!.id,
        'which the text names',
    );
    p.type('i');
    assert.equal(p.names() + ', ' + p.chosen(), 'kind skin, skin', 'it stays chosen');
    p.type('x');
    assert.equal(p.names(), '', 'nothing fits');
    p.view.dispatch({ changes: { from: 10, to: 11 }, userEvent: 'delete.backward' });
    assert.equal(p.names(), 'kind skin', 'until the letter is deleted');
    assert.ok(p.press('Tab'), 'Tab writes it');
    assert.equal(p.text(), 'A \\note(kind: )', 'with its colon');
    assert.equal(p.names(), '', 'the list has gone');
    assert.equal(p.asked.length, 1, 'and its values are asked for');
    assert.equal(await p.answered(offering(14, 14, 'info', 'warn')), 14, 'behind it');
    p.type('inf');
    p.type('o');
    assert.equal(p.names(), '', 'a word typed whole leaves nothing to offer');
    assert.ok(!p.press('Enter'), 'and Enter is the text’s again');
    p.view.destroy();
});

test('an answer that comes late is for the text as it then is', async (root) => {
    const p = pane(root, '\\note(|) and');
    p.ask();
    p.type(' ki');
    p.view.dispatch({ changes: { from: 0, insert: 'So ' } });
    const { at, answer } = p.asked.shift()!;
    assert.equal(at(), 12, 'it is asked of the caret as it is then');
    p.type('n');
    p.view.dispatch({ changes: { from: 0, to: 3 } });
    answer(offering(10, 12, 'kind:', 'size:'));
    await Promise.resolve();
    await Promise.resolve();
    assert.equal(p.names(), 'kind', 'and shown where that text has gone');
    p.press('Enter');
    assert.equal(p.text(), '\\note( kind: ) and', 'space typed before it stays');
    p.view.destroy();
});

test('a caret that goes elsewhere, Escape and another question leave the list', async (root) => {
    const p = pane(root, 'One \\| two');
    const all = offering(5, 5, 'emph', 'strong');
    p.ask();
    p.view.dispatch({ selection: { anchor: 1 } });
    assert.equal(await p.answered(all), null, 'a question not sent yet is not');
    p.view.dispatch({ selection: { anchor: 5 } });
    p.ask();
    p.press('Escape');
    assert.equal(await p.answered(all), null, 'nor one given up');
    p.ask();
    const late = p.asked.shift()!;
    late.at();
    p.ask();
    late.answer(offering(5, 5, 'old'));
    assert.equal(await p.answered(all), 5, 'the later one is asked');
    assert.equal(p.names(), 'emph strong', 'and it alone is shown');
    p.type(' ');
    assert.equal(p.names(), '', 'a space ends the command');
    p.view.dispatch({ changes: { from: 5, to: 6 } });
    p.ask(true);
    await p.answered(all);
    assert.equal(p.chosen(), 'emph', 'asked for, the first is chosen');
    p.press('ArrowUp');
    assert.equal(p.chosen(), 'strong', 'and the last is above it');
    assert.ok(p.press('Escape'), 'Escape closes it');
    assert.ok(!p.press('Escape'), 'once');
    assert.equal(p.names(), '', 'and nothing is left of it');
    p.view.destroy();
});

test('a press on an option writes it, and what is said of it is text and code', async (root) => {
    const p = pane(root, 'One \\|');
    const answer = offering(5, 5, 'emph', 'strong'),
        says = 'Takes one of: a, b.\n\nDefault: `` x`y ``, or `z`.';
    Object.assign(answer.items[0]!, { documentation: { kind: 'markdown', value: says } });
    p.ask(true);
    await p.answered(answer);
    const paragraphs = [...p.about().querySelectorAll('p')];
    assert.equal(paragraphs.length, 3, 'what it does and the two that say the rest');
    assert.equal(paragraphs[2]!.textContent, 'Default: x`y, or z.', 'without its marks');
    assert.equal(paragraphs[2]!.querySelectorAll('code').length, 2, 'the code as code');
    const strong = root.querySelectorAll('[data-test="completion.list"] li')[1]!;
    strong.dispatchEvent(new MouseEvent('mousedown', { bubbles: true, cancelable: true }));
    assert.equal(p.text(), 'One \\strong', 'the one pressed');
    assert.equal(document.activeElement, p.view.contentDOM, 'and the text keeps the keyboard');
    p.view.destroy();
});
