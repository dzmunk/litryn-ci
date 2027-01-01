// The bytes Save writes when the session cannot answer (EDITOR_APP "Application and files"),
// against the session's own: over files with a byte order mark, NUL, bytes that are no UTF-8 and
// mixed line endings, the page's bytes after changes not yet acknowledged are the very ones the
// real host and worker then hold once they have taken them, and open as the text shown. It runs on
// Node alone, as every host test does on every platform: the edits as Source makes them, joined
// into those changes, are core/kept_source.test.ts's.
// argv: worker.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { keptBytes } from '../apps/editor/src/core/kept_bytes.ts';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { createEditorHost } from '../apps/editor/host/session.mjs';
import { VERSION } from '../apps/editor/host/protocol_constants.mjs';

/** What Save writes of `held`, the session's snapshot, with `changes` made to its text. */
const kept = (held, changes) => keptBytes(held, Buffer.from(held.source, 'base64'), changes);

const worker = new EditorWorker(path.resolve(process.argv[2]), [
    'Tinos',
    ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${face}.ttf`),
    ),
]);
const host = await createEditorHost({
    worker,
    starter: await fs.readFile('examples/authoring-blank.litryn'),
    manifest: { workerProtocol: VERSION },
});
const writer = 'kept-writer-aaaaaaaaaaaaaaaa',
    page = 'kept-page-aaaaaaaaaaaaaaaaaa';
let current = await host.post('lease', { writer, page });
const post = async (route, extra) =>
    (current = await host.post(route, {
        writer,
        page,
        document: current.document,
        revision: current.revision,
        sequence: String(BigInt(current.highWater) + 1n),
        ...extra,
    }));
const open = async (bytes) => {
    await post('open', { bytes: Buffer.from(bytes).toString('base64'), name: 'kept.litryn' });
    assert.equal(current.status, 0);
};

let seed = 20261215;
const random = (n) => {
    seed = (Math.imul(seed, 1103515245) + 12345) >>> 0;
    return Math.floor((seed / 2 ** 32) * n);
};
const PIECES = [
    ...['a', 'Text ', '\\strong{b}', '{', '\n', '\n', '\r\n', '\r\n', '\r', 'é', '漢字', '😀', '�'],
    ...[[0], [0xff], [0xc3], [0xe2, 0x82], [0xed, 0xa0, 0x80], [0xf0, 0x9f], [0, 0, 0xfe]],
].map((piece) => Buffer.from(piece));
const file = () =>
    Buffer.concat([
        ...(random(2) ? [Buffer.from([0xef, 0xbb, 0xbf])] : []),
        ...Array.from({ length: random(40) }, () => PIECES[random(PIECES.length)]),
    ]);
const TYPED = ['x', '\n', 'é\n', '😀', '', '', 'two\nlines', '�'];
const whole = (text, at) => {
    const low = text.charCodeAt(at);
    return low >= 0xdc00 && low < 0xe000 ? at - 1 : at;
};
/** Changes at one to six places of `text`, in order and apart, as Source's edits join into. */
const edit = (text) => {
    const places = Array.from({ length: 2 * (1 + random(6)) }, () =>
        whole(text, random(text.length + 1)),
    ).sort((a, b) => a - b);
    const changes = [];
    let end = -1;
    for (let i = 0; i < places.length; i += 2) {
        if (places[i] <= end) continue;
        end = random(2) ? places[i] : places[i + 1];
        const insert = TYPED[random(TYPED.length)];
        if (end > places[i] || insert) changes.push({ from: places[i], to: end, insert });
    }
    return changes;
};
/** `text` with `changes` made. */
const applied = (text, changes) =>
    changes.reduceRight(
        (made, { from, to, insert }) => made.slice(0, from) + insert + made.slice(to),
        text,
    );
/** Runs of bytes that are no text are one once nothing is between them. */
const shown = (text) => text.replace(/\ufffd+/g, '\ufffd');
const same = (actual, expected, what) =>
    assert.equal(Buffer.from(actual).toString('hex'), Buffer.from(expected).toString('hex'), what);

let atoms = 0,
    edited = 0,
    met = 0;
try {
    for (let round = 0; round < 400; round++) {
        const bytes = file();
        await open(bytes);
        const held = current;
        atoms += held.atoms.length / 3;
        same(kept(held, []), bytes, 'unedited');
        const changes = edit(held.projection),
            text = applied(held.projection, changes),
            written = kept(held, changes);
        if (changes.length) {
            await post('command', {
                kind: 'source',
                changes: changes.map(({ from, to, insert }) => ({ from, to, text: insert })),
            });
            assert.equal(current.status, 0, `round ${round}`);
            edited += changes.length;
            // Two line endings that met as CR and LF are one to the session; here they stay two.
            if (shown(current.projection) === shown(text))
                same(written, Buffer.from(current.source, 'base64'), `round ${round}`);
            else met++;
        }
        await open(written);
        assert.equal(shown(current.projection), shown(text), `round ${round}: the file opens so`);
    }
    assert(atoms > 500 && edited > 500 && met > 0 && met < 40, `${atoms} ${edited} ${met}`);
    console.log(
        `PASS the bytes kept without the session are the session's own: 400 files with ${atoms} runs of bytes that are no text, ${edited} changes`,
    );
} finally {
    worker.close();
}
