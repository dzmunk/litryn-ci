// What a copy puts on the clipboard and why a paste of it came as its text alone (EDITING "Copied
// source"), over the tests' own clipboard.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { clipboard, commandsOver } from '../testing/page_commands';
import { completing } from '../testing/held_completion';
import { pastedPlain, writeClipboard } from './copied_source';

/** A browser whose clipboard takes items, or refuses them. */
function takingItems(write: (held: Record<string, Blob>) => void) {
    const { document, ClipboardItem } = globalThis as {
        document?: unknown;
        ClipboardItem?: unknown;
    };
    const held = navigator.clipboard as { write?: unknown };
    Object.assign(globalThis, {
        ClipboardItem: class {
            constructor(readonly held: Record<string, Blob>) {}
        },
        document: {
            createElement: (name: string) => ({
                parts: [] as string[],
                set: '',
                setAttribute(key: string, value: string) {
                    this.set = ` ${key}="${value}"`;
                },
                append(...parts: (string | { outerHTML: string })[]) {
                    for (const part of parts)
                        this.parts.push(typeof part === 'string' ? part : part.outerHTML);
                },
                get outerHTML() {
                    return name === 'br'
                        ? '<br>'
                        : `<${name}${this.set}>${this.parts.join('')}</${name}>`;
                },
            }),
        },
    });
    held.write = async ([item]: [{ held: Record<string, Blob> }]) => write(item.held);
    return () => {
        Object.assign(globalThis, { document, ClipboardItem });
        delete held.write;
    };
}

test('a copy holds its text, and its source beside it as HTML of that text', async () => {
    clipboard.length = 0;
    let types: Record<string, Blob> = {};
    const restore = takingItems((held) => (types = held));
    try {
        // A line break within a paragraph is told from a paragraph's end, in the text and in the
        // HTML, and a paste reads each as it was (tests/native_input.mjs).
        for (const [text, plain, html] of [
            ['one\ntwo', 'one\vtwo', '<span data-litryn="\\strong{one}">one<br>two</span>'],
            [
                'one\ntwo\u2029\u2029three',
                'one\vtwo\n\nthree',
                '<div data-litryn="\\strong{one}"><p>one<br>two</p><p><br></p><p>three</p></div>',
            ],
        ]) {
            await writeClipboard(text, '\\strong{one}');
            assert.equal(await types['text/plain'].text(), plain);
            assert.equal(await types['text/html'].text(), html);
        }
        assert.deepEqual(clipboard, []);
        // Text that is all there is goes as text, as ever.
        await writeClipboard('one\ntwo\u2029three', '');
        assert.deepEqual(clipboard, ['one\vtwo\nthree']);
    } finally {
        restore();
    }
});

test('a browser that takes no items, or refuses them, copies the text', async () => {
    clipboard.length = 0;
    await writeClipboard('one', '\\strong{one}');
    const restore = takingItems(() => {
        throw Error('denied');
    });
    try {
        await writeClipboard('two', '\\strong{two}');
        assert.deepEqual(clipboard, ['one', 'two']);
        // An object alone has no text to write instead.
        await assert.rejects(writeClipboard('', '\\stamp'), /denied/);
    } finally {
        restore();
    }
    await assert.rejects(writeClipboard('', '\\stamp'), /could not be copied/);
    assert.deepEqual(clipboard, ['one', 'two']);
});

test('a paste of its text alone says what of it the document does not take', async () => {
    const told = (reason: string, name: string, problem: number | null = null, text = 'x') =>
        pastedPlain({ reason, name, problem }, text);
    assert.equal(
        await told('command', 'stamp'),
        'Pasted as plain text: this document has no command named \\stamp.',
    );
    assert.equal(
        await told('file', 'photo.png', null, ''),
        'Not pasted: this document has no file named photo.png.',
    );
    assert.match(
        await told('problem', 'heavy', 3170),
        /^Pasted as plain text: heavy: No style has this name: .*[^.]\.$/,
    );
    assert.match(await told('file', `${'a'.repeat(80)}.png`), / a{40}…\.$/);
});

test('the notice of a paste of its text alone is shown, once', async () => {
    const c = await completing(commandsOver, true);
    c.paste('p', '\\nothere{p}');
    await c.rest();
    assert.deepEqual(c.landed, ['p as \\nothere{p}']);
    assert.deepEqual(c.confirmations, [
        'Pasted as plain text: this document has no command named \\nothere.',
    ]);
    assert.deepEqual(c.messages, []);
});
