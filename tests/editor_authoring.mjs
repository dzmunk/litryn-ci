// Independent source spellings, real worker, same-policy canonical facts/proofs.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { OP } from '../apps/editor/host/protocol_constants.mjs';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
const executable = path.resolve(process.argv[2]);
const make = () =>
    new EditorWorker(executable, [
        'Tinos',
        ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
            path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
        ),
    ]);
const number = (n) => {
    const b = Buffer.alloc(8);
    b.writeBigUInt64BE(BigInt(n));
    return b;
};
// A name: its u64 byte length, then its bytes zero padded to a multiple of eight.
const object = (name) => {
    const bytes = Buffer.from(name);
    return Buffer.concat([number(bytes.length), bytes, Buffer.alloc((8 - (bytes.length % 8)) % 8)]);
};
// A project file at the path an image names, as the host supplies it after Open.
const supplied = (file, bytes) => {
    const name = Buffer.from(file);
    return Buffer.concat([number(name.length), name, bytes]);
};
// Each example is opened by two independent workers; canonical outputs must agree.
for (const name of ['publishing-stories', 'field-notes']) {
    const png = name === 'field-notes' ? await fs.readFile('examples/resources/river.png') : null;
    const outputs = [];
    for (let run = 0; run < 2; run++) {
        const source = await fs.readFile(`examples/${name}.litryn`),
            w = make();
        try {
            let r = await w.request(OP.open, 1, 0, 0, source);
            assert.equal(r.status, 0);
            if (png) {
                r = await w.request(
                    OP.library_supply,
                    1,
                    0,
                    1,
                    supplied('resources/river.png', png),
                );
                assert.equal(r.status, 0);
            }
            assert(!r.trusted);
            assert.equal(r.steps, 0);
            assert.equal(r.source, source.toString('base64'));
            r = await w.request(24, 1, 0, 1);
            assert.equal(r.publishing.outcome, 0);
            assert(!r.trusted);
            // Untrusted, the page renders with each Lua call a Needs trust block (LANGUAGE §9).
            r = await w.request(6, 1, 0, 1);
            assert.equal(r.renderStatus, 0);
            assert(r.html.includes(Buffer.from('Needs trust').toString('hex')));
            assert(!r.trusted);
            r = await w.request(8, 1, 1, 1);
            assert.equal(r.status, 0);
            r = await w.request(6, 1, 0, 1);
            assert.equal(r.renderStatus, 0);
            assert(r.html.length);
            const token = number(r.publication),
                facts = await w.request(44, 1, 0, 1, token),
                proof = await w.request(46, 1, 0, 1, Buffer.concat([token, number(0)]));
            assert.equal(facts.status, 0);
            assert.equal(proof.status, 0);
            assert(facts.facts);
            assert(proof.proof);
            outputs.push({ facts: facts.facts, proof: proof.proof });
        } finally {
            w.close();
        }
    }
    assert.deepEqual(outputs[0], outputs[1]);
    console.log(
        `PASS ${name}: independent sessions agree on exact canonical facts and PDF, untrusted Open`,
    );
}
{
    const source = Buffer.from(
        '\ufeff-- preserved\r\n' +
            (await fs.readFile('examples/authoring-blank.litryn', 'utf8')).replaceAll('\n', '\r\n'),
    );
    const w = make();
    try {
        let r = await w.request(1, 1, 0, 0, source);
        assert.equal(r.status, 0);
        r = await w.request(8, 1, 1, 1);
        r = await w.request(6, 1, 0, 1);
        assert.equal(r.renderStatus, 0);
        assert(r.html.length);
        // One scalar edit leaves BOM, comments, CRLF, Content and all other declarations exact.
        const lengths = Buffer.concat([
            number(3),
            number(2),
            number(0),
            ...Array.from({ length: 8 }, () => [number(0), number(1), number(0)]).flat(),
        ]);
        // x, typed in inches (the unit in bits 16 up).
        const payload = Buffer.concat([object('frame'), number(0x10001), lengths]);
        r = await w.request(26, 1, 2, 1, payload);
        assert.equal(r.status, 0);
        assert(r.committed);
        assert.equal(r.steps, 1);
        const expected = Buffer.from(
            source.toString().replace('x: 1in, y: 1in', 'x: 1.5in, y: 1in'),
        );
        assert.equal(r.source, expected.toString('base64'));
        r = await w.request(26, 1, 2, 1, payload);
        assert(r.replayed);
        assert.equal(r.steps, 1);
        const changed = Buffer.from(payload);
        changed.writeBigUInt64BE(4n, 24); // x's numerator, after the name and the mask
        r = await w.request(26, 1, 2, 1, changed);
        assert.notEqual(r.status, 0);
        assert.equal(r.source, expected.toString('base64'));
        r = await w.request(24, 1, 0, 1);
        assert.notEqual(r.status, 0);
        r = await w.request(6, 1, 0, 2);
        assert.equal(r.renderStatus, 0);
        assert(r.html.length);
        r = await w.request(4, 1, 3, 2);
        assert.equal(r.source, source.toString('base64'));
        assert.equal(r.cursor, 0);
        r = await w.request(5, 1, 4, 3);
        assert.equal(r.source, expected.toString('base64'));
        assert.equal(r.cursor, 1);
        r = await w.request(6, 1, 0, 4);
        assert.equal(r.renderStatus, 0);
        assert(r.html.length);
        console.log(
            'PASS readable blank composition, exact scalar source diff, checked replay, stale refusal and shared Undo/Redo',
        );
    } finally {
        w.close();
    }
}

