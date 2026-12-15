// The bytes Save writes when the session cannot answer (EDITOR_APP "Application and files"),
// against the session's own: over files with a byte order mark, NUL, bytes that are no UTF-8 and
// mixed line endings, the page's bytes after edits not yet acknowledged are the very ones the real
// host and worker then hold once they have taken them, and open as the text shown.
// argv: worker.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { ChangeSet, Text } from '../apps/editor/node_modules/@codemirror/state/dist/index.js';
import { build } from '../apps/editor/node_modules/esbuild/lib/main.js';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { createEditorHost } from '../apps/editor/host/session.mjs';
import { VERSION } from '../apps/editor/host/protocol_constants.mjs';

const bundle = await build({
    entryPoints: ['apps/editor/src/core/kept_source.ts'],
    bundle: true,
    platform: 'node',
    format: 'cjs',
    write: false,
    // The test's change sets and the module's are one library's.
    external: ['@codemirror/state'],
});
const exported = { exports: {} };
new Function('module', 'exports', 'require', bundle.outputFiles[0].text)(
    exported,
    exported.exports,
    () => ({ ChangeSet, Text }),
);
const { keptSource } = exported.exports;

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
/** An edit of one to three places, as Source makes them. */
const edit = (text) => {
    const places = Array.from({ length: 2 * (1 + random(3)) }, () =>
        whole(text, random(text.length + 1)),
    ).sort((a, b) => a - b);
    const changes = [];
    for (let i = 0; i < places.length; i += 2) {
        if (i && places[i] <= changes.at(-1).to) continue;
        const to = random(2) ? places[i] : places[i + 1];
        changes.push({ from: places[i], to, insert: TYPED[random(TYPED.length)] });
    }
    return ChangeSet.of(changes, text.length);
};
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
        same(keptSource({ current: held, edits: [], text: held.projection }), bytes, 'unedited');
        const edits = [];
        let text = held.projection;
        for (let i = 1 + random(4); i; i--) {
            const set = edit(text);
            if (set.empty) continue;
            edits.push(set);
            text = set.apply(Text.of(text.split('\n'))).toString();
        }
        const kept = keptSource({ current: held, edits, text });
        const made = edits.reduce(
            (all, set) => all.compose(set),
            ChangeSet.empty(held.projection.length),
        );
        const changes = [];
        made.iterChanges((from, to, _from, _to, inserted) =>
            changes.push({ from, to, text: inserted.toString() }),
        );
        if (changes.length) {
            await post('command', { kind: 'source', changes });
            assert.equal(current.status, 0, `round ${round}`);
            edited += edits.length;
            // Two line endings that met as CR and LF are one to the session; here they stay two.
            if (shown(current.projection) === shown(text))
                same(kept, Buffer.from(current.source, 'base64'), `round ${round}`);
            else met++;
        }
        await open(kept);
        assert.equal(shown(current.projection), shown(text), `round ${round}: the file opens so`);
        // A letter typed that the page did not list is in them too.
        const at = whole(held.projection, random(held.projection.length + 1));
        const typed = ChangeSet.of({ from: at, insert: 'x' }, held.projection.length);
        text = typed.apply(Text.of(held.projection.split('\n'))).toString();
        same(
            keptSource({ current: held, edits: [], text }),
            keptSource({ current: held, edits: [typed], text }),
            `round ${round}: unlisted`,
        );
    }
    // A command's change and the person's, met where neither could be joined to the other: both
    // are in the file, beside the untouched bytes.
    await open(Buffer.from('one\r\ntwo \xff three\n', 'latin1'));
    const shownFrom = current,
        typed = ChangeSet.of({ from: 4, to: 7, insert: 'TWO' }, shownFrom.projection.length);
    await post('command', { kind: 'source', changes: [{ from: 5, to: 7, text: 'wenty' }] });
    const both = Buffer.from(
        keptSource({
            current,
            shown: shownFrom,
            edits: [typed],
            text: typed.apply(Text.of(shownFrom.projection.split('\n'))).toString(),
        }),
    ).toString('latin1');
    assert.equal(both, 'one\r\nTWOenty \xff three\n');
    assert(atoms > 500 && edited > 500 && met > 0 && met < 40, `${atoms} ${edited} ${met}`);
    console.log(
        `PASS the bytes kept without the session are the session's own: 400 files with ${atoms} runs of bytes that are no text, ${edited} edits`,
    );
} finally {
    worker.close();
}
