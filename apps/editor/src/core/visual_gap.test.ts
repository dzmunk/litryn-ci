// Everything that can be pressed on the page while a panel reads it and other work takes the session
// as that reading ends (EDITOR_APP "One keyboard owner"): each acts once, in the order pressed, and
// what is typed next follows it.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { clipboard, commandsOver } from '../testing/page_commands';
import { completing } from '../testing/held_completion';
import { writeClipboard } from './copied_source';
import '../../../../app/native_input.js';

type Page = Awaited<ReturnType<typeof completing>>;

/** The page's input adapter over the bridge, as the page binds it: what a word composed there
 * sends. Its events are the platform's as the adapter reads them, not a browser's. */
function adapter(c: Page) {
    const listeners = new Map<string, (event: object) => void>();
    const listen = (on: string) => (type: string, run: (event: object) => void) =>
        void listeners.set(on + type, run);
    const view = { addEventListener: listen('window ') };
    const ownerDocument = {
        activeElement: null as unknown,
        defaultView: view,
        addEventListener: listen('document '),
    };
    const sink = { value: '', ownerDocument, addEventListener: listen('') };
    ownerDocument.activeElement = sink;
    const selection = { collapsed: true };
    const handsOver = () => c.bridge.continuing(c.win) || c.bridge.settling(c.win);
    const { litrynNativeInput } = window as never as { litrynNativeInput(ports: object): object };
    litrynNativeInput({
        sink,
        eligible: () => true,
        selection: () => selection,
        submit: (text: string, _: object, __: object, typed = false, source = '') =>
            void c.bridge.submit(c.win, c.target(), 0, text, typed, false, undefined, source),
        report: (_: string, why: string) => c.messages.push(why),
        pending: handsOver,
        forward: (kind: string, value: unknown) => c.bridge.pending(c.win, kind, value),
        owner: () => String(c.shown.publication),
    });
    return (type: string, data = '', inputType = '', html = '') =>
        listeners.get(type)!({
            isTrusted: true,
            cancelable: true,
            isComposing: false,
            data,
            inputType,
            preventDefault() {},
            clipboardData: { getData: (type: string) => (type === 'text/html' ? html : data) },
        });
}

const pressed: [string, (c: Page) => unknown, string[], { range?: boolean; copied?: string }?][] = [
    ['a letter', (c) => c.type('a'), ['a']],
    ['Enter', (c) => c.type('', 1), ['action 1']],
    ['Shift+Enter', (c) => c.submit('\n'), ['\n']],
    ['Backspace', (c) => c.type('', 2), ['action 2']],
    ['Delete', (c) => c.type('', 3), ['action 3']],
    ['Ctrl+Backspace', (c) => c.submit('', 2, true), ['action 2 by word at 1']],
    ['Ctrl+Delete', (c) => c.submit('', 3, true), ['action 3 by word at 1']],
    ['a paste', (c) => adapter(c)('paste', 'two\vlines\nnext'), ['two\nlines\u2029next']],
    ['a paste of copied source', (c) => c.paste('p', '\\emph{p}'), ['p as \\emph{p}']],
    ['a paste of a picture alone', (c) => c.paste('', '\\stamp'), ['nothing as \\stamp']],
    ['a paste over a range', (c) => c.submit('p'), ['over the range: p'], { range: true }],
    [
        'a format',
        (c) => c.commands.run('format.strong'),
        ['over the range: format'],
        { range: true },
    ],
    ['Undo', (c) => c.commands.run('edit.undo'), ['undo']],
    ['Redo', (c) => c.commands.run('edit.redo'), ['redo']],
    ['Undo from a phone', (c) => c.bridge.history(c.win, false), ['undo']],
    ['Copy', (c) => c.bridge.clipboard(c.win, false), [], { range: true, copied: 'cut text' }],
    [
        'Cut',
        (c) => c.bridge.clipboard(c.win, true),
        ['over the range: nothing'],
        { range: true, copied: 'cut text' },
    ],
];

for (const [name, press, lands, { range = false, copied } = {}] of pressed)
    test(`${name} pressed during a reading acts before what is typed next`, async () => {
        const c = await completing(commandsOver, true);
        c.shown.range = range;
        clipboard.length = 0;
        const read = c.read();
        void press(c);
        c.type('b');
        await read;
        await c.rest();
        // A copy and a format leave their range selected, which the text typed next replaces.
        const next = ['Copy', 'a format'].includes(name) ? 'over the range: b' : 'b';
        assert.deepEqual([c.landed, c.messages], [[...lands, next], []]);
        assert.deepEqual(clipboard, copied ? [copied] : []);
    });

test('a word composed before a reading and ended during it lands once, what follows after it', async () => {
    const c = await completing(commandsOver, true);
    const event = adapter(c);
    event('compositionstart');
    const read = c.read();
    event('compositionend', '\u65e5\u672c');
    event('beforeinput', '\u65e5\u672c', 'insertFromComposition');
    c.type('b');
    await read;
    await c.rest();
    assert.deepEqual([c.landed, c.messages], [['\u65e5\u672c', 'b'], []]);
});

test('what is copied as plain text is pasted as it was: its paragraphs, and the lines in them', async () => {
    for (const text of ['one', 'one\ntwo\u2029three', '\u2029one\n\u2029\u2029two\u2029']) {
        clipboard.length = 0;
        await writeClipboard(text, '');
        const c = await completing(commandsOver, true);
        adapter(c)('paste', clipboard[0]);
        await c.rest();
        assert.deepEqual([c.landed, c.messages], [[text], []]);
    }
});