{
    const source = Buffer.from(
        '\ufeff-- keep\r\n' +
            (await fs.readFile('examples/authoring-blank.litryn', 'utf8')).replaceAll('\n', '\r\n'),
    );
    const w = make();
    try {
        let r = await w.request(1, 1, 0, 0, source);
        assert.equal(r.status, 0);
        // The last, the gutter, is a frame's own 4mm, so that it is not written.
        const geometry = Buffer.concat([
            ...[1, 2, 3, 2, 0, 0, 0, 0].flatMap((n) => [number(n), number(1), number(0)]),
            number(20),
            number(127),
            number(0),
        ]);
        const draw = Buffer.concat([
            object(''),
            object('page'),
            object(''),
            object(''),
            geometry,
            number(1),
        ]);
        r = await w.request(OP.frame_create, 1, 1, 1, draw);
        assert.equal(r.status, 0);
        assert(r.committed);
        assert.equal(r.steps, 1);
        assert(!r.trusted);
        const added = Buffer.from(r.source, 'base64');
        // The frame is the last child of its page's body; the story follows the last story. Drawn,
        // not typed, its lengths are written in points.
        const drawn =
            '  \\frame(\r\n    frame1,\r\n' +
            '    x: 72pt, y: 144pt, width: 216pt, height: 144pt\r\n  )\r\n';
        assert.equal(
            added.toString(),
            source.toString().replace('\r\n}\r\n', '\r\n' + drawn + '}\r\n') +
                '\\story(story1, through: frame1){}\r\n',
        );
        r = await w.request(OP.frame_create, 1, 1, 1, draw);
        assert(r.replayed);
        assert.equal(r.steps, 1);
        assert.equal(r.source, added.toString('base64'));
        const other = Buffer.from(draw);
        other.writeBigUInt64BE(2n, 40); // x's numerator, after the four names
        r = await w.request(OP.frame_create, 1, 1, 1, other);
        assert.notEqual(r.status, 0);
        assert.equal(r.source, added.toString('base64'));
        r = await w.request(24, 1, 0, 2);
        assert.equal(r.publishing.stories.length, 2);
        assert.equal(r.publishing.frames.length, 2);
        r = await w.request(8, 1, 2, 2);
        r = await w.request(6, 1, 0, 2);
        assert.equal(r.renderStatus, 0);
        assert(r.html.length);
        r = await w.request(4, 1, 3, 2);
        assert.equal(r.source, source.toString('base64'));
        assert.equal(r.cursor, 0);
        r = await w.request(5, 1, 4, 3);
        assert.equal(r.source, added.toString('base64'));
        assert.equal(r.cursor, 1);
        r = await w.request(49, 1, 5, 4, object('page'));
        assert.equal(r.status, 0);
        assert.equal(r.steps, 2);
        const paged = r.source;
        r = await w.request(49, 1, 5, 4, object('page'));
        assert(r.replayed);
        assert.equal(r.source, paged);
        assert.equal(r.steps, 2);
        r = await w.request(24, 1, 0, 5);
        assert.deepEqual(
            r.publishing.pages.map((p) => p.id),
            ['page', '@page1'],
        );
        r = await w.request(6, 1, 0, 5);
        assert.equal(r.renderStatus, 0);
        assert(r.html.length);
        r = await w.request(4, 1, 6, 5);
        assert.equal(r.source, added.toString('base64'));
        r = await w.request(4, 1, 7, 6);
        assert.equal(r.source, source.toString('base64'));
        assert.equal(r.cursor, 0);
        // Columns, then `column-balance` (0 off): the payload without it is refused.
        r = await w.request(50, 1, 8, 7, Buffer.concat([object('frame'), number(2)]));
        assert.notEqual(r.status, 0);
        assert.equal(r.source, source.toString('base64'));
        const properties = Buffer.concat([object('frame'), number(2), number(0)]);
        r = await w.request(50, 1, 8, 7, properties);
        assert.equal(r.status, 0);
        assert(r.committed);
        assert.equal(r.steps, 1);
        const arranged = Buffer.from(
            source.toString().replace('\\frame(frame,', '\\frame(frame, columns: 2,'),
        ).toString('base64');
        assert.equal(r.source, arranged);
        r = await w.request(50, 1, 8, 7, properties);
        assert(r.replayed);
        assert.equal(r.source, arranged);
        r = await w.request(50, 1, 8, 7, Buffer.concat([object('frame'), number(3), number(0)]));
        assert.notEqual(r.status, 0);
        assert.equal(r.source, arranged);
        r = await w.request(24, 1, 0, 8);
        assert.equal(r.publishing.frames[0].columns, 2);
        r = await w.request(6, 1, 0, 8);
        assert.equal(r.renderStatus, 0);
        assert(r.html.length);
        r = await w.request(4, 1, 9, 8);
        assert.equal(r.source, source.toString('base64'));
        console.log(
            'PASS native draw: atomic new story/frame, stable generated names, exact source/BOM/CRLF, page and column commands, replay and shared Undo',
        );
    } finally {
        w.close();
    }
}

