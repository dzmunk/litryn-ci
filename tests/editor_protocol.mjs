import assert from 'node:assert/strict';
import path from 'node:path';
import fs from 'node:fs/promises';
import { EditorWorker, encodeChanges } from '../apps/editor/host/worker.mjs';
import { COMPOSITION_FIELD, OP, STAND_INS } from '../apps/editor/host/protocol_constants.mjs';
import { SOURCE_CHANGE } from '../apps/editor/host/source_delta.mjs';
import { storySource } from './story_fixture.mjs';
// A literal name: its u64 byte length, then its bytes zero padded to a multiple of eight.
const object = (name) => {
    const bytes = Buffer.from(name);
    const b = Buffer.alloc(8 + Math.ceil(bytes.length / 8) * 8);
    b.writeBigUInt64BE(BigInt(bytes.length));
    bytes.copy(b, 8);
    return b;
};
// Literal page tree delete: action word, two exact deltas, three names, extension, subject.
const treeDelete = (name) => {
    const head = Buffer.alloc(56);
    head.writeBigUInt64BE(5n);
    head.writeBigUInt64BE(1n, 16);
    head.writeBigUInt64BE(1n, 40);
    const extension = Buffer.alloc(160);
    for (const at of [24, 48, 72, 96]) extension.writeBigUInt64BE(1n, at);
    return Buffer.concat([head, object(''), object(''), object(''), extension, object(name)]);
};
const workerPath = path.resolve(process.argv[2] || 'build-native-edit/litryn_editor_worker');
const workerArguments = [
    'Tinos',
    ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
];
const worker = new EditorWorker(workerPath, workerArguments);
// What is asked before a document is open is refused, and the worker goes on: the next opens one.
{
    const own = new EditorWorker(workerPath, workerArguments);
    try {
        for (const op of [OP.publishing_state, OP.source_edit, OP.prepare_sections, OP.preflight]) {
            const refused = await own.request(op, 1, 0, 1);
            assert.notEqual(refused.status, 0);
            assert.deepEqual([refused.revision, refused.source, refused.problems], ['0', '', []]);
        }
        const source = '\\paginate(text){One \\nosuch{word}.}\n';
        const opened = await own.request(OP.open, 1, 0, 0, Buffer.from(source));
        assert.equal(opened.status, 0);
        assert.equal(opened.projection, source);
        console.log('PASS what is asked before a document is open is refused and ends nothing');
    } finally {
        own.close();
    }
}
/** What else there is to say of each problem of `read`, the reply of `own` that told them. */
async function askedOf(own, document, { revision, problems }) {
    const params = { problems: problems.map(({ code, at }) => ({ code, at })) },
        payload = Buffer.from(JSON.stringify({ method: 'litryn/problems', params })),
        reply = await own.request(OP.language, document, 0, revision, payload);
    assert.equal(reply.status, 0);
    return JSON.parse(reply.json);
}
// Names cross the wire whole, however long (EDITOR_APP "Names"): the graph reads a story and a
// style named in 200 bytes and a frame named in 5000, and an operation carrying the story's and
// the style's names applies the style, its replay the same.
{
    const long = (stem, length) => `${stem}-${'x'.repeat(length - stem.length - 1)}`;
    const story = long('story', 200),
        style = long('style', 200),
        frame = long('frame', 5000);
    const source = `\\style(${style},font-size:14pt)
\\page(p,width:8in,height:10in){\\frame(${frame},x:1in,y:1in,width:3in,height:2in)}
\\story(${story},through:[${frame}]){Alpha}
`;
    const own = new EditorWorker(workerPath, workerArguments);
    try {
        const opened = await own.request(OP.open, 1, 0, 0, Buffer.from(source));
        assert.equal(opened.status, 0);
        let r = await own.request(OP.publishing_state, 1, 0, opened.revision);
        assert.deepEqual(
            r.publishing.stories.map((s) => s.id),
            [story],
        );
        assert.deepEqual(
            r.publishing.frames.map((f) => f.id),
            [frame],
        );
        assert(r.publishing.styles.some((s) => s.id === style));
        const payload = Buffer.concat([object(story), object(style)]);
        const styled = await own.request(OP.story_style, 1, 1, opened.revision, payload);
        assert.equal(styled.status, 0);
        assert(styled.committed);
        assert.equal(
            styled.projection,
            source.replace(`\\story(${story},`, `\\story(${story},text-style:${style},`),
        );
        const replayed = await own.request(OP.story_style, 1, 1, opened.revision, payload);
        assert(replayed.replayed);
        r = await own.request(OP.publishing_state, 1, 0, styled.revision);
        assert.equal(r.publishing.styles[r.publishing.stories[0].style].id, style);
        // A name one byte short of its length, or with a length past any payload, refuses
        // before any change.
        for (const bad of [
            Buffer.concat([object(story), object(style).subarray(0, 8 + 199)]),
            Buffer.concat([object(story), Buffer.alloc(8, 0xff)]),
        ]) {
            const refused = await own.request(OP.story_style, 1, 2, styled.revision, bad);
            assert.notEqual(refused.status, 0);
            assert.equal(refused.revision, styled.revision);
        }
        // A style copy is one name, without extra bytes or a count. A stale revision cannot
        // supply it, and replay cannot allocate the next free suffix.
        const name = object(style);
        for (const [bad, count] of [
            [name.subarray(0, -1), 0],
            [Buffer.concat([name, object('')]), 0],
            [name, 1],
        ]) {
            const refused = await own.request(123, 1, 2, styled.revision, bad, count);
            assert.notEqual(refused.status, 0);
            assert.equal(refused.highWater, '1');
            assert.equal(refused.source, styled.source);
        }
        const copied = await own.request(123, 1, 2, styled.revision, name);
        assert.equal(copied.status, 0);
        assert(copied.committed);
        assert.equal(copied.projection, `\\style(${style}-2,font-size:14pt)\n${styled.projection}`);
        assert((await own.request(123, 1, 2, styled.revision, name)).replayed);
        const changed = await own.request(123, 1, 2, styled.revision, object(story));
        assert.notEqual(changed.status, 0);
        assert.equal(changed.source, copied.source);
        const stale = await own.request(123, 1, 3, styled.revision, name);
        assert.notEqual(stale.status, 0);
        assert.equal(stale.source, copied.source);
        const undone = await own.request(4, 1, 4, copied.revision);
        assert.equal(undone.source, styled.source);
        console.log('PASS names of 200 and 5000 bytes cross the wire whole, both ways');
    } finally {
        own.close();
    }
}
// A Source caret followed by the two UTF-16 ends of the target call and what to show.
// A name is proposed here. Its collision with a heading id and the new reference are one edit.
{
    const own = new EditorWorker(workerPath, workerArguments);
    try {
        const heading = '\\heading[=[Fleet]=]';
        const source = `\\paginate(text){\\heading(fleet){Earlier}\n\nCafé.\n\n${heading}}`;
        const opened = await own.request(1, 1, 0, 0, Buffer.from(source));
        assert.equal(opened.status, 0);
        const caret = BigInt(source.indexOf('.'));
        const from = BigInt(source.indexOf(heading));
        const head = Buffer.alloc(144);
        head.writeBigUInt64BE(caret, 24);
        head.writeBigUInt64BE(caret, 32);
        head.writeBigUInt64BE(from, 120);
        head.writeBigUInt64BE(from + BigInt(heading.length), 128);
        head.writeBigUInt64BE(2n, 136); // title
        const payload = Buffer.concat([head, object('fleet')]);
        const request = (bytes, count = 0) => own.request(106, 1, 1, opened.revision, bytes, count);
        const changed = (at, word) => {
            const bytes = Buffer.from(payload);
            bytes.writeBigUInt64BE(word, at);
            return bytes;
        };
        for (const [bad, count] of [
            [payload, 1],
            [head],
            [payload.subarray(0, -1)],
            [Buffer.concat([payload, object('')])],
            [changed(8, 1n)], // no wrapper
            [changed(16, 1n)], // no wrapper state
            [changed(128, from)], // an empty call away from zero
            [changed(136, 5n)], // unknown show
        ]) {
            const refused = await request(bad, count);
            assert.notEqual(refused.status, 0);
            assert.equal(refused.highWater, '0');
            assert.equal(refused.source, opened.source);
        }
        const referred = await request(payload);
        assert.equal(referred.status, 0);
        assert.equal(referred.steps, 1);
        assert.equal(
            referred.projection,
            source
                .replace('Café.', 'Café\\ref(fleet-2, show: title).')
                .replace(heading, '\\heading(fleet-2)[=[Fleet]=]'),
        );
        assert((await request(payload)).replayed);
        const other = await request(changed(136, 4n));
        assert.notEqual(other.status, 0);
        assert.equal(other.source, referred.source);
        const undo = await own.request(4, 1, 2, referred.revision);
        assert.equal(undo.source, opened.source);
        const stale = await own.request(106, 1, 3, opened.revision, payload);
        assert.notEqual(stale.status, 0);
        assert.equal(stale.source, opened.source);
        console.log('PASS reference wire, exact call, replay, changed duplicate and shared Undo');
    } finally {
        own.close();
    }
}
// Deletion needs more than an unused-style warning. Refuse even a dynamic name, an unrelated
// symbol with the same spelling, or a reference through another style. Never run setup here.
for (const [extra, expected] of [
    ['', 0],
    ['\\style(next, base: quiet, italic:true)\r\n', 1],
    ['\\paginate(quiet){Other.}\r\n', 1],
    ['\\lua{error("must not run")}\r\n', undefined],
    ["\\command(note){return doc.text('a')}\r\n", undefined],
]) {
    const own = new EditorWorker(workerPath, workerArguments);
    try {
        const kept = extra + '\\paginate(t){Body.}\r\n';
        const source = '\\style(quiet, italic: true)\r\n' + kept;
        const opened = await own.request(1, 1, 0, 0, Buffer.from(source));
        assert.equal(opened.status, 0);
        const reading = await own.request(24, 1, 0, opened.revision);
        const quiet = reading.publishing.styles.find((s) => s.id === 'quiet');
        assert.equal(quiet.nameReferences, expected, extra);
        const name = object('quiet');
        const removed = await own.request(124, 1, 1, opened.revision, name);
        if (expected !== 0) {
            assert.notEqual(removed.status, 0, extra);
            assert.equal(removed.source, opened.source);
            assert.equal(removed.steps, 0);
            continue;
        }
        assert.equal(removed.status, 0);
        assert.equal(removed.source, Buffer.from(kept).toString('base64'));
        assert.equal(removed.steps, 1);
        assert((await own.request(124, 1, 1, opened.revision, name)).replayed);
        assert.notEqual((await own.request(124, 1, 1, opened.revision, object('t'))).status, 0);
        const undo = await own.request(4, 1, 2, removed.revision);
        assert.equal(undo.source, opened.source);
        const stale = await own.request(124, 1, 3, opened.revision, name);
        assert.notEqual(stale.status, 0);
        assert.equal(stale.source, opened.source);
    } finally {
        own.close();
    }
}
// A text line read from a \let line (LANGUAGE §5): editing the line repaints its rule.
{
    const own = new EditorWorker(workerPath, workerArguments);
    try {
        const source = String.raw`\style(basic,align:justify)
\document(style:basic)
\let(fine-rule:(width:0.5pt))
\page(page,width:8in,height:10in){
  \frame(f,x:1in,y:1in,width:3in,height:2in)
}
\story(a,through:[f]){\format(underline:fine-rule){Alpha}}
`;
        const opened = await own.request(OP.open, 1, 0, 0, Buffer.from(source));
        assert.equal(opened.status, 0);
        assert.equal((await own.request(8, 1, 1, opened.revision)).status, 0);
        const thickness = (html) => {
            const rule = /data-rule="1 \d+ \d+ -?\d+ (-?\d+) -?\d+ (-?\d+)"/.exec(html);
            return BigInt(rule[2]) - BigInt(rule[1]);
        };
        const thin = await own.request(6, 1, 0, opened.revision);
        assert.equal(thin.renderStatus, 0);
        const at = source.indexOf('0.5pt');
        const edited = await own.request(
            2,
            1,
            2,
            opened.revision,
            encodeChanges([{ from: at, to: at + 5, text: '2pt' }]),
            1,
        );
        assert.equal(edited.status, 0);
        const thick = await own.request(6, 1, 0, edited.revision);
        assert.equal(thick.renderStatus, 0);
        // Two points is 2/72 of 2^32 units, materialized once; half a point a quarter of that.
        assert.equal(thickness(thick.html), 119304647n);
        const before = thickness(thin.html);
        assert(before > 29800000n && before < 30000000n, String(before));
        console.log('PASS a text line read from a \\let line repaints when the line changes');
    } finally {
        own.close();
    }
}
// A frame's own paint on the live path (LANGUAGE §5): editing the colour its fill names and
// its corner repaints it, records equal to a cold open of the edited source.
{
    const source = String.raw`\style(basic,align:justify)
\document(style:basic)
\let(sand:(r:222,g:203,b:164))
\page(page,width:8in,height:10in){
  \frame(f,x:1in,y:1in,width:3in,height:2in,fill:sand,stroke:(paint:black,width:2pt),corner:4pt){Alpha}
}
`;
    const paint = (html) =>
        [...html.matchAll(/<path data-graphic="1 \d+ [^"]*" d="[^"]*"[^>]*\/>/g)].map((m) => m[0]);
    const cold = async (text) => {
        const own = new EditorWorker(workerPath, workerArguments);
        try {
            const opened = await own.request(OP.open, 1, 0, 0, Buffer.from(text));
            assert.equal(opened.status, 0);
            assert.equal((await own.request(8, 1, 1, opened.revision)).status, 0);
            const prepared = await own.request(6, 1, 0, opened.revision);
            assert.equal(prepared.renderStatus, 0);
            return paint(prepared.html);
        } finally {
            own.close();
        }
    };
    const own = new EditorWorker(workerPath, workerArguments);
    try {
        const opened = await own.request(OP.open, 1, 0, 0, Buffer.from(source));
        assert.equal(opened.status, 0);
        assert.equal((await own.request(8, 1, 1, opened.revision)).status, 0);
        const first = await own.request(6, 1, 0, opened.revision);
        assert.equal(first.renderStatus, 0);
        // Its fill, then its stroke, both rounded outlines.
        const before = paint(first.html);
        assert.equal(before.length, 2);
        assert.match(before[0], / 2 [^"]* 222 203 164" d="M [^"]* C /);
        assert.match(before[1], / 3 [^"]* 0 0 0" d="M [^"]* C /);
        let text = source;
        let revision = opened.revision;
        for (const [from, to, sequence] of [
            ['(r:222,g:203,b:164)', '(r:10,g:20,b:30)', 2],
            ['corner:4pt', 'corner:8pt', 3],
        ]) {
            const at = text.indexOf(from);
            const edited = await own.request(
                2,
                1,
                sequence,
                revision,
                encodeChanges([{ from: at, to: at + from.length, text: to }]),
                1,
            );
            assert.equal(edited.status, 0);
            text = text.slice(0, at) + to + text.slice(at + from.length);
            revision = edited.revision;
            const live = await own.request(6, 1, 0, revision);
            assert.equal(live.renderStatus, 0);
            assert.deepEqual(paint(live.html), await cold(text));
        }
        assert.notDeepEqual(await cold(text), before);
        console.log("PASS a frame's own paint repaints live as a cold open paints it");
    } finally {
        own.close();
    }
}
// Non-printing layers on the live path: operation 87 writes `non-printing:` for the layers it
// lists by index, the twentieth here, the next complete publication's facts leave the layer's paint
// and text out, and Undo brings both back.
{
    const own = new EditorWorker(workerPath, workerArguments);
    try {
        const between = Array.from({ length: 18 }, (_, k) => `L${k + 1}`).join(', ');
        const layered = Buffer.from(
            `\\document(layers: [art, ${between}, notes], default-layer: art)\n` +
                '\\story(n, through: [g]){Hidden words.}\n' +
                '\\page(p, width: 6in, height: 9in){\n' +
                '  \\rectangle(x: 1in, y: 1in, width: 1in, height: 1in, fill: (r: 1, g: 2, b: 3))\n' +
                '  \\group(layer: notes){\n' +
                '    \\rectangle(x: 1in, y: 3in, width: 1in, height: 1in, fill: (r: 44, g: 55, b: 66))\n' +
                '    \\frame(g, x: 1in, y: 5in, width: 4in, height: 1in)\n' +
                '  }\n' +
                '}\n',
        );
        const opened = await own.request(OP.open, 1, 0, 0, layered);
        assert.equal(opened.status, 0);
        assert.equal((await own.request(8, 1, 1, opened.revision)).status, 0);
        const facts = async (revision) => {
            const complete = await own.request(19, 1, 0, revision);
            assert.equal(complete.renderStatus, 0);
            const payload = Buffer.alloc(8);
            payload.writeBigUInt64BE(BigInt(complete.publication));
            const q = await own.request(44, 1, 0, revision, payload);
            assert.equal(q.status, 0);
            return Buffer.from(q.facts, 'base64');
        };
        // A drawn shape has no name in the facts: its record ends in no stroke, its colour and no
        // image, five little-endian words.
        const painted = (bytes, rgb) => {
            const tail = Buffer.alloc(40);
            [0, ...rgb, 0].forEach((v, i) => tail.writeBigUInt64LE(BigInt(v), 8 * i));
            return bytes.includes(tail);
        };
        const shown = await facts(opened.revision);
        assert(painted(shown, [44, 55, 66]) && shown.includes('Hidden words'));
        const listed = async (revision) =>
            (await own.request(OP.publishing_state, 1, 0, revision)).publishing.documentLayers;
        const before = await listed(opened.revision);
        assert.equal(before.length, 20);
        assert.deepEqual(before[19], { name: 'notes', nonPrinting: false });
        const notes = Buffer.alloc(8);
        notes.writeBigUInt64BE(19n);
        // A count its payload does not hold refuses.
        const short = await own.request(OP.non_printing, 1, 99, opened.revision, notes, 2);
        assert.notEqual(short.status, 0);
        const set = await own.request(OP.non_printing, 1, 2, opened.revision, notes, 1);
        assert.equal(set.status, 0);
        assert(set.committed);
        assert(Buffer.from(set.source, 'base64').includes('non-printing: notes'));
        const after = await listed(set.revision);
        assert.deepEqual(
            after.flatMap((l, k) => (l.nonPrinting ? [k] : [])),
            [19],
        );
        const hidden = await facts(set.revision);
        assert(painted(hidden, [1, 2, 3]));
        assert(!painted(hidden, [44, 55, 66]) && !hidden.includes('Hidden words'));
        const undone = await own.request(4, 1, 3, set.revision);
        assert.equal(undone.status, 0);
        assert.equal(undone.source, opened.source);
        const back = await facts(undone.revision);
        assert(painted(back, [44, 55, 66]) && back.includes('Hidden words'));
        console.log(
            'PASS non-printing on the live path: one edit, facts without the layer, Undo restores',
        );
    } finally {
        own.close();
    }
}
// A \font's family of any length crosses the wire whole, as a name in the graph's font records,
// before and after an edit.
{
    const own = new EditorWorker(workerPath, workerArguments);
    try {
        const family = `Harbour ${'Serif '.repeat(50)}Long`;
        const opened = await own.request(
            OP.open,
            1,
            0,
            0,
            Buffer.from(
                `\\font("${family}", file: "fonts/long.ttf", font-weight: 700)\n` +
                    `\\paginate(s){\\format(font-family: "${family}"){Text.}}\n`,
            ),
        );
        assert.equal(opened.status, 0);
        const fonts = async (revision) =>
            (await own.request(OP.publishing_state, 1, 0, revision)).publishing.fonts;
        assert.deepEqual(await fonts(opened.revision), [{ family, face: 'bold' }]);
        const text = Buffer.from(opened.source, 'base64').toString('utf8').indexOf('Text.');
        const typed = await own.request(
            OP.source_edit,
            1,
            2,
            opened.revision,
            encodeChanges([{ from: text, to: text, text: 'More. ' }]),
            1,
        );
        assert.equal(typed.status, 0);
        assert(typed.committed);
        assert.deepEqual(await fonts(typed.revision), [{ family, face: 'bold' }]);
        console.log(
            'PASS a font family of 312 bytes crosses the wire whole, before and after an edit',
        );
    } finally {
        own.close();
    }
}
// What can be written, and what mends a problem, is answered before trust; the setup here would fail
// if it ran.
{
    const own = new EditorWorker(workerPath, workerArguments);
    try {
        const declared = Buffer.from(
            '\\lua{error("setup must not run")}\n' +
                '\\command(note, inputs: (kind: \\choice([info, warn])), subject: kind, takes: inline){\n' +
                "  error('a body must not run')\n}\n" +
                '\\paginate(s){Prose \\note("warn"){x}.}',
        );
        const opened = await own.request(1, 1, 0, 0, declared);
        assert.equal(opened.status, 0);
        assert(!opened.trusted);
        const answer = await own.request(OP.publishing_state, 1, 0, opened.revision);
        assert.equal(answer.status, 0);
        assert.equal(answer.trusted, false);
        assert.equal(answer.source, opened.source);
        // A request `litryn lsp` takes, the place a character of the text.
        const asked = (method, before = '\\') => {
            const at = declared.indexOf('\\note("warn"') + before.length;
            const position = { line: 0, character: at };
            return Buffer.from(JSON.stringify({ method, params: { position } }));
        };
        const complete = asked('textDocument/completion');
        const offered = await own.request(OP.language, 1, 0, opened.revision, complete);
        assert.equal(offered.status, 0);
        assert.equal(offered.trusted, false);
        assert.equal(JSON.parse(offered.json).items[0].label, 'note');
        const values = asked('textDocument/completion', '\\note(');
        const choices = await own.request(OP.language, 1, 0, opened.revision, values);
        assert.deepEqual(
            JSON.parse(choices.json)
                .items.map((item) => item.label)
                .filter((label) => ['info', 'warn'].includes(label)),
            ['info', 'warn'],
        );
        const named = asked('textDocument/definition');
        const found = await own.request(OP.language, 1, 0, opened.revision, named);
        const [{ targetUri, targetSelectionRange }] = JSON.parse(found.json);
        const from = declared.indexOf('note, inputs');
        assert.deepEqual([targetUri, targetSelectionRange.start.character], ['', from]);
        assert.equal(targetSelectionRange.end.character, from + 'note'.length);
        // Refused for another revision, with a sequence, without a request, for bytes that are
        // none, for a method there is not and for one whose answer is in lines.
        for (const [sequence, revision, payload] of [
            [0, BigInt(opened.revision) + 1n, complete],
            [1, opened.revision, complete],
            [0, opened.revision, undefined],
            [0, opened.revision, Buffer.from('{"method":')],
            [0, opened.revision, asked('textDocument/rename')],
            [0, opened.revision, asked('textDocument/foldingRange')],
        ]) {
            const refused = await own.request(OP.language, 1, sequence, revision, payload);
            assert.notEqual(refused.status, 0);
            assert.equal(refused.json, null);
        }
        // A refused declaration is located data, with status zero and no execution.
        const invalid = Buffer.from(
            '\\lua{while true do end}\n\\command(lua){ }\n\\paginate(s){Prose.}',
        );
        const reopened = await own.request(1, 2, 1, opened.revision, invalid);
        assert.equal(reopened.status, 0);
        const problem = await own.request(OP.publishing_state, 2, 0, reopened.revision);
        assert.equal(problem.status, 0);
        // With explicit trust the helpers that loop (3444) and the declaration (3420) are its
        // problems, each at its place.
        const trust = await own.request(8, 2, 1, reopened.revision);
        assert.equal(trust.trusted, true);
        const rendered = await own.request(6, 2, 0, reopened.revision);
        const from3420 = invalid.indexOf('\\command'),
            to3420 = invalid.indexOf('\n\\paginate');
        const helpers = invalid.indexOf('\n');
        assert.deepEqual(rendered.problems, [
            { code: 3444, at: 0, length: helpers, from: 0, to: helpers },
            { code: 3420, at: from3420, length: to3420 - from3420, from: from3420, to: to3420 },
        ]);
        assert.deepEqual(await askedOf(own, 2, rendered), [
            {
                stands: STAND_INS.indexOf('declaration'),
                command: 0,
                note: 'Its Lua ran for more steps than a call may take: does a loop never end?',
            },
            { stands: STAND_INS.indexOf('declaration'), command: from3420 },
        ]);
        // A page width relative to nothing stands in: the page is left out with it, and the
        // document still renders.
        const relative = Buffer.from('\\page(p,width:50%,height:9in)\n');
        const geometry = await own.request(1, 3, 2, reopened.revision, relative);
        assert.equal(geometry.status, 0);
        const geometryTrust = await own.request(8, 3, 1, geometry.revision);
        assert.equal(geometryTrust.trusted, true);
        const standing = await own.request(6, 3, 0, geometry.revision);
        assert.equal(standing.renderStatus, 0, standing.diagnostic);
        assert.equal(standing.diagnostic, '');
        // A call's message reaches the host whole as its problem's note, here naming a 999-byte
        // global.
        const failing = Buffer.from(
            `\\command(bad){ return ${'w'.repeat(999)}() }\n` + '\\paginate(s){Text \\bad more.}\n',
        );
        const calling = await own.request(1, 4, 2, geometryTrust.revision, failing);
        assert.equal(calling.status, 0);
        assert.equal((await own.request(8, 4, 1, calling.revision)).trusted, true);
        const said = await own.request(6, 4, 0, calling.revision);
        assert.equal(said.renderStatus, 0, said.diagnostic);
        assert.deepEqual(
            said.problems.map((p) => [p.code, failing.toString('utf8', p.from, p.to)]),
            [[3199, '\\bad']],
        );
        const [{ note }] = await askedOf(own, 4, said);
        assert(note.includes(`global '${'w'.repeat(999)}'`));
        // A character no font has in a header is one problem however many pages the header stands
        // on, and carries no box: each page's regions say where the character stands in.
        const repeated =
            '\\paginate(s, width: 3in, height: 3in, margin: 0.75in, header: {Run 😀 on})' +
            '{One.\n\n\\break(kind: page)\n\nTwo.}\n';
        const pages = await own.request(1, 5, 2, calling.revision, Buffer.from(repeated));
        assert.equal(pages.status, 0);
        const headed = await own.request(6, 5, 0, pages.revision);
        assert.equal(headed.renderStatus, 0, headed.diagnostic);
        assert.deepEqual(
            headed.problems.map((p) => [p.code, repeated.slice(p.from, p.to), p.mark]),
            [[3421, '😀', undefined]],
        );
        console.log(
            'PASS declared commands before trust, refused before setup after it, a message whole, ' +
                "a repeated header's missing character one problem",
        );
    } finally {
        own.close();
    }
}
// A worker asked for replacements tells of a document's problems what changed (EDITOR_APP
// "Problems"): its host holds after each reply, over edits that make mistakes and mend them, what
// one that is told all of them does; a letter tells none, however many there are.
{
    const replacing = new EditorWorker(workerPath, workerArguments),
        whole = new EditorWorker(workerPath, workerArguments);
    try {
        const paragraph =
            'One \\nosuch{two} three \\strong(:){four} é😀\\heading(level: 9){five}.\n\n';
        const source = Buffer.concat([
            Buffer.from(`\\paginate(s){\n${paragraph.repeat(8)}`),
            Buffer.from([0x53, 0xff, 0xc3, 0x0a, 0x0a]),
            Buffer.from(`${paragraph.repeat(8)}}\n`),
        ]);
        let told = null;
        const both = async (...request) => {
            const [reply, wanted] = await Promise.all(
                [replacing, whole].map((own) => own.request(...request)),
            );
            assert.equal(reply.status, 0);
            assert.equal(reply.source, wanted.source);
            assert.deepEqual(reply.problems, wanted.problems);
            told = reply[SOURCE_CHANGE]?.told;
            return reply;
        };
        let r = await both(OP.open, 1, 0, 0, source),
            sequence = 0,
            most = 0;
        await replacing.replaceSources(1);
        r = await both(OP.prepare, 1, 0, r.revision);
        const edit = (from, to, text) =>
            both(OP.source_edit, 1, ++sequence, r.revision, encodeChanges([{ from, to, text }]), 1);
        assert(r.problems.length > 32, `${r.problems.length} problems`);
        for (const letter of 'letters') {
            r = await edit(
                r.projection.indexOf('One') + 1,
                r.projection.indexOf('One') + 1,
                letter,
            );
            assert.deepEqual(told, { changes: [], added: [] }, 'a letter tells none');
            r = await both(OP.prepare, 1, 0, r.revision);
            assert.deepEqual(told, { changes: [], added: [] }, 'nor do its pages');
        }
        const written = [
            'x',
            'é',
            '😀',
            '\n\n',
            '{',
            '}',
            '\\nosuch{y}',
            '\\strong(:){z}',
            '(',
            '\\',
        ];
        let seed = 11;
        const random = (n) => ((seed = (seed * 1103515245 + 12345) % 2 ** 31) >> 8) % n;
        // A place between two characters.
        const place = (from, to) => {
            const at = from + random(to - from + 1),
                unit = r.projection.charCodeAt(at);
            return unit >= 0xdc00 && unit < 0xe000 ? at - 1 : at;
        };
        for (let i = 0; i < 80; i++) {
            const from = place(0, r.projection.length),
                to = random(3) ? from : place(from, Math.min(from + 9, r.projection.length));
            r = await edit(from, Math.max(from, to), written[random(written.length)]);
            most = Math.max(most, told.added.length);
            if (random(2)) r = await both(OP.prepare, 1, 0, r.revision);
            if (random(3)) r = await both(OP.undo, 1, ++sequence, r.revision);
            if (random(2)) r = await both(OP.prepare, 1, 0, r.revision);
        }
        console.log(
            `PASS a host told what changed of ${r.problems.length} problems holds them all, at most ${most} told of an edit`,
        );
    } finally {
        replacing.close();
        whole.close();
    }
}
try {
    const a = Buffer.from(storySource('', 'Hello world.'));
    const hello = a.indexOf('Hello');
    const typed = (text) => a.toString().slice(0, hello) + text + a.toString().slice(hello);
    let r = await worker.request(1, 1, 0, 0, a);
    assert.equal(r.status, 0);
    assert.equal(r.document, '1');
    // Where the page looks and what it asks for are outside replay identity: the same Open,
    // stated from another viewport or asking for another page, is the same request.
    worker.viewport = [3, 7];
    r = await worker.request(1, 1, 0, 0, a);
    worker.viewport = [0, 0];
    assert(r.replayed);
    worker.ask = [5, 6];
    r = await worker.request(1, 1, 0, 0, a);
    worker.ask = [0, 0];
    assert(r.replayed);
    assert.equal(r.revision, '1');
    r = await worker.request(2, 1, 1, 1, encodeChanges([{ from: hello, to: hello, text: 'X' }]), 1);
    assert.equal(r.projection, typed('X'));
    assert.equal(r.steps, 1);
    r = await worker.request(1, 1, 0, 0, a);
    assert(r.replayed);
    assert.equal(r.projection, typed('X'));
    assert.equal(r.steps, 1);
    const b = Buffer.from('\ufeffNew\r\nbody\r');
    r = await worker.request(1, 2, 2, 2, b);
    assert.equal(r.status, 0);
    assert.equal(r.document, '2');
    assert.equal(r.steps, 0);
    assert.equal(r.source, b.toString('base64'));
    assert(!r.trusted);
    r = await worker.request(1, 2, 2, 2, b);
    assert(r.replayed);
    assert.equal(r.document, '2');
    // A refused Open (here a files payload with no frame) leaves the current document.
    const invalid = Buffer.alloc(8);
    r = await worker.request(OP.open_with_files, 3, 1, 1, invalid);
    assert.notEqual(r.status, 0);
    assert.equal(r.document, '2');
    assert.equal(r.source, b.toString('base64'));
    assert.equal(r.highWater, '1');
    r = await worker.request(OP.open_with_files, 3, 1, 1, invalid);
    assert(r.replayed);
    assert.notEqual(r.status, 0);
    assert.equal(r.highWater, '1');
    r = await worker.request(1, 3, 1, 1, Buffer.from('Different'));
    assert.notEqual(r.status, 0);
    assert.equal(r.document, '2');
    r = await worker.request(1, 3, 2, 1, a);
    assert.equal(r.status, 0);
    assert.equal(r.document, '3');
    r = await worker.request(1, 2, 2, 2, b);
    assert.notEqual(r.status, 0);
    assert.equal(r.document, '3');
    r = await worker.request(2, 3, 1, 1, encodeChanges([{ from: hello, to: hello, text: 'é' }]), 1);
    assert.equal(r.projection, typed('é'));
    r = await worker.request(2, 3, 1, 1, encodeChanges([{ from: hello, to: hello, text: 'é' }]), 1);
    assert(r.replayed);
    assert.equal(r.steps, 1);
    assert.equal(r.revision, '2');
    r = await worker.request(4, 3, 2, 2);
    assert.equal(r.projection, a.toString());
    assert.equal(r.revision, '3');
    r = await worker.request(4, 3, 2, 2);
    assert(r.replayed);
    assert.equal(r.revision, '3');
    const settings = Buffer.alloc(16);
    settings.writeBigUInt64BE(BigInt(COMPOSITION_FIELD.align));
    settings.writeBigUInt64BE(1n, 8);
    const before = Buffer.from(r.source, 'base64').toString();
    r = await worker.request(15, 3, 0, 3);
    assert.equal(r.status, 0);
    assert.equal(r.composition.present, false);
    // Each range's absolute signed parts: the engine's defaults.
    assert.deepEqual(
        [r.composition.wordSpacing, r.composition.glyphScaling, r.composition.letterSpacing],
        [
            { min: '80%', desired: '100%', max: '133%' },
            { min: '100%', desired: '100%', max: '100%' },
            { min: '0%', desired: '0%', max: '0%' },
        ],
    );
    assert.equal(r.revision, '3');
    r = await worker.request(16, 3, 3, 3, settings);
    assert.equal(r.status, 0);
    assert(r.committed);
    const configured = r.source;
    assert.equal(
        Buffer.from(configured, 'base64').toString(),
        '\\document(align: justify)\n\n' + before,
    );
    r = await worker.request(16, 3, 3, 3, settings);
    assert(r.replayed);
    assert.equal(r.source, configured);
    assert.equal(r.steps, 1);
    r = await worker.request(15, 3, 0, 4);
    assert.equal(r.composition.justify, true);
    assert.equal(r.highWater, '3');
    const revealed = r.composition.origins[COMPOSITION_FIELD.align];
    assert.equal(r.projection.slice(revealed.from, revealed.to), 'justify');
    r = await worker.request(15, 3, 0, 3);
    assert.notEqual(r.status, 0);
    assert.equal(r.source, configured);
    r = await worker.request(4, 3, 4, 4);
    assert.equal(Buffer.from(r.source, 'base64').toString(), before);
    r = await worker.request(5, 3, 5, 5);
    assert.equal(r.source, configured);
    r = await worker.request(8, 3, 6, 6);
    assert.equal(r.status, 0);
    r = await worker.request(6, 3, 0, 6);
    assert.equal(r.renderStatus, 0);
    assert(r.html.length > 0);
    assert(r.usage.configured);
    assert.equal(r.usage.spaces, 0);
    const extractionBase = r,
        selection = Buffer.alloc(120),
        start = r.projection.indexOf('Hello');
    selection.writeBigUInt64BE(BigInt(start), 24);
    selection.writeBigUInt64BE(BigInt(start + 5), 32);
    r = await worker.request(13, 3, 0, 6, selection);
    assert.equal(r.status, 0);
    assert(r.reveal);
    const extractTarget = Buffer.alloc(80);
    r.reveal.forEach((v, i) => extractTarget.writeBigUInt64BE(BigInt(v), i * 8));
    r = await worker.request(30, 3, 0, 6, extractTarget);
    assert.equal(r.status, 0);
    assert.equal(r.clipboard, 'Hello');
    assert.equal(r.source, extractionBase.source);
    assert.equal(r.steps, extractionBase.steps);
    assert.equal(r.highWater, extractionBase.highWater);
    for (const args of [
        [0, 6, extractTarget.subarray(0, 79)],
        [0, 5, extractTarget],
        [1, 6, extractTarget],
    ]) {
        const refused = await worker.request(30, 3, ...args);
        assert.notEqual(refused.status, 0);
        assert.equal(refused.clipboard, null);
        assert.equal(refused.source, extractionBase.source);
        assert.equal(refused.highWater, extractionBase.highWater);
    }
    const bad = storySource(
        '\\style(basic,word-spacing:(max:201%))\n\\document(style:basic)\n',
        'Body',
    );
    r = await worker.request(2, 3, 7, 6, encodeChanges([{ from: 0, to: r.units, text: bad }]), 1);
    assert(r.committed);
    assert.equal(r.projection, bad);
    const retained = r.source;
    // The document style's value out of range is left out with its option, listed at the value.
    r = await worker.request(6, 3, 0, 7);
    assert.equal(r.documentOutcome, 0);
    assert.equal(r.renderStatus, 0);
    assert(r.html.length > 0);
    assert.deepEqual(
        r.problems.map((p) => [p.code, bad.slice(p.from, p.to)]),
        [[3035, '201%']],
    );
    // With what the option takes, as `litryn compile` says it.
    assert.match((await askedOf(worker, 3, r))[0].note, /^`max` in `word-spacing` takes /);
    assert.equal(r.source, retained);
    const steps = r.steps;
    r = await worker.request(6, 3, 0, 7);
    assert.equal(r.steps, steps);
    assert.equal(r.source, retained);
    r = await worker.request(4, 3, 8, 7);
    assert.equal(r.source, configured);
    r = await worker.request(6, 3, 0, 8);
    assert.equal(r.renderStatus, 0);
    assert(r.html.length > 0);
    // A tag of any length: 454 bytes, past every bound it once had.
    const tag = ['da', 'x', ...Array(50).fill('abcdefgh')].join('-');
    const language = Buffer.concat([Buffer.alloc(8), Buffer.from(tag)]);
    r = await worker.request(17, 3, 9, 8, language);
    assert.equal(r.status, 0);
    assert(r.committed);
    const declared = r.source;
    const languageSteps = r.steps;
    r = await worker.request(17, 3, 9, 8, language);
    assert(r.replayed);
    assert.equal(r.source, declared);
    assert.equal(r.steps, languageSteps);
    r = await worker.request(15, 3, 0, 9);
    assert.equal(r.composition.language.text, tag);
    assert(r.composition.language.revealable);
    assert.equal(
        r.projection.slice(r.composition.language.from, r.composition.language.to),
        `"${tag}"`,
    );
    r = await worker.request(17, 3, 10, 9, language);
    assert.equal(r.status, 0);
    assert(!r.committed);
    assert.equal(r.revision, '9');
    // COMPOSITION_RECORD: the fields' count, then (field, value) pairs: align justify,
    // protrusion on; no fields remove the record.
    const preset = Buffer.alloc(40);
    preset.writeBigUInt64BE(2n);
    [
        [COMPOSITION_FIELD.align, 1n],
        [COMPOSITION_FIELD.protrusion, 1n],
    ].forEach(([field, value], i) => {
        preset.writeBigUInt64BE(BigInt(field), 8 + 16 * i);
        preset.writeBigUInt64BE(value, 16 + 16 * i);
    });
    r = await worker.request(18, 3, 11, 9, preset);
    assert.equal(r.status, 0);
    assert(r.committed);
    const optical = r.source;
    assert.equal(r.steps, languageSteps + 1);
    r = await worker.request(18, 3, 11, 9, preset);
    assert(r.replayed);
    assert.equal(r.source, optical);
    // The same sequence with one field's value changed is a changed duplicate: refused.
    const changedRecord = Buffer.from(preset);
    changedRecord.writeBigUInt64BE(0n, 32);
    r = await worker.request(18, 3, 11, 9, changedRecord);
    assert.notEqual(r.status, 0);
    assert.equal(r.source, optical);
    r = await worker.request(18, 3, 12, 10, preset);
    assert.equal(r.status, 0);
    assert(!r.committed);
    assert.equal(r.revision, '10');
    r = await worker.request(18, 3, 13, 10, Buffer.alloc(8));
    assert.equal(r.status, 0);
    assert(r.committed);
    assert(!r.projection.includes('protrusion:')); // the reset removes the style's composition options
    assert(r.projection.includes(`language: "${tag}"`));
    r = await worker.request(4, 3, 14, 11);
    assert.equal(r.source, optical);
    r = await worker.request(6, 3, 0, 12);
    assert.equal(r.renderStatus, 0);
    assert(r.usage.lineDetails.length > 0 && r.usage.lineDetails.length <= 16);
    assert.equal(r.usage.cpuUs.length, 10);
    assert(r.usage.shaperCalls > 0);
    // letter-spacing.min in hundredths of a percent, a two's-complement word: -5.01% is below its
    // range, so it is refused and nothing is written.
    const limits = Buffer.alloc(16);
    limits.writeBigUInt64BE(BigInt(COMPOSITION_FIELD['letter-spacing.min']));
    limits.writeBigUInt64BE(BigInt.asUintN(64, -501n), 8);
    r = await worker.request(16, 3, 15, 12, limits);
    assert.notEqual(r.status, 0);
    assert.equal(r.source, optical);
    assert.equal(r.revision, '12');

    const publication = String.raw`\style(basic,align:justify)
\document(style:basic)
\page(page,width:8in,height:10in){
  \frame(f,x:1in / 3,y:1in,width:3in,height:2in)
  \frame(g,x:1in,y:3in,width:3in,height:2in)
}
\story(a,through:f){Alpha}
\story(b,through:[g]){\block(composer:line){Beta}}
`;
    r = await worker.request(1, 4, 16, 12, Buffer.from(publication));
    assert.equal(r.status, 0);
    assert(!r.trusted);
    const select = (story, sections = false) => {
        const bytes = Buffer.alloc(8 + Buffer.byteLength(story));
        bytes.writeBigUInt64BE(sections ? 1n : 0n);
        bytes.write(story, 8);
        return bytes;
    };
    r = await worker.request(24, 4, 0, 1);
    assert.equal(r.status, 0);
    assert.equal(r.publishing.outcome, 0);
    assert.equal(r.publishing.stories.length, 2);
    assert.deepEqual(r.publishing.frames[0].lengths[0], {
        numerator: '1',
        denominator: '3',
        negative: false,
    });
    assert.equal(r.highWater, '0');
    assert.equal(r.steps, 0);
    assert(!r.trusted);
    assert.equal(r.source, Buffer.from(publication).toString('base64'));
    assert(r.authorized, 'Nothing in this publication can execute');
    r = await worker.request(8, 4, 1, 1);
    assert.equal(r.status, 0);
    r = await worker.request(23, 4, 0, 1, select('a'));
    assert.equal(r.status, 0);
    assert.equal(r.renderStatus, 0);
    assert(r.html.includes('"id":"61"'));
    const firstPublication = r.publication;
    r = await worker.request(23, 4, 0, 1, select('b', true));
    assert.equal(r.status, 0);
    assert.equal(r.renderStatus, 0);
    assert(r.sections.length);
    assert.notEqual(r.publication, firstPublication);
    assert.equal(r.steps, 0);
    assert.equal(r.revision, '1');
    assert.equal(r.highWater, '1');
    assert.equal(r.source, Buffer.from(publication).toString('base64'));
    for (const payload of [select(''), select('a\0other'), Buffer.alloc(7)]) {
        r = await worker.request(23, 4, 0, 1, payload);
        assert.notEqual(r.status, 0);
        assert.equal(r.html, '');
        assert.equal(r.revision, '1');
        assert.equal(r.steps, 0);
    }
    r = await worker.request(23, 4, 0, 2, select('a'));
    assert.notEqual(r.status, 0);
    // An id is read whole however long: one no story has is missing, as a short one is.
    for (const missing of ['missing', 'x'.repeat(64), 'x'.repeat(200)]) {
        r = await worker.request(23, 4, 0, 1, select(missing));
        assert.notEqual(r.renderStatus, 0);
        assert.equal(r.html, '');
    }
    r = await worker.request(23, 4, 0, 1, select('a'));
    assert.equal(r.status, 0);
    assert.equal(r.renderStatus, 0);
    assert(r.html.length);
    // Canonical facts require the exact adopted complete scene, not selected-story paint.
    const factsPayload = (publication) => {
        const b = Buffer.alloc(8);
        b.writeBigUInt64BE(BigInt(publication));
        return b;
    };
    let q = await worker.request(44, 4, 0, 1, factsPayload(r.publication));
    assert.notEqual(q.status, 0);
    assert.equal(q.facts, null);
    const complete = await worker.request(19, 4, 0, 1);
    assert.equal(complete.renderStatus, 0);
    assert(complete.sections.length);
    q = await worker.request(44, 4, 0, 1, factsPayload(complete.publication));
    assert.equal(q.status, 0);
    assert.equal(q.publication, complete.publication);
    assert.equal(q.source, complete.source);
    assert.equal(q.highWater, complete.highWater);
    assert.equal(q.steps, complete.steps);
    const facts = Buffer.from(q.facts, 'base64');
    assert.equal(facts.subarray(0, 8).toString('hex'), '4c5446314c450000');
    assert.equal(facts.readBigUInt64LE(8), 1n);
    assert.equal(facts.readBigUInt64LE(16), 2n);
    assert.equal(facts.readBigUInt64LE(24), 2n);
    for (const [sequence, revision, payload, count] of [
        [0, 2, factsPayload(complete.publication), 0],
        [1, 1, factsPayload(complete.publication), 0],
        [0, 1, Buffer.alloc(7), 0],
        [0, 1, Buffer.alloc(9), 0],
        [0, 1, factsPayload(complete.publication), 1],
        [0, 1, factsPayload(BigInt(complete.publication) + 1n), 0],
    ]) {
        q = await worker.request(44, 4, sequence, revision, payload, count);
        assert.notEqual(q.status, 0);
        assert.equal(q.facts, null);
        assert.equal(q.source, complete.source);
        assert.equal(q.highWater, complete.highWater);
        assert.equal(q.steps, 0);
    }
    // Actual native preflight/proofs use the same adopted complete scene without a new edit. Each
    // export's last word is 1 to write a document with problems, 0 to refuse it.
    const words = (...values) => {
        const b = Buffer.alloc(values.length * 8);
        values.forEach((value, i) => b.writeBigUInt64BE(BigInt(value), i * 8));
        return b;
    };
    const pdfPayload = (pub, problems = 0) => words(pub, problems);
    const svgPayload = (pub, page, problems = 0) => words(pub, page, problems);
    q = await worker.request(45, 4, 0, 1, factsPayload(complete.publication));
    assert.equal(q.status, 0);
    assert.deepEqual(q.preflight, { pages: 1, blocked: 0, flags: [0, 0] });
    const proofBytes = [];
    for (const op of [46, 47]) {
        const payload =
            op === 46 ? pdfPayload(complete.publication) : svgPayload(complete.publication, 0);
        q = await worker.request(op, 4, 0, 1, payload);
        assert.equal(q.status, 0);
        assert.equal(q.publication, complete.publication);
        const bytes = Buffer.from(q.proof, 'base64');
        assert.equal(bytes.subarray(0, 8).toString(), op === 46 ? '%PDF-1.7' : '<svg xml');
        proofBytes.push(bytes);
        assert.equal(q.source, complete.source);
        assert.equal(q.steps, 0);
        assert.equal(q.highWater, complete.highWater);
        assert(!q.committed);
        assert.equal(q.html, '');
        for (const [seq, rev, p, count] of [
            [1, 1, payload, 0],
            [0, 2, payload, 0],
            [0, 1, payload, 1],
            [0, 1, payload.subarray(0, -1), 0],
            [0, 1, Buffer.concat([payload, Buffer.alloc(1)]), 0],
            // A request without the last word is refused, as is a last word other than 0 or 1.
            [0, 1, payload.subarray(0, -8), 0],
            [0, 1, Buffer.concat([payload.subarray(0, -8), words(2)]), 0],
        ]) {
            q = await worker.request(op, 4, seq, rev, p, count);
            assert.notEqual(q.status, 0);
            assert.equal(q.proof, null);
            assert.equal(q.source, complete.source);
            assert.equal(q.steps, 0);
            assert.equal(q.highWater, complete.highWater);
        }
    }
    q = await worker.request(47, 4, 0, 1, svgPayload(complete.publication, 1));
    assert.notEqual(q.status, 0);
    assert.equal(q.proof, null);
    // Asked to write a document with problems, one with none is written byte for byte as always.
    for (const [index, op] of [46, 47].entries()) {
        q = await worker.request(
            op,
            4,
            0,
            1,
            op === 46
                ? pdfPayload(complete.publication, 1)
                : svgPayload(complete.publication, 0, 1),
        );
        assert.equal(q.status, 0);
        assert.deepEqual(Buffer.from(q.proof, 'base64'), proofBytes[index]);
    }
    const cold = await worker.request(6, 4, 0, 1);
    assert.equal(cold.renderStatus, 0);
    q = await worker.request(44, 4, 0, 1, factsPayload(cold.publication));
    assert.equal(q.status, 0);
    assert.equal(q.facts, facts.toString('base64'));
    q = await worker.request(44, 4, 0, 1, factsPayload(complete.publication));
    assert.notEqual(q.status, 0);
    assert.equal(q.facts, null);
    for (const [index, op] of [46, 47].entries()) {
        q = await worker.request(
            op,
            4,
            0,
            1,
            op === 46 ? pdfPayload(cold.publication) : svgPayload(cold.publication, 0),
        );
        assert.equal(q.status, 0);
        assert.deepEqual(Buffer.from(q.proof, 'base64'), proofBytes[index]);
        q = await worker.request(
            op,
            4,
            0,
            1,
            op === 46 ? pdfPayload(complete.publication) : svgPayload(complete.publication, 0),
        );
        assert.notEqual(q.status, 0);
        assert.equal(q.proof, null);
    }
    r = await worker.request(23, 4, 0, 1, select('a'));
    assert.equal(r.renderStatus, 0);
    // A mutation after selection commits once; a fresh graph is associated with its revision.
    const alpha = publication.indexOf('Alpha');
    r = await worker.request(2, 4, 2, 1, encodeChanges([{ from: alpha, to: alpha, text: 'X' }]), 1);
    assert(r.committed);
    r = await worker.request(23, 4, 0, 1, select('a'));
    assert.notEqual(r.status, 0);
    r = await worker.request(24, 4, 0, 2);
    assert.equal(r.status, 0);
    assert.equal(r.revision, '2');
    assert.equal(r.steps, 1);
    r = await worker.request(23, 4, 0, 2, select('a'));
    assert.equal(r.renderStatus, 0);
    assert(r.html.length);
    assert.equal(r.steps, 1);
    r = await worker.request(4, 4, 3, 2);
    assert(r.committed);
    assert.equal(r.source, Buffer.from(publication).toString('base64'));
    r = await worker.request(23, 4, 0, 3, select('a'));
    assert.equal(r.renderStatus, 0);
    assert(r.html.length);
    // Independently specified story composition payload: the story's name, then the
    // composition field (19, the composer), inherit and the value word, u64 each.
    const storyComposition = (story, field, inherit, value) => {
        const b = Buffer.alloc(24);
        b.writeBigUInt64BE(BigInt(field), 0);
        b.writeBigUInt64BE(BigInt(inherit), 8);
        b.writeBigUInt64BE(BigInt(value), 16);
        return Buffer.concat([object(story), b]);
    };
    const composer = storyComposition('a', 19, 0, 1);
    // A name whose length runs past the payload.
    const overrun = Buffer.from(composer);
    overrun.writeBigUInt64BE(BigInt(composer.length));
    const badComposer = [
        Buffer.alloc(0),
        composer.subarray(0, composer.length - 1),
        Buffer.concat([composer, Buffer.alloc(1)]),
        overrun,
        storyComposition('a', 99, 0, 1),
        storyComposition('a', 19, 2, 0),
        storyComposition('a', 19, 1, 1),
    ];
    for (const payload of badComposer) {
        r = await worker.request(25, 4, 4, 3, payload);
        assert.notEqual(r.status, 0);
        assert(!r.committed);
        assert.equal(r.source, Buffer.from(publication).toString('base64'));
        assert.equal(r.revision, '3');
    }
    r = await worker.request(25, 4, 4, 3, composer, 1);
    assert.notEqual(r.status, 0);
    assert(!r.committed);
    r = await worker.request(25, 4, 4, 3, composer);
    assert.equal(r.status, 0);
    assert(r.committed);
    assert.equal(r.revision, '4');
    const composed = Buffer.from(
        publication.replace(
            '\\story(a,through:f){Alpha}',
            '\\story(a,through:f){\\block(composer: line){Alpha}}',
        ),
    ).toString('base64');
    assert.equal(r.source, composed);
    assert.equal(r.steps, 1);
    r = await worker.request(25, 4, 4, 3, composer);
    assert(r.replayed);
    assert.equal(r.source, composed);
    assert.equal(r.revision, '4');
    const different = storyComposition('a', 19, 0, 0);
    r = await worker.request(25, 4, 4, 3, different);
    assert.notEqual(r.status, 0);
    assert.equal(r.source, composed);
    r = await worker.request(4, 4, 5, 4);
    assert(r.committed);
    assert.equal(r.source, Buffer.from(publication).toString('base64'));
    // Literal frame payloads independently exercise the native decoder; no host encoder.
    r = await worker.request(1, 5, 6, 5, Buffer.from(publication));
    assert.equal(r.status, 0);
    assert(!r.trusted);
    const lengths = (values) => {
        const b = Buffer.alloc(24 * values.length);
        values.forEach((n, i) => {
            b.writeBigUInt64BE(BigInt(n), 24 * i);
            b.writeBigUInt64BE(1n, 24 * i + 8);
        });
        return b;
    };
    // x and width, typed in inches (the unit in bits 8 to 15).
    const mask = Buffer.from([0, 0, 0, 0, 0, 0, 1, 5]);
    const geometry = Buffer.concat([object('f'), mask, lengths([2, 0, 4, 0, 0, 0, 0, 0, 0])]);
    const malformedGeometry = [
        geometry.subarray(0, geometry.length - 1),
        Buffer.concat([geometry, Buffer.alloc(1)]),
    ];
    for (const [offset, value] of [
        [16, 0],
        [16, 0x200], // A field past the nine.
        [16, 0x605], // A unit past the five.
        [32, 0],
        [40, 2], // A sign that is neither 0 nor 1.
        [48, 1], // y, which the mask leaves out.
    ]) {
        const b = Buffer.from(geometry);
        b.writeBigUInt64BE(BigInt(value), offset);
        malformedGeometry.push(b);
    }
    const padded = Buffer.from(geometry);
    padded[11] = 97; // The name's padding is zeros.
    malformedGeometry.push(padded);
    for (const bytes of malformedGeometry) {
        r = await worker.request(26, 5, 1, 1, bytes);
        assert.notEqual(r.status, 0);
        assert.equal(r.highWater, '0');
        assert.equal(r.revision, '1');
        assert.equal(r.projection, publication);
    }
    r = await worker.request(26, 5, 1, 1, geometry);
    assert.equal(r.status, 0);
    assert(r.committed);
    assert.equal(r.steps, 1);
    assert(!r.trusted);
    // No gutter at all is written: a frame that says none has one.
    const moved = publication
        .replace('x:1in / 3', 'x:2in')
        .replace('width:3in,height:2in', 'width:4in,height:2in,gutter:0in');
    assert.equal(r.projection, moved);
    r = await worker.request(26, 5, 1, 1, geometry);
    assert(r.replayed);
    assert.equal(r.revision, '2');
    const differentGeometry = Buffer.from(geometry);
    differentGeometry.writeBigUInt64BE(3n, 24);
    r = await worker.request(26, 5, 1, 1, differentGeometry);
    assert.notEqual(r.status, 0);
    assert.equal(r.projection, moved);
    r = await worker.request(4, 5, 2, 2);
    assert(r.committed);
    assert.equal(r.projection, publication);
    const tail = Buffer.alloc(8);
    tail.writeBigUInt64BE(1n);
    const create = Buffer.concat([
        object('h'),
        object('page'),
        object('a'),
        object('f'),
        lengths([1, 4, 3, 2, 0, 0, 0, 0, 0]),
        tail,
    ]);
    // No gap in the operation table accepts a frame payload or spends a sequence.
    const held = r.source;
    const known = new Set(Object.values(OP));
    for (let code = 1; code < Math.max(...known); ++code) {
        if (known.has(code)) continue;
        const refused = await worker.request(code, 5, 3, 3, create);
        assert.notEqual(refused.status, 0);
        assert.equal(refused.highWater, '2');
        assert.equal(refused.source, held);
    }
    r = await worker.request(28, 5, 3, 3, create.subarray(0, create.length - 1));
    assert.notEqual(r.status, 0);
    assert.equal(r.highWater, '2');
    r = await worker.request(28, 5, 3, 3, create);
    assert.equal(r.status, 0);
    assert(r.committed);
    assert.equal(r.steps, 1);
    const created = r.source;
    r = await worker.request(28, 5, 3, 3, create);
    assert(r.replayed);
    assert.equal(r.source, created);
    r = await worker.request(24, 5, 0, 4);
    assert.equal(r.publishing.frames.length, 3);
    assert.equal(r.publishing.frames[0].next, 2);
    const order = Buffer.concat([object('a'), object('h'), object('f')]);
    r = await worker.request(27, 5, 4, 4, order, 1);
    assert.notEqual(r.status, 0);
    assert.equal(r.highWater, '3');
    r = await worker.request(27, 5, 4, 4, order, 2);
    assert.equal(r.status, 0);
    assert(r.committed);
    assert.equal(r.steps, 2);
    const threaded = r.source;
    r = await worker.request(24, 5, 0, 5);
    assert.equal(r.publishing.stories[0].firstFrame, 2);
    assert.equal(r.publishing.frames[2].next, 0);
    // Deleting the created frame removes its declaration, its line and its list entry.
    const deleted = publication;
    r = await worker.request(77, 5, 5, 5, treeDelete('h'), 1);
    assert.equal(r.status, 0);
    assert(r.committed);
    assert.equal(r.projection, deleted);
    assert.equal(r.steps, 3);
    r = await worker.request(77, 5, 5, 5, treeDelete('h'), 1);
    assert(r.replayed);
    assert.equal(r.projection, deleted);
    r = await worker.request(4, 5, 6, 6);
    assert.equal(r.source, threaded);
    r = await worker.request(5, 5, 7, 7);
    assert.equal(r.projection, deleted);
    r = await worker.request(77, 5, 8, 8, treeDelete('missing'), 1);
    assert.notEqual(r.status, 0);
    assert(!r.committed);
    assert.equal(r.projection, deleted);
    assert.equal(r.revision, '8');
    // Independent fixed-ID style operation; no generated encoder/constants.
    const styledSource = publication.replace('\\page(', '\\style(body,font-size:18pt)\n\\page(');
    r = await worker.request(1, 6, 9, 8, Buffer.from(styledSource));
    assert.equal(r.status, 0);
    assert(!r.trusted);
    const stylePayload = Buffer.concat([object('a'), object('body')]);
    for (const bad of [
        stylePayload.subarray(0, stylePayload.length - 1),
        Buffer.concat([stylePayload, Buffer.from([0])]),
        Buffer.concat([object('a'), object('body').subarray(0, 12)]),
    ]) {
        r = await worker.request(31, 6, 1, 1, bad);
        assert.notEqual(r.status, 0);
        assert.equal(r.highWater, '0');
        assert.equal(r.steps, 0);
    }
    r = await worker.request(31, 6, 1, 1, stylePayload);
    assert.equal(r.status, 0);
    assert(r.committed);
    assert.equal(r.steps, 1);
    const styled = r.source;
    assert.equal(
        r.projection,
        styledSource.replace(
            '\\story(a,through:f){Alpha}',
            '\\story(a,text-style:body,through:f){Alpha}',
        ),
    );
    r = await worker.request(31, 6, 1, 1, stylePayload);
    assert(r.replayed);
    assert.equal(r.source, styled);
    assert.equal(r.steps, 1);
    const reset = Buffer.concat([object('a'), object('')]);
    r = await worker.request(31, 6, 1, 1, reset);
    assert.notEqual(r.status, 0);
    assert.equal(r.source, styled);
    r = await worker.request(24, 6, 0, 2);
    // The document's style `basic` and its own options (`#document`, last) are styles too;
    // this checks the named one.
    assert.equal(r.publishing.styles.at(-1).id, '#document');
    assert.deepEqual(
        r.publishing.styles.filter((style) => style.id !== 'basic' && style.id !== '#document'),
        [
            {
                id: 'body',
                base: null,
                nameReferences: 1,
                declaration: {
                    start: Buffer.from(styled, 'base64').indexOf('\\style(body,font-size:18pt)'),
                    length: Buffer.byteLength('\\style(body,font-size:18pt)'),
                },
                paragraph: {
                    specified: 0,
                    lengths: Array(3).fill({ numerator: '0', denominator: '1', negative: false }),
                    breakBefore: 'none',
                    keepWithNext: 0,
                    orphans: 0,
                    widows: 0,
                },
                for: null,
                box: [],
                // What it writes, by its value's bytes in the source.
                written: {
                    'font-size': {
                        start: Buffer.from(styled, 'base64').indexOf('18pt'),
                        length: 4,
                    },
                },
            },
        ],
    );
    assert.equal(r.publishing.stories[0].style, 1); // after the document style
    r = await worker.request(31, 6, 2, 2, stylePayload);
    assert.equal(r.status, 0);
    assert(!r.committed);
    assert.equal(r.revision, '2');
    assert.equal(r.steps, 1);
    r = await worker.request(31, 6, 3, 2, reset);
    assert.equal(r.status, 0);
    assert(r.committed);
    assert.equal(r.steps, 2);
    assert.equal(r.projection, styledSource); // None removes the wrapper it no longer needs.
    r = await worker.request(4, 6, 4, 3);
    assert.equal(r.source, styled);
    r = await worker.request(4, 6, 5, 4);
    assert.equal(r.source, Buffer.from(styledSource).toString('base64'));
    // Actual native range -> exact Style wrapper, no browser source offsets in mutation.
    r = await worker.request(8, 6, 6, 5);
    assert.equal(r.status, 0);
    r = await worker.request(23, 6, 0, 5, select('a'));
    assert.equal(r.renderStatus, 0);
    const bookmark = Buffer.alloc(120),
        where = styledSource.indexOf('Alpha');
    bookmark.writeBigUInt64BE(BigInt(where), 24);
    bookmark.writeBigUInt64BE(BigInt(where + 5), 32);
    r = await worker.request(13, 6, 0, 5, bookmark);
    assert.equal(r.status, 0);
    assert(r.reveal);
    const nativeTarget = Buffer.alloc(80);
    r.reveal.forEach((v, i) => nativeTarget.writeBigUInt64BE(BigInt(v), 8 * i));
    const nativeStyle = Buffer.concat([nativeTarget, object('body')]);
    for (const bad of [
        nativeStyle.subarray(0, nativeStyle.length - 1),
        Buffer.concat([nativeStyle, Buffer.from([0])]),
        Buffer.concat([nativeTarget, object('')]),
    ]) {
        const denied = await worker.request(32, 6, 7, 5, bad);
        assert.notEqual(denied.status, 0);
        assert.equal(denied.highWater, '6');
        assert.equal(denied.steps, 2);
    }
    r = await worker.request(32, 6, 7, 5, nativeStyle);
    assert.equal(r.status, 0);
    assert(r.committed);
    const ranged = r.source;
    assert.equal(r.projection, styledSource.replace('Alpha', String.raw`\format(body){Alpha}`));
    assert.equal(r.cursor, 1);
    r = await worker.request(32, 6, 7, 5, nativeStyle);
    assert(r.replayed);
    assert.equal(r.source, ranged);
    assert.equal(r.cursor, 1);
    const changedStyle = Buffer.concat([nativeTarget, object('missing')]);
    r = await worker.request(32, 6, 7, 5, changedStyle);
    assert.notEqual(r.status, 0);
    assert.equal(r.source, ranged);
    r = await worker.request(32, 6, 8, 6, nativeStyle);
    assert.notEqual(r.status, 0);
    assert.equal(r.source, ranged);
    assert.equal(r.cursor, 1);
    r = await worker.request(4, 6, 9, 6);
    assert.equal(r.status, 0);
    assert.equal(r.source, Buffer.from(styledSource).toString('base64'));

    // A distinct operation uses the same opaque native target bytes but expands
    // neither a partial paragraph nor its mutation permission.
    r = await worker.request(23, 6, 0, 7, select('a'));
    assert.equal(r.renderStatus, 0);
    r = await worker.request(13, 6, 0, 7, bookmark);
    assert.equal(r.status, 0);
    const paragraphTarget = Buffer.alloc(80);
    r.reveal.forEach((v, i) => paragraphTarget.writeBigUInt64BE(BigInt(v), 8 * i));
    const paragraphStyle = Buffer.concat([paragraphTarget, object('body')]);
    for (const bad of [
        paragraphStyle.subarray(0, paragraphStyle.length - 1),
        Buffer.concat([paragraphStyle, Buffer.from([0])]),
        Buffer.concat([paragraphTarget, object('')]),
    ]) {
        const denied = await worker.request(33, 6, 10, 7, bad);
        assert.notEqual(denied.status, 0);
        assert.equal(denied.highWater, '9');
        assert.equal(denied.cursor, 0);
    }
    r = await worker.request(33, 6, 10, 7, paragraphStyle);
    assert.equal(r.status, 0);
    assert(r.committed);
    assert.equal(r.cursor, 1);
    const paragraphed = r.source;
    assert.equal(r.projection, styledSource.replace('Alpha', String.raw`\block(body){Alpha}`));
    r = await worker.request(33, 6, 10, 7, paragraphStyle);
    assert(r.replayed);
    assert.equal(r.source, paragraphed);
    assert.equal(r.cursor, 1);
    r = await worker.request(32, 6, 10, 7, paragraphStyle);
    assert.notEqual(r.status, 0);
    assert.equal(r.source, paragraphed);
    r = await worker.request(33, 6, 11, 8, paragraphStyle);
    assert.notEqual(r.status, 0);
    assert.equal(r.source, paragraphed);
    r = await worker.request(4, 6, 12, 8);
    assert.equal(r.status, 0);
    assert.equal(r.source, Buffer.from(styledSource).toString('base64'));
    {
        // Independently spelled operation34: the style's name (16 bytes here) then
        // field/inherit/choice/numerator/denominator.
        r = await worker.request(1, 7, 13, 9, Buffer.from(styledSource));
        assert.equal(r.status, 0);
        const declaration = Buffer.concat([object('body'), Buffer.alloc(40)]);
        declaration.writeBigUInt64BE(1n, 40);
        declaration.writeBigUInt64BE(4n, 48);
        // Typed in inches: the unit in the choice word's bits 8 to 15.
        declaration.writeBigUInt64BE(0x100n, 32);
        for (const [at, value] of [
            [16, 5n],
            [24, 2n],
            [32, 1n],
            [32, 0x600n],
            [24, 1n],
        ]) {
            const bad = Buffer.from(declaration);
            bad.writeBigUInt64BE(value, at);
            r = await worker.request(34, 7, 1, 1, bad);
            assert.notEqual(r.status, 0);
            assert.equal(r.highWater, '0');
            assert.equal(r.steps, 0);
        }
        for (const bad of [
            declaration.subarray(0, declaration.length - 1),
            Buffer.concat([declaration, Buffer.from([0])]),
        ]) {
            r = await worker.request(34, 7, 1, 1, bad);
            assert.notEqual(r.status, 0);
            assert.equal(r.highWater, '0');
        }
        r = await worker.request(34, 7, 1, 1, declaration);
        assert.equal(r.status, 0);
        assert(r.committed);
        assert(!r.trusted);
        const declared = r.source;
        assert.equal(
            r.projection,
            styledSource.replace('\\style(body,', '\\style(body,leading:0.25in,'),
        );
        r = await worker.request(34, 7, 1, 1, declaration);
        assert(r.replayed);
        assert.equal(r.source, declared);
        assert.equal(r.steps, 1);
        const changed = Buffer.from(declaration);
        changed.writeBigUInt64BE(2n, 40);
        r = await worker.request(34, 7, 1, 1, changed);
        assert.notEqual(r.status, 0);
        assert.equal(r.source, declared);
        r = await worker.request(24, 7, 0, 2);
        assert.equal(r.publishing.styles.find((s) => s.id === 'body').paragraph.specified, 1);
        assert.deepEqual(r.publishing.styles.find((s) => s.id === 'body').paragraph.lengths[0], {
            numerator: '1',
            denominator: '4',
            negative: false,
        });
        r = await worker.request(34, 7, 2, 2, declaration);
        assert.equal(r.status, 0);
        assert(!r.committed);
        assert.equal(r.steps, 1);
        const inherit = Buffer.from(declaration);
        inherit.writeBigUInt64BE(1n, 24);
        inherit.writeBigUInt64BE(0n, 32);
        inherit.writeBigUInt64BE(0n, 40);
        inherit.writeBigUInt64BE(1n, 48);
        r = await worker.request(34, 7, 3, 2, inherit);
        assert.equal(r.status, 0);
        assert(r.committed);
        assert.equal(r.steps, 2);
        assert.equal(r.projection, styledSource); // A reset removes the binding and its comma.
        r = await worker.request(4, 7, 4, 3);
        assert.equal(r.source, declared);
        r = await worker.request(4, 7, 5, 4);
        assert.equal(r.source, Buffer.from(styledSource).toString('base64'));
        console.log(
            'PASS declaration literal wire: exact local set/reset, independent flags/size checks, query, untrusted edit, no-op, replay and Undo',
        );
    }
    {
        const original = styledSource.replace(
            '\\story(a,through:f){Alpha}',
            '\\story(a,through:f){\\block(body){Alpha}}',
        );
        r = await worker.request(1, 8, 6, 5, Buffer.from(original));
        assert.equal(r.status, 0);
        const property = (field, inherit, flag, numerator = 0n, denominator = 1n, text = '') => {
            const b = Buffer.alloc(40);
            [field, inherit, flag, numerator, denominator].forEach((v, i) =>
                b.writeBigUInt64BE(BigInt(v), i * 8),
            );
            return Buffer.concat([object('body'), b, Buffer.from(text)]);
        };
        for (const bad of [
            property(8, 0, 0),
            property(0, 1, 0, 0n, 1n, 'bad'),
            property(0, 0, 1, 0n, 1n, 'Tinos'),
            property(3, 0, 1, 1n),
            property(2, 0, 0),
            property(1, 0, 0, 1n, 4n, 'bad'),
        ]) {
            r = await worker.request(35, 8, 1, 1, bad);
            assert.notEqual(r.status, 0);
            assert.equal(r.highWater, '0');
            assert.equal(r.steps, 0);
        }
        let sequence = 0;
        r = await worker.request(8, 8, ++sequence, 1);
        assert.equal(r.status, 0);
        for (const [field, payload] of [
            [0, property(0, 0, 0, 0n, 1n, 'Tinos')],
            [1, property(1, 0, 0, 1n, 3n)],
            [2, property(2, 0, 0, 0n, 1n, 'en')],
            [3, property(3, 0, 1)],
            [4, property(4, 0, 1)],
        ]) {
            const before = r;
            const revision = r.revision;
            r = await worker.request(35, 8, ++sequence, revision, payload);
            assert.equal(r.status, 0);
            assert(r.committed);
            const after = r;
            r = await worker.request(35, 8, sequence, revision, payload);
            assert(r.replayed);
            assert.equal(r.source, after.source);
            r = await worker.request(35, 8, ++sequence, r.revision, payload);
            assert.equal(r.status, 0);
            assert(!r.committed);
            r = await worker.request(23, 8, 0, r.revision, select('a'));
            assert.equal(r.renderStatus, 0, 'actual property consumer ' + field);
            r = await worker.request(35, 8, ++sequence, r.revision, property(field, 1, 0));
            assert.equal(r.status, 0);
            assert(r.committed);
            r = await worker.request(23, 8, 0, r.revision, select('a'));
            assert.equal(r.renderStatus, 0, 'inherited property consumer ' + field);
            r = await worker.request(4, 8, ++sequence, r.revision);
            assert.equal(r.source, after.source);
            r = await worker.request(4, 8, ++sequence, r.revision);
            assert.equal(r.source, before.source);
            assert.equal(r.cursor, before.cursor);
        }
        console.log(
            'PASS literal text declaration wire: all five native consumers, reset, exact replay/no-op/Undo and closed payload checks',
        );
    }
    {
        const original = styledSource.replace(
            '\\story(a,through:f){Alpha}',
            '\\story(a,through:f){\\block(body){Alpha}}',
        );
        r = await worker.request(1, 9, BigInt(r.highWater) + 1n, r.revision, Buffer.from(original));
        assert.equal(r.status, 0);
        // Operation36 is independently specified: the style's name, then field/inherit/value.
        const setting = (field, inherit, value) => {
            const b = Buffer.alloc(24);
            // A value is signed, two's complement (letter-spacing min is negative).
            [field, inherit, value].forEach((v, i) =>
                b.writeBigUInt64BE(BigInt.asUintN(64, BigInt(v)), i * 8),
            );
            return Buffer.concat([object('body'), b]);
        };
        for (const bad of [
            setting(21, 0, 0),
            setting(1, 2, 0),
            setting(1, 1, 1),
            setting(3, 0, 2000001),
            setting(11, 0, -2000001),
            setting(1, 0, 0).subarray(0, 39),
            Buffer.concat([setting(1, 0, 0), Buffer.from([0])]),
        ]) {
            r = await worker.request(36, 9, 1, 1, bad);
            assert.notEqual(r.status, 0);
            assert.equal(r.highWater, '0');
            assert.equal(r.steps, 0);
        }
        let sequence = 0;
        r = await worker.request(8, 9, ++sequence, 1);
        assert.equal(r.status, 0);
        // Fields by the protocol's composition order; desired word spacing between its defaults.
        for (const [field, value] of [
            [17, 500],
            [16, 1000],
            [1, 0],
            [3, 80],
            [4, 90],
            [5, 120],
            [7, 996000],
            [9, 1003000],
            [11, -30],
            [13, 20],
            [14, 1],
        ]) {
            const before = r,
                revision = r.revision,
                payload = setting(field, 0, value);
            r = await worker.request(36, 9, ++sequence, revision, payload);
            assert.equal(r.status, 0);
            assert(r.committed);
            const after = r;
            r = await worker.request(36, 9, sequence, revision, payload);
            assert(r.replayed);
            assert.equal(r.source, after.source);
            r = await worker.request(36, 9, sequence, revision, setting(field, 0, value + 1));
            assert.notEqual(r.status, 0);
            assert.equal(r.source, after.source);
            r = await worker.request(36, 9, ++sequence, r.revision, payload);
            assert.equal(r.status, 0);
            assert(!r.committed);
            r = await worker.request(23, 9, 0, r.revision, select('a'));
            assert.equal(r.renderStatus, 0, 'native composition consumer ' + field);
            r = await worker.request(36, 9, ++sequence, r.revision, setting(field, 1, 0));
            assert.equal(r.status, 0);
            assert(r.committed);
            r = await worker.request(23, 9, 0, r.revision, select('a'));
            assert.equal(r.renderStatus, 0, 'inherited composition consumer ' + field);
            r = await worker.request(4, 9, ++sequence, r.revision);
            assert.equal(r.source, after.source);
            r = await worker.request(4, 9, ++sequence, r.revision);
            assert.equal(r.source, before.source);
            assert.equal(r.cursor, before.cursor);
        }
        // Desired glyph scaling other than 100%, which is not built, and a desired word spacing
        // past the max the style inherits are refused, and the source stays.
        for (const [field, value] of [
            [8, 990000],
            [4, 134],
        ]) {
            const before = r.source;
            r = await worker.request(36, 9, ++sequence, r.revision, setting(field, 0, value));
            assert.notEqual(r.status, 0);
            assert.equal(r.source, before);
        }
        console.log(
            'PASS literal composition declaration wire: native consumers, independent framing, local reset, replay/no-op/Undo',
        );
    }

    {
        const source = await fs.readFile('examples/publishing-paragraphs.litryn', 'utf8');
        r = await worker.request(1, 10, BigInt(r.highWater) + 1n, r.revision, Buffer.from(source));
        assert.equal(r.status, 0);
        r = await worker.request(8, 10, 1, 1);
        assert.equal(r.status, 0);
        let sequence = 1;
        const original = r.source;
        for (const [choice, name] of ['none', 'column', 'frame', 'page'].entries()) {
            const payload = Buffer.concat([object('caption'), Buffer.alloc(40)]);
            payload.writeBigUInt64BE(3n, 16);
            payload.writeBigUInt64BE(BigInt(choice), 32);
            payload.writeBigUInt64BE(1n, 48);
            const revision = r.revision,
                seq = ++sequence;
            r = await worker.request(34, 10, seq, revision, payload);
            assert.equal(r.status, 0);
            assert(r.committed);
            assert.equal(
                r.projection,
                source.replace(
                    '\\style(caption, for: \\caption, ',
                    `\\style(caption, for: \\caption, break-before: ${name}, `,
                ),
            );
            const changed = r.source,
                cursor = r.cursor;
            r = await worker.request(34, 10, seq, revision, payload);
            assert(r.replayed);
            assert.equal(r.source, changed);
            assert.equal(r.cursor, cursor);
            const duplicate = Buffer.from(payload);
            duplicate.writeBigUInt64BE(BigInt((choice + 1) % 4), 32);
            r = await worker.request(34, 10, seq, revision, duplicate);
            assert.notEqual(r.status, 0);
            assert.equal(r.source, changed);
            r = await worker.request(24, 10, 0, r.revision);
            assert.equal(
                r.publishing.styles.find((s) => s.id === 'caption').paragraph.breakBefore,
                name,
            );
            r = await worker.request(23, 10, 0, r.revision, select('story'));
            assert.equal(r.renderStatus, 0);
            assert(r.html.length);
            r = await worker.request(34, 10, ++sequence, r.revision, payload);
            assert.equal(r.status, 0);
            assert(!r.committed);
            assert.equal(r.cursor, cursor);
            r = await worker.request(4, 10, ++sequence, r.revision);
            assert.equal(r.source, original);
            assert.equal(r.cursor, 0);
        }
        for (const [field, name, property, choices, over] of [
            [4, 'keep-with-next', 'keepWithNext', [0, 1, 3, 12], 2 ** 32],
            [5, 'orphans', 'orphans', [0, 2, 8], 9],
            [6, 'widows', 'widows', [0, 2, 8], 9],
        ]) {
            const setting = (inherit, choice) => {
                const b = Buffer.concat([object('caption'), Buffer.alloc(40)]);
                b.writeBigUInt64BE(BigInt(field), 16);
                b.writeBigUInt64BE(BigInt(inherit), 24);
                b.writeBigUInt64BE(BigInt(choice), 32);
                b.writeBigUInt64BE(1n, 48);
                return b;
            };
            for (const bad of [setting(0, over), setting(1, 1), setting(2, 0)]) {
                const before = r;
                r = await worker.request(34, 10, sequence + 1, r.revision, bad);
                assert.notEqual(r.status, 0);
                assert.equal(r.highWater, before.highWater);
                assert.equal(r.source, before.source);
            }
            for (const choice of choices) {
                const payload = setting(0, choice),
                    revision = r.revision,
                    seq = ++sequence,
                    value = choice;
                r = await worker.request(34, 10, seq, revision, payload);
                assert.equal(r.status, 0);
                assert(r.committed);
                assert.equal(
                    r.projection,
                    source.replace(
                        '\\style(caption, for: \\caption, ',
                        `\\style(caption, for: \\caption, ${name}: ${value}, `,
                    ),
                );
                const changed = r.source,
                    cursor = r.cursor;
                r = await worker.request(34, 10, seq, revision, payload);
                assert(r.replayed);
                assert.equal(r.source, changed);
                assert.equal(r.cursor, cursor);
                r = await worker.request(34, 10, seq, revision, setting(0, choice ? 0 : 1));
                assert.notEqual(r.status, 0);
                assert.equal(r.source, changed);
                r = await worker.request(24, 10, 0, r.revision);
                assert.equal(
                    r.publishing.styles.find((s) => s.id === 'caption').paragraph[property],
                    value,
                );
                r = await worker.request(23, 10, 0, r.revision, select('story'));
                assert.equal(r.renderStatus, 0);
                assert(r.html.length);
                r = await worker.request(34, 10, ++sequence, r.revision, payload);
                assert.equal(r.status, 0);
                assert(!r.committed);
                assert.equal(r.cursor, cursor);
                r = await worker.request(34, 10, ++sequence, r.revision, setting(1, 0));
                assert.equal(r.status, 0);
                assert(r.committed);
                assert.equal(r.source, original);
                r = await worker.request(4, 10, ++sequence, r.revision);
                assert.equal(r.source, changed);
                r = await worker.request(4, 10, ++sequence, r.revision);
                assert.equal(r.source, original);
                assert.equal(r.cursor, 0);
            }
        }
        console.log(
            'PASS keep declaration wire: literal admission, native consumers, inherited reset, exact replay/no-op/Undo',
        );
        console.log(
            'PASS paragraph break wire: all current native consumers, source/query/replay/no-op/exact Undo',
        );
    }
    // Operation37: count names, no story ID. Native graph owns permutation validity.
    // A page record is its whole declaration, with its body.
    const firstPage = publication.slice(
            publication.indexOf('\\page('),
            publication.indexOf('}\n') + 1,
        ),
        otherPage = '\\page(other,width:9in,height:11in)';
    const twoPages = publication.replace(
        firstPage + '\n',
        firstPage + '\n-- fixed gap\r\n' + otherPage + '\n',
    );
    const movedPages = twoPages
        .replace(firstPage, 'PAGE_RECORD')
        .replace(otherPage, firstPage)
        .replace('PAGE_RECORD', otherPage);
    r = await worker.request(1, 11, BigInt(r.highWater) + 1n, r.revision, Buffer.from(twoPages));
    assert.equal(r.status, 0);
    const pageOrder = Buffer.concat([object('other'), object('page')]);
    const badPadding = Buffer.from(pageOrder);
    badPadding[15] = 1; // The padding after `other`.
    for (const [payload, count] of [
        [pageOrder, 0],
        [pageOrder, 1],
        [pageOrder, 33],
        [pageOrder.subarray(0, pageOrder.length - 1), 2],
        [Buffer.concat([pageOrder, Buffer.from([0])]), 2],
        [badPadding, 2],
    ]) {
        r = await worker.request(37, 11, 1, 1, payload, count);
        assert.notEqual(r.status, 0);
        assert.equal(r.highWater, '0');
        assert.equal(r.source, Buffer.from(twoPages).toString('base64'));
    }
    r = await worker.request(37, 11, 1, 1, pageOrder, 2);
    assert.equal(r.status, 0);
    assert(r.committed);
    assert(!r.trusted);
    assert.equal(r.steps, 1);
    assert.equal(r.source, Buffer.from(movedPages).toString('base64'));
    assert.equal(r.projection, movedPages.replace(/\r\n/g, '\n'));
    r = await worker.request(37, 11, 1, 1, pageOrder, 2);
    assert(r.replayed);
    assert.equal(r.source, Buffer.from(movedPages).toString('base64'));
    assert.equal(r.projection, movedPages.replace(/\r\n/g, '\n'));
    assert.equal(r.steps, 1);
    r = await worker.request(37, 11, 1, 1, Buffer.concat([object('page'), object('other')]), 2);
    assert.notEqual(r.status, 0);
    assert.equal(r.source, Buffer.from(movedPages).toString('base64'));
    assert.equal(r.projection, movedPages.replace(/\r\n/g, '\n'));
    r = await worker.request(24, 11, 0, 2);
    assert.deepEqual(
        r.publishing.pages.map((p) => p.id),
        ['other', 'page'],
    );
    assert(r.publishing.frames.every((f) => f.page === 1));
    r = await worker.request(37, 11, 2, 2, pageOrder, 2);
    assert.equal(r.status, 0);
    assert(!r.committed);
    assert.equal(r.revision, '2');
    r = await worker.request(37, 11, 3, 2, Buffer.concat([object('page'), object('page')]), 2);
    assert.notEqual(r.status, 0);
    assert(!r.committed);
    assert.equal(r.source, Buffer.from(movedPages).toString('base64'));
    assert.equal(r.projection, movedPages.replace(/\r\n/g, '\n'));
    r = await worker.request(4, 11, 4, 2);
    assert.equal(r.source, Buffer.from(twoPages).toString('base64'));
    assert.equal(r.projection, twoPages.replace(/\r\n/g, '\n'));
    assert(r.committed);
    r = await worker.request(5, 11, 5, 3);
    assert.equal(r.source, Buffer.from(movedPages).toString('base64'));
    assert.equal(r.projection, movedPages.replace(/\r\n/g, '\n'));
    assert(r.committed);
    {
        const source = await fs.readFile('examples/decorations.litryn', 'utf8');
        r = await worker.request(1, 12, BigInt(r.highWater) + 1n, r.revision, Buffer.from(source));
        assert.equal(r.status, 0);
        // A declared page or flow, then its artworks in paint order.
        const decorate = (owner, ...artworks) =>
            Buffer.concat([object(owner), ...artworks.map((name) => object(name))]);
        const both = decorate('continuation', 'band', 'editorial');
        const bad = Buffer.from(both);
        bad[39] = 1; // The padding after `band`.
        for (const [payload, count] of [
            [both, 1],
            [both, 65],
            [both.subarray(0, both.length - 1), 2],
            [Buffer.concat([both, Buffer.from([0])]), 2],
            [bad, 2],
            [decorate('continuation', ''), 1],
        ]) {
            r = await worker.request(38, 12, 1, 1, payload, count);
            assert.notEqual(r.status, 0);
            assert.equal(r.highWater, '0');
            assert.equal(r.source, Buffer.from(source).toString('base64'));
        }
        r = await worker.request(38, 12, 1, 1, both, 2);
        assert.equal(r.status, 0);
        assert(r.committed);
        assert(!r.trusted);
        const changed = r.source;
        assert(
            Buffer.from(changed, 'base64')
                .toString()
                .includes(
                    '\\page(continuation, width: 8in, height: 10in, decorations: [band, editorial])',
                ),
        );
        r = await worker.request(38, 12, 1, 1, both, 2);
        assert(r.replayed);
        assert.equal(r.source, changed);
        r = await worker.request(38, 12, 1, 1, decorate('continuation', 'band'), 1);
        assert.notEqual(r.status, 0);
        assert.equal(r.source, changed);
        r = await worker.request(24, 12, 0, r.revision);
        // The band has no text: two repeated texts on each page still.
        assert.equal(r.publishing.instances.length, 4);
        const decorations = r.publishing.nodes.filter((node) => node.kind === 'instance');
        assert.deepEqual(
            decorations.map((node) => [
                r.publishing.owners[node.owner].id,
                r.publishing.owners[node.artwork].id,
                node.on,
            ]),
            [
                ['opening', 'editorial', 'all'],
                ['continuation', 'band', 'all'],
                ['continuation', 'editorial', 'all'],
            ],
        );
        // An unknown artwork, and an owner that is neither a declared page nor a flow.
        r = await worker.request(38, 12, 2, r.revision, decorate('continuation', 'missing'), 1);
        assert.notEqual(r.status, 0);
        assert.equal(r.source, changed);
        r = await worker.request(38, 12, 3, r.revision, decorate('nowhere'), 0);
        assert.notEqual(r.status, 0);
        assert.equal(r.source, changed);
        // An empty list clears the key.
        r = await worker.request(38, 12, 4, r.revision, decorate('continuation'), 0);
        assert.equal(r.status, 0);
        assert(r.committed);
        assert(
            Buffer.from(r.source, 'base64')
                .toString()
                .includes('continuation, width: 8in, height: 10in, decorations: none)'),
        );
        r = await worker.request(24, 12, 0, r.revision);
        assert.equal(r.publishing.instances.length, 2);
        r = await worker.request(4, 12, 5, r.revision);
        assert.equal(r.source, changed);
        r = await worker.request(4, 12, 6, r.revision);
        assert.equal(r.source, Buffer.from(source).toString('base64'));
        console.log(
            'PASS decorations request wire: closed counts/padding, exact receipt replay, refusals, clear and shared Undo',
        );
    }
    {
        const source = await fs.readFile('examples/decorations.litryn', 'utf8');
        r = await worker.request(1, 13, BigInt(r.highWater) + 1n, r.revision, Buffer.from(source));
        assert.equal(r.status, 0);
        // A new shape has no id; an existing one without one is `#N`.
        let key = '';
        // Its key and page, then operation 0, kind 8, five signed lengths 16 and RGB 136; a new
        // shape's words start at 24, after its empty key and `opening`. A new one names no
        // colour: it is drawn as its defaults draw it.
        const payload = (op = 0) => {
            const b = Buffer.alloc(160);
            b.writeBigUInt64BE(BigInt(op), 0);
            for (let i = 0; i < 5; ++i) b.writeBigUInt64BE(1n, 24 + 24 * i);
            if (op !== 2) {
                b.writeBigUInt64BE(1n, 8);
                for (const [at, n] of [
                    [16, 2],
                    [40, 1],
                    [64, 1],
                    [80, 1],
                    [112, 1],
                    [120, 72],
                ])
                    b.writeBigUInt64BE(BigInt(n), at);
            }
            return Buffer.concat([object(op ? key : ''), object(op !== 2 ? 'opening' : ''), b]);
        };
        const original = Buffer.from(source).toString('base64');
        const malformed = [];
        for (const [at, n] of [
            [24, 3],
            [32, 3],
            [48, 0],
            [48, 2],
            [104, 2],
            [152, 1], // A negative stroke width; x and y may be negative, off the page.
            [160, 256],
        ]) {
            const b = payload();
            b.writeBigUInt64BE(BigInt(n), at);
            malformed.push(b);
        }
        // A removed delete operation is an unknown operation word.
        malformed.push(payload(2));
        const badPad = payload();
        badPad[23] = 1; // The padding after `opening`.
        malformed.push(
            badPad,
            payload().subarray(0, 183),
            Buffer.concat([payload(), Buffer.alloc(1)]),
        );
        for (const b of malformed) {
            r = await worker.request(40, 13, 1, 1, b);
            assert.notEqual(r.status, 0);
            assert.equal(r.highWater, '0');
            assert.equal(r.source, original);
        }
        r = await worker.request(40, 13, 1, 1, payload(), 1);
        assert.notEqual(r.status, 0);
        assert.equal(r.highWater, '0');
        r = await worker.request(40, 13, 1, 1, payload());
        assert.equal(r.status, 0);
        assert(r.committed);
        assert(!r.trusted);
        const created = r.source;
        r = await worker.request(40, 13, 1, 1, payload());
        assert(r.replayed);
        assert.equal(r.source, created);
        assert.equal(r.cursor, 1);
        const duplicate = payload();
        duplicate.writeBigUInt64BE(91n, 176);
        r = await worker.request(40, 13, 1, 1, duplicate);
        assert.notEqual(r.status, 0);
        assert.equal(r.source, created);
        // The line runs left: its `to:`, in its own coordinates, is the run, one inch back.
        assert(
            Buffer.from(created, 'base64')
                .toString()
                .includes('\\line(\n    x: 144pt, y: 72pt, to: (x: -72pt, y: 0pt)\n'),
        );
        r = await worker.request(24, 13, 0, 2);
        assert.equal(r.publishing.graphics.length, 1);
        assert.equal(r.publishing.graphics[0].lengths[2].negative, true);
        key = `#${r.publishing.graphics[0].node}`;
        r = await worker.request(40, 13, 2, 2, payload(1));
        assert.equal(r.status, 0);
        assert(!r.committed);
        assert.equal(r.cursor, 1);
        r = await worker.request(8, 13, 3, 2);
        assert.equal(r.status, 0);
        r = await worker.request(6, 13, 0, 2);
        assert.equal(r.status, 0);
        assert.equal(r.renderStatus, 0);
        // The new line is graphic 1: the band artwork's unused graphic is 0.
        assert.match(r.html, /data-graphic="1 1 1/);
        r = await worker.request(77, 13, 4, 2, treeDelete(key), 1);
        assert.equal(r.status, 0);
        assert(r.committed);
        assert.equal(r.cursor, 2);
        r = await worker.request(4, 13, 5, r.revision);
        assert.equal(r.source, created);
        r = await worker.request(4, 13, 6, r.revision);
        assert.equal(r.source, original);
        assert.equal(r.cursor, 0);
        // A name never creates a shape: a new one has none yet.
        const named = Buffer.concat([object('shape'), payload().subarray(8)]);
        r = await worker.request(40, 13, 7, r.revision, named);
        assert.notEqual(r.status, 0);
        assert.equal(r.source, original);
        console.log(
            'PASS graphic literal request wire: strict count/length/padding/sign/rational/delete admission, exact replay/no-op/Undo, trusted native paint',
        );
    }
    {
        const source = Buffer.from(publication);
        r = await worker.request(1, 14, BigInt(r.highWater) + 1n, r.revision, source);
        assert.equal(r.status, 0);
        const png = await fs.readFile('examples/resources/gradient.png');
        const digest = Buffer.from(
            '27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019',
            'hex',
        );
        // Literal offsets independent of the production encoder and generated constants: the
        // key and page, names, then operation 0, digest 8, x y width height 40, specified 136,
        // fit 144, content-align 152, window 160, 256 bytes, then the PNG; a new image's words
        // start at 24, after its empty key and `page`. A new image has no id, and the one created
        // here is node 2, after the page's frames.
        const payload = (operation = 0, bytes = png, key = operation ? '#2' : '') => {
            const b = Buffer.alloc(256);
            b.writeBigUInt64BE(BigInt(operation), 0);
            for (let i = 0; i < 4; i++) {
                b.writeBigUInt64BE(1n, 48 + 24 * i);
                b.writeBigUInt64BE(1n, 168 + 24 * i);
            }
            if (operation >= 2) return Buffer.concat([object(key), object(''), b]);
            digest.copy(b, 8);
            [1, 2, 4].forEach((n, i) => b.writeBigUInt64BE(BigInt(n), 40 + 24 * i));
            b.writeBigUInt64BE(1n, 136); // the width written; the height follows
            return Buffer.concat([object(key), object('page'), b, bytes]);
        };
        const original = r.source;
        for (const [at, n] of [
            [24, 5],
            [72, 0],
            [80, 2],
            [160, 3], // At most one of width and height.
            [168, 1], // A fit is the fit operation's.
            [168, 4],
            [176, 4],
            [184, 1], // A window is a crop's.
            [192, 0],
            [200, 2],
        ]) {
            const bad = payload();
            bad.writeBigUInt64BE(BigInt(n), at);
            r = await worker.request(41, 14, 1, 1, bad);
            assert.notEqual(r.status, 0);
            assert.equal(r.highWater, '0');
            assert.equal(r.source, original);
        }
        const badId = payload(1);
        badId[15] = 1; // The padding after `#2`.
        // A node's words start at 24, after `#2` and its empty page.
        const digestOnce = payload(2);
        digestOnce[32] = 1;
        const sizedCrop = payload(3);
        sizedCrop.writeBigUInt64BE(1n, 160);
        const unknownFit = payload(4);
        unknownFit.writeBigUInt64BE(5n, 168);
        for (const [bytes, count] of [
            [payload(), 1],
            // A new image has neither a name nor a node yet.
            [payload(0, png, 'photo'), 0],
            [payload(0, png, '#2'), 0],
            [payload().subarray(0, 279), 0],
            [badId, 0],
            [digestOnce, 0],
            [Buffer.concat([payload(2), Buffer.from([0])]), 0],
            [sizedCrop, 0],
            [unknownFit, 0],
        ]) {
            r = await worker.request(41, 14, 1, 1, bytes, count);
            assert.notEqual(r.status, 0);
            assert.equal(r.highWater, '0');
            assert.equal(r.source, original);
        }
        r = await worker.request(41, 14, 1, 1, payload());
        assert.equal(r.status, 0);
        assert(r.committed);
        assert(!r.trusted);
        assert.equal(r.cursor, 1);
        const created = r.source;
        r = await worker.request(41, 14, 1, 1, payload());
        assert(r.replayed);
        assert.equal(r.source, created);
        assert.equal(r.cursor, 1);
        const changed = payload();
        changed[changed.length - 1] ^= 1;
        r = await worker.request(41, 14, 1, 1, changed);
        assert.notEqual(r.status, 0);
        assert.equal(r.source, created);
        r = await worker.request(24, 14, 0, 2);
        const whole = (n) => ({ numerator: String(n), denominator: '1', negative: false });
        assert.deepEqual(r.publishing.images[0], {
            id: '',
            page: 0,
            digest: digest.toString('hex'),
            // An 8 by 6 pixel PNG at 72 per inch, 4 inches wide: 3 high.
            lengths: [...[1, 2, 4].map(whole), null],
            group: null,
            parent: null,
            window: [1, 2, 4, 3].map(whole),
            placed: [1, 2, 4, 3].map(whole),
            ppi: [2, 2],
            paint: 2,
            node: 2,
        });
        const same = payload(1, Buffer.alloc(0));
        r = await worker.request(41, 14, 2, 2, same);
        assert.equal(r.status, 0);
        assert(!r.committed);
        assert.equal(r.cursor, 1);
        // Output is the document's: operation 78 is no operation, and non-printing layers
        // (operation 87, bit k for layer k) need exact framing and declared layers. None changes
        // source, revision or history here.
        {
            const before = r;
            const refused = await worker.request(78, 14, 3, 2, Buffer.alloc(8));
            assert.notEqual(refused.status, 0);
            assert.equal(refused.source, before.source);
            for (const bad of [Buffer.alloc(7), Buffer.alloc(9)]) {
                const framed = await worker.request(OP.non_printing, 14, 3, 2, bad);
                assert.notEqual(framed.status, 0);
                assert.equal(framed.highWater, before.highWater);
            }
            const wide = Buffer.alloc(8);
            wide.writeBigUInt64BE(1n << 16n);
            const past = await worker.request(OP.non_printing, 14, 3, 2, wide);
            assert.notEqual(past.status, 0);
            assert.equal(past.highWater, before.highWater);
            // This document declares no layers: the edit refuses as a command.
            const none = await worker.request(OP.non_printing, 14, 3, 2, Buffer.alloc(8));
            assert.notEqual(none.status, 0);
            assert(!none.committed);
            assert.equal(none.revision, '2');
            assert.equal(none.cursor, before.cursor);
            assert.equal(none.source, before.source);
        }
        r = await worker.request(8, 14, 4, 2);
        assert.equal(r.status, 0);
        r = await worker.request(6, 14, 0, 2);
        assert.equal(r.status, 0);
        assert.equal(r.renderStatus, 0);
        assert.match(r.html, /data-image="1 0/);
        assert(r.html.includes(png.toString('base64')));
        // Fit once takes only the identity, and needs a group fitting the image in proportion:
        // with none it is a stated refusal.
        {
            const crowded = Buffer.concat([object('#2'), object('page'), payload(2).subarray(24)]);
            r = await worker.request(41, 14, 5, 2, crowded);
            assert.notEqual(r.status, 0);
            assert.equal(r.source, created);
            r = await worker.request(41, 14, 5, 2, payload(2));
            assert.notEqual(r.status, 0);
            assert.equal(r.treeRefusal, 'no-fit');
            assert.equal(r.source, created);
        }
        // The stated refusal took sequence 5.
        r = await worker.request(77, 14, 6, 2, treeDelete('#2'), 1);
        assert.equal(r.status, 0);
        assert(r.committed);
        assert.equal(r.cursor, 2);
        r = await worker.request(4, 14, 7, r.revision);
        assert.equal(r.source, created);
        r = await worker.request(6, 14, 0, r.revision);
        assert.equal(r.renderStatus, 0);
        assert(r.html.includes(png.toString('base64')));
        r = await worker.request(4, 14, 8, r.revision);
        assert.equal(r.source, original);
        assert.equal(r.cursor, 0);
        // An image may have a name: one that none has is refused as a command.
        r = await worker.request(41, 14, 9, r.revision, payload(2, png, 'photo'));
        assert.notEqual(r.status, 0);
        assert(!r.committed);
        assert.equal(r.highWater, '9');
        assert.equal(r.source, original);
        {
            // A fresh Open of the saved source, then its file at the path the image names: the
            // project's closure travels by path. The digest-keyed Open and inventory query are no
            // operations at all.
            const source = Buffer.from(created, 'base64'),
                file = Buffer.from(`images/${digest.toString('hex')}.png`);
            assert(source.includes(file));
            const supply = (path, bytes) => {
                const head = Buffer.alloc(8);
                head.writeBigUInt64BE(BigInt(path.length));
                return Buffer.concat([head, path, bytes]);
            };
            const retained = r.source,
                rev = r.revision;
            for (const removed of [42, 43]) {
                r = await worker.request(removed, 14, 0, rev, Buffer.alloc(8));
                assert.notEqual(r.status, 0);
                assert.equal(r.source, retained);
            }
            const sequence = BigInt(r.highWater) + 1n;
            r = await worker.request(OP.open, 15, sequence, rev, source);
            assert.equal(r.status, 0);
            assert.equal(r.document, '15');
            assert.equal(r.source, created);
            assert.equal(r.filesGeneration, 0);
            assert.equal(r.steps, 0);
            assert.equal(r.revision, '1');
            assert(!r.trusted);
            // A truncated path length cannot reach the name reader, even one byte short.
            for (let size = 0; size < 8; ++size) {
                r = await worker.request(OP.library_supply, 15, 0, 1, Buffer.alloc(size));
                assert.notEqual(r.status, 0);
                assert.equal(r.filesGeneration, 0);
                assert.equal(r.source, created);
                assert.equal(r.revision, '1');
            }
            r = await worker.request(OP.library_supply, 15, 0, 1, supply(file, png));
            assert.equal(r.status, 0);
            assert.equal(r.filesGeneration, 1);
            assert.equal(r.steps, 0);
            // The same bytes again change nothing; others at the path are a new generation.
            r = await worker.request(OP.library_supply, 15, 0, 1, supply(file, png));
            assert.equal(r.filesGeneration, 1);
            r = await worker.request(OP.library_get, 15, 0, 1, Buffer.alloc(8));
            assert.equal(r.status, 0);
            assert.equal(r.resource.bytes, png.toString('base64'));
            {
                // A path of any length (LANGUAGE "Limits"): supplied, listed and read back whole.
                const deep = Buffer.from(
                    `images/${Array.from({ length: 40 }, (_, i) => `segment-${i % 10}/`).join('')}b.png`,
                );
                assert(deep.length > 400);
                r = await worker.request(OP.library_supply, 15, 0, 1, supply(deep, png));
                assert.equal(r.status, 0);
                assert.equal(r.filesGeneration, 2);
                const listed = JSON.parse(
                    (await worker.request(OP.library_state, 15, 0, 1, Buffer.alloc(8))).json,
                );
                assert(listed.assets.some((asset) => asset.path === deep.toString()));
            }
            r = await worker.request(8, 15, 1, 1);
            assert.equal(r.status, 0);
            r = await worker.request(6, 15, 0, 1);
            assert.equal(r.renderStatus, 0);
            assert(r.html.includes(png.toString('base64')));
            // No ceiling (DEVELOPMENT "No artificial limits"): a source past the former 1 MiB opens whole.
            const large = Buffer.alloc(1048577, 32);
            r = await worker.request(OP.open, 16, BigInt(r.highWater) + 1n, r.revision, large);
            assert.equal(r.status, 0);
            assert.equal(r.document, '16');
            assert.equal(Buffer.from(r.source, 'base64').length, 1048577);
            assert.equal(r.filesGeneration, 0);
            assert.equal(r.steps, 0);
            assert(!r.trusted);
            {
                // Operation 86: the source and every file in one request. The new session is
                // built whole; a refusal keeps document 16 and consumes only the sequence.
                const withFiles = (text, files, tail = Buffer.alloc(0)) => {
                    const head = Buffer.alloc(16);
                    head.writeBigUInt64BE(BigInt(text.length));
                    head.writeBigUInt64BE(BigInt(files.length), 8);
                    const parts = [head, text];
                    for (const [name, bytes] of files) {
                        const lengths = Buffer.alloc(16);
                        lengths.writeBigUInt64BE(BigInt(name.length));
                        lengths.writeBigUInt64BE(BigInt(bytes.length), 8);
                        parts.push(lengths, name, bytes);
                    }
                    return Buffer.concat([...parts, tail]);
                };
                const kept = r.source,
                    keptRevision = r.revision;
                const open = (payload) =>
                    worker.request(
                        OP.open_with_files,
                        17,
                        BigInt(r.highWater) + 1n,
                        keptRevision,
                        payload,
                    );
                // A library at a path past 256 bytes opens with the rest, named whole.
                const library = Buffer.from(
                        `styles/${Array.from({ length: 40 }, (_, i) => `segment-${i % 10}/`).join('')}house.litryn`,
                    ),
                    house = Buffer.from('\\style(note, font-size: 9pt)\n');
                const good = withFiles(source, [
                    [library, house],
                    [file, png],
                ]);
                for (const [payload, refusedFile] of [
                    [Buffer.alloc(8), null],
                    [good.subarray(0, good.length - 1), null],
                    [Buffer.concat([good, Buffer.alloc(1)]), null],
                    [withFiles(source, [[Buffer.alloc(0), png]]), null],
                    [withFiles(source, [[Buffer.alloc(256, 97), png]]), 0],
                    [
                        withFiles(source, [
                            [library, house],
                            [file, Buffer.alloc(64)],
                        ]),
                        1,
                    ],
                    [
                        withFiles(source, [
                            [file, png],
                            [file, png],
                        ]),
                        1,
                    ],
                    [withFiles(source, [[Buffer.from('images/a\0.png'), png]]), 0],
                    [withFiles(source, [[Buffer.from('notes.txt'), house]]), 0],
                ]) {
                    const before = r.highWater;
                    r = await open(payload);
                    assert.notEqual(r.status, 0);
                    assert.equal(r.refusedFile, refusedFile);
                    assert.equal(r.document, '16');
                    assert.equal(r.source, kept);
                    assert.equal(r.revision, keptRevision);
                    assert.equal(r.filesGeneration, 0);
                    assert.equal(r.highWater, String(BigInt(before) + 1n));
                }
                // An identical request replays its refusal and the file it names.
                const refusedPayload = withFiles(source, [
                    [library, house],
                    [file, Buffer.alloc(64)],
                ]);
                r = await open(refusedPayload);
                assert.equal(r.refusedFile, 1);
                const again = await worker.request(
                    OP.open_with_files,
                    17,
                    BigInt(r.highWater),
                    keptRevision,
                    refusedPayload,
                );
                assert(again.replayed);
                assert.notEqual(again.status, 0);
                assert.equal(again.refusedFile, 1);
                assert.equal(again.source, kept);
                r = await open(good);
                assert.equal(r.status, 0);
                assert.equal(r.document, '17');
                assert.equal(r.source, created);
                assert.equal(r.revision, '1');
                assert.equal(r.steps, 0);
                assert.equal(r.filesGeneration, 2);
                assert.equal(r.refusedFile, null);
                assert(!r.trusted);
                const state = JSON.parse(
                    (await worker.request(OP.library_state, 17, 0, 1, Buffer.alloc(8))).json,
                );
                assert.deepEqual(state.files, [library.toString()]);
                assert.deepEqual(
                    state.assets.map((asset) => asset.path),
                    [file.toString()],
                );
                r = await worker.request(OP.open_with_files + 1, 17, 0, 1, Buffer.alloc(0));
                assert.notEqual(r.status, 0);
                assert.equal(r.source, created);
            }
            console.log(
                'PASS reopen by path: exact source, the image file at its path, files generation, removed operations refuse; Open with files is one transaction: framing, a refused file named, exact replay',
            );
        }
        // A file in a line has two empty names, the digest, a complete selection,
        // its place, then the file. A short selection never consumes a sequence.
        const words = '\\paginate{One two.}\n';
        r = await worker.request(1, 18, BigInt(r.highWater) + 1n, r.revision, Buffer.from(words));
        assert.equal(r.status, 0);
        const insert = payload(5, png, '');
        digest.copy(insert, 24);
        const selection = Buffer.alloc(128);
        selection.writeBigUInt64BE(BigInt(words.indexOf('two')), 24);
        selection.writeBigUInt64BE(BigInt(words.indexOf('two') + 3), 32);
        const replacement = Buffer.concat([insert, selection, png]);
        for (const n of [0, 15, 16, 119, 120, 127, 128]) {
            r = await worker.request(41, 18, 1, 1, replacement.subarray(0, insert.length + n));
            assert.notEqual(r.status, 0);
            assert.equal(r.highWater, '0');
            assert.equal(r.filesGeneration, 0);
        }
        for (const word of [8, 16, 120]) {
            const bad = Buffer.from(replacement);
            bad.writeBigUInt64BE(1n, insert.length + word);
            r = await worker.request(41, 18, 1, 1, bad);
            assert.notEqual(r.status, 0);
            assert.equal(r.highWater, '0');
        }
        r = await worker.request(41, 18, 1, 1, replacement);
        assert.equal(r.status, 0);
        const pictured = words.replace(
            'two',
            '\\image("images/' + digest.toString('hex') + '.png")',
        );
        assert.equal(r.projection, pictured);
        assert.equal(r.filesGeneration, 1);
        assert.equal(r.cursor, 1);
        r = await worker.request(4, 18, 2, 2);
        assert.equal(r.projection, words);
        assert.equal(r.cursor, 0);
        r = await worker.request(5, 18, 3, 3);
        assert.equal(r.projection, pictured);
        assert.equal(r.cursor, 1);
        console.log(
            'PASS image literal request: framing, signed/canonical values, at most one size, fields each operation owns, exact binary replay, no-op, Fit once refused with no fit, resource retained through Undo, explicit trust and real SVG',
        );
    }
    console.log(
        'PASS page-order independent wire: exact records/gaps, native associations, malformed framing, identical replay, changed duplicate, no-op/permutation refusal and shared Undo/Redo',
    );
    console.log(
        'PASS paragraph-style literal wire: native whole paragraph, malformed/stale refusal, identical replay, changed operation refusal and exact Undo',
    );
    console.log(
        'PASS native named range: literal wire, real target, malformed/stale/changed duplicate refusal, identical replay and exact Undo',
    );
    console.log(
        'PASS named-style wire: literal fixed IDs, count/size/padding, source-only trust, no-op/reset, identical replay, changed duplicate refusal and exact Undo',
    );
    console.log(
        'PASS literal frame wire: exact geometry/create/thread/delete, malformed/padding/count refusal before receipt, untrusted source-only transactions, identical replay, changed payload refusal and shared UndoRedo',
    );
    console.log(
        'PASS publishing worker: nonexecuting exact graph, trust, source-bound story/full/sections, malformed/stale/unknown refusal, exact edit/Undo and fresh publication',
    );
    // Any bytes open (EDITING "Bytes are authority"): a run no UTF-8 holds and a NUL are each
    // one atom, a unit shown as U+FFFD, and the source is kept exactly.
    {
        const bytes = Buffer.from([0x41, 0xff, 0xfe, 0x42, 0x00, 0x43]);
        const next = BigInt(r.document) + 1n;
        r = await worker.request(1, next, BigInt(r.highWater) + 1n, r.revision, bytes);
        assert.equal(r.status, 0);
        assert.equal(r.document, String(next));
        assert.equal(r.source, bytes.toString('base64'));
        assert.equal(r.projection, 'A\ufffdB\ufffdC');
        assert.deepEqual(r.atoms, [1, 1, 2, 3, 4, 1]);
    }
    console.log(
        'PASS native application protocol: exact source, any bytes opened as atoms, lifecycle/typing/Undo replay, failed Open retention, changed/evicted identity refusal, typed settings/query/replay/source-first refusal and Retry',
    );
} finally {
    worker.close();
}