// Independent literal page-tree request. A move to the back or front relocates one
// declaration's exact bytes among its siblings in one history entry; paint order follows.
{
    const declared = {
        a: String.raw`  \frame(a,x:1in,y:1in,width:3in,height:2in)`,
        b: String.raw`  \rectangle(x:1in,y:1in,width:2in,height:2in,fill:(r:1,g:2,b:3))`,
        c: String.raw`  \line(x:1in,y:1in,to:(x:2in,y:0in),stroke:(r:4,g:5,b:6))`,
    };
    const stacked = (...order) =>
        '\ufeff-- stack\r\n\\page(p,width:8in,height:10in){\r\n' +
        order.map((id) => declared[id] + '\r\n').join('') +
        '}\r\n\\story(s,through:[a]){Text retained}\r\n';
    const source = Buffer.from(stacked('a', 'b', 'c'));
    // Action word, two exact deltas, three empty names, the 160-byte extension, one subject.
    const stackMove = (action, id) => {
        const head = Buffer.alloc(56);
        head.writeBigUInt64BE(action === 'front' ? 6n : 7n);
        head.writeBigUInt64BE(1n, 16);
        head.writeBigUInt64BE(1n, 40);
        const extension = Buffer.alloc(160);
        for (const at of [24, 48, 72, 96]) extension.writeBigUInt64BE(1n, at);
        return Buffer.concat([head, object(''), object(''), object(''), extension, object(id)]);
    };
    const w = make();
    try {
        let r = await w.request(1, 1, 0, 0, source);
        assert.equal(r.status, 0);
        // The rectangle has no id: it is node 1, after the frame.
        const payload = stackMove('back', '#1');
        for (const p of [payload.subarray(0, -1), Buffer.concat([payload, Buffer.alloc(1)])]) {
            r = await w.request(77, 1, 1, 1, p, 1);
            assert.notEqual(r.status, 0);
            assert.equal(r.source, source.toString('base64'));
            assert.equal(r.highWater, '0');
        }
        r = await w.request(77, 1, 1, 1, payload, 1);
        assert.equal(r.status, 0);
        assert(r.committed);
        assert.equal(r.steps, 1);
        assert(!r.trusted);
        const back = stacked('b', 'a', 'c');
        assert.equal(Buffer.from(r.source, 'base64').toString(), back);
        r = await w.request(77, 1, 1, 1, payload, 1);
        assert(r.replayed);
        assert.equal(r.steps, 1);
        r = await w.request(77, 1, 1, 1, stackMove('front', '#1'), 1);
        assert.notEqual(r.status, 0);
        assert.equal(Buffer.from(r.source, 'base64').toString(), back);
        r = await w.request(24, 1, 0, 2);
        assert.equal(r.publishing.frames[0].paint, 1);
        assert.deepEqual(
            r.publishing.graphics.map((g) => g.paint),
            [0, 2],
        );
        r = await w.request(4, 1, 2, 2);
        assert.equal(r.source, source.toString('base64'));
        r = await w.request(77, 1, 3, 3, stackMove('front', 'a'), 1);
        assert.equal(r.status, 0);
        assert.equal(r.steps, 1);
        assert.equal(Buffer.from(r.source, 'base64').toString(), stacked('b', 'c', 'a'));
        r = await w.request(4, 1, 4, 4);
        assert.equal(r.source, source.toString('base64'));
        r = await w.request(77, 1, 5, 4, payload, 1);
        assert.notEqual(r.status, 0);
        assert.equal(r.source, source.toString('base64'));
        console.log(
            'PASS atomic native arrangement: back and front sibling moves, mixed objects, exact BOM/CRLF/comment bytes, replay/refusals and shared Undo',
        );
    } finally {
        w.close();
    }
}
