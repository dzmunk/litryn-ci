// Real native update transfer: exact identities/bytes, bounded overlap and retirement.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import http from 'node:http';
import { launchEditor } from '../tools/editor.mjs';
import { sectionRootInput, sections, sectionUnits } from '../apps/editor/host/sections.mjs';
import {
    applySectionsDelta,
    sectionBytes,
    sectionSlice,
} from '../apps/editor/src/section_bytes.ts';
import { fixtures } from './editor_prose_fixtures.mjs';
import { EXCHANGE_TYPE, PART, exchangeParts, timedReply } from '../apps/editor/src/exchange.ts';
const app = await launchEditor({
    worker: process.argv[2],
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
        (f) => `dependencies/fonts/tinos/Tinos-${f}.ttf`,
    ),
});
// The artifact digest, independently computed from every byte of the sections.
const sha = (bytes) => createHash('sha256').update(bytes).digest();
const root = (bytes) =>
    sha(
        sectionRootInput(
            bytes,
            sectionUnits(bytes).map((unit) => sha(bytes.subarray(unit.start, unit.end))),
        ),
    ).toString('hex');
const origin = new URL(app.url).origin,
    writer = 'writer-update-aaaaaaaaaaaaaaaa',
    page = 'page-update-aaaaaaaaaaaaaaaa';
const post = (route, body) =>
    fetch(new URL(route, app.url), {
        method: 'POST',
        headers: { Origin: origin, 'Content-Type': 'application/json' },
        body: JSON.stringify({ writer, page, ...body }),
    });
try {
    let state = await (await post('lease', {})).json();
    const source = fixtures().find((r) => r.name === 'varied-prose-100-tracking').source;
    state = await (
        await post('open', {
            document: state.document,
            revision: state.revision,
            sequence: String(BigInt(state.highWater) + 1n),
            bytes: Buffer.from(source).toString('base64'),
            name: 'update.litryn',
        })
    ).json();
    state = await (
        await post('command', {
            document: state.document,
            revision: state.revision,
            sequence: String(BigInt(state.highWater) + 1n),
            kind: 'trust',
        })
    ).json();
    const render = async () => {
        const r = await post('render', {
            document: state.document,
            revision: state.revision,
            sections: true,
        });
        assert.equal(r.status, 200);
        state = await r.json();
        assert(state.artifact.sections);
    };
    await render();
    const url = new URL(state.artifact.url.replace('index.html', 'update.bin'), app.url);
    // Two transfers are served at a time. The host is in this process: each it serves is held
    // open until all are answered, since loopback may take one whole before the next is read.
    const { end } = http.ServerResponse.prototype,
        held = [];
    http.ServerResponse.prototype.end = function (...rest) {
        if (this.statusCode !== 200) return end.apply(this, rest);
        held.push(() => end.apply(this, rest));
        return this;
    };
    const replies = await Promise.all(Array.from({ length: 8 }, () => fetch(url)));
    http.ServerResponse.prototype.end = end;
    for (const finish of held) finish();
    assert.equal(
        replies.filter((r) => r.status === 409).length,
        replies.length - 2,
        'Concurrent transfer explicitly bounded',
    );
    for (const response of replies) {
        if (response.status === 409) {
            await response.text();
            continue;
        }
        assert.equal(response.status, 200);
        assert.equal(response.headers.get('X-Litryn-Document'), state.document);
        assert.equal(response.headers.get('X-Litryn-Revision'), state.revision);
        assert.equal(response.headers.get('X-Litryn-Publication'), state.artifact.publication);
        assert.equal(response.headers.get('X-Litryn-Generation'), state.artifact.generation);
        const bytes = Buffer.from(await response.arrayBuffer());
        assert.equal(bytes.length, Number(response.headers.get('X-Litryn-Artifact-Length')));
        assert.equal(root(bytes), response.headers.get('X-Litryn-Artifact-Sha256'));
        assert(sections(bytes).complete <= 16777216 - 48);
    }
    // What the sections leave out of the publication's snapshot is told while it is shown.
    const shown = state.artifact,
        told = () => fetch(new URL(shown.url.replace('index.html', 'inspection.json'), app.url)),
        answer = await told();
    assert.equal(answer.status, 200);
    assert.equal((await answer.json()).publication, shown.publication);
    // A selected story's sections carry their own digest and leave the complete base alone.
    const selected = await post('render', {
        document: state.document,
        revision: state.revision,
        sections: true,
        story: 'text',
    });
    assert.equal(selected.status, 200);
    state = await selected.json();
    assert.equal(state.selectedStory, 'text');
    assert(state.artifact.sections);
    const story = await fetch(
        new URL(state.artifact.url.replace('index.html', 'update.bin'), app.url),
    );
    assert.equal(story.status, 200);
    assert.equal(
        root(Buffer.from(await story.arrayBuffer())),
        story.headers.get('X-Litryn-Artifact-Sha256'),
    );
    const cancelled = new AbortController(),
        pending = fetch(url, { signal: cancelled.signal });
    cancelled.abort();
    await assert.rejects(pending);
    // A cancelled fetch has no source/history effect; a complete Retry can proceed.
    const before = { source: state.source, revision: state.revision, steps: state.steps };
    await render();
    assert.deepEqual(
        { source: state.source, revision: state.revision, steps: state.steps },
        before,
    );
    assert.equal((await fetch(url)).status, 404, 'Retired artifact capability refused');
    const none = await told();
    assert.deepEqual([none.status, await none.text()], [204, ''], 'Nothing is told of it any more');
    assert.equal(
        (
            await fetch(new URL(state.artifact.url.replace('index.html', 'update.bin'), app.url), {
                headers: { Origin: 'https://invalid.example' },
            })
        ).status,
        403,
    );
    // A sectioned update names the installed base: unchanged page paint is sent by
    // reference and the rebuilt bytes equal the complete artifact exactly.
    const updateUrl = (s) => new URL(s.artifact.url.replace('index.html', 'update.bin'), app.url);
    const base = state,
        baseBytes = Buffer.from(await (await fetch(updateUrl(base))).arrayBuffer());
    state = await (
        await post('command', {
            document: state.document,
            revision: state.revision,
            sequence: String(BigInt(state.highWater) + 1n),
            kind: 'source',
            changes: [{ from: state.units, to: state.units, text: ' Appended.' }],
        })
    ).json();
    await render();
    const complete = Buffer.from(await (await fetch(updateUrl(state))).arrayBuffer());
    const reply = await fetch(updateUrl(state), {
        headers: { 'X-Litryn-Base': base.artifact.publication },
    });
    assert.equal(reply.headers.get('Content-Type'), 'application/vnd.litryn.sections-delta-v1');
    const delta = new Uint8Array(await reply.arrayBuffer());
    assert(delta.length < complete.length, 'Unchanged pages travel by reference');
    const rebuilt = applySectionsDelta(
        {
            publication: base.artifact.publication,
            sections: sectionBytes(new Uint8Array(baseBytes)),
        },
        delta,
        complete.length,
    );
    assert(
        Buffer.from(sectionSlice(rebuilt.sections, 0, rebuilt.sections.length)).equals(complete) &&
            rebuilt.reused > 0,
    );
    assert.equal(
        root(Buffer.from(sectionSlice(rebuilt.sections, 0, rebuilt.sections.length))),
        reply.headers.get('X-Litryn-Artifact-Sha256'),
    );
    for (const bad of [
        () =>
            applySectionsDelta(
                { publication: '1', sections: sectionBytes(new Uint8Array(baseBytes)) },
                delta,
                complete.length,
            ),
        () =>
            applySectionsDelta(
                {
                    publication: base.artifact.publication,
                    sections: sectionBytes(new Uint8Array(baseBytes.subarray(0, 64))),
                },
                delta,
                complete.length,
            ),
        () =>
            applySectionsDelta(
                {
                    publication: base.artifact.publication,
                    sections: sectionBytes(new Uint8Array(baseBytes)),
                },
                delta.subarray(0, delta.length - 1),
                complete.length,
            ),
    ])
        assert.throws(bad);
    // An unknown base receives the complete sections.
    const unknown = await fetch(updateUrl(state), { headers: { 'X-Litryn-Base': '999999' } });
    assert.equal(unknown.headers.get('Content-Type'), 'application/vnd.litryn.sections-v1');
    assert(Buffer.from(await unknown.arrayBuffer()).equals(complete));
    // A reply names its source; a command naming it gets that source's replacement, which
    // rebuilds the whole reply's source and projection.
    {
        const held = state;
        assert.equal(typeof held.sourceName, 'string');
        const body = {
            document: held.document,
            revision: held.revision,
            sequence: String(BigInt(held.highWater) + 1n),
            kind: 'source',
            changes: [{ from: 3, to: 3, text: 'é' }],
        };
        const named = await (
            await fetch(new URL('command', app.url), {
                method: 'POST',
                headers: {
                    Origin: origin,
                    'Content-Type': 'application/json',
                    'X-Litryn-Source': held.sourceName,
                },
                body: JSON.stringify({ writer, page, ...body }),
            })
        ).json();
        const d = named.sourceDelta;
        assert(d && named.source === undefined && named.projection === undefined);
        const was = Buffer.from(held.source, 'base64'),
            bytes = Buffer.concat([
                was.subarray(0, d.from),
                Buffer.from(d.bytes, 'base64'),
                was.subarray(d.to),
            ]);
        const whole = await (await fetch(new URL('state', app.url))).json();
        assert.equal(whole.revision, named.revision);
        assert.equal(bytes.toString('base64'), whole.source);
        assert.equal(
            held.projection.slice(0, d.projectionFrom) +
                d.projection +
                held.projection.slice(d.projectionTo),
            whole.projection,
        );
        assert.equal(d.bytes, Buffer.from('é').toString('base64'));
        state = whole;
    }
    const current = await fetch(new URL(state.artifact.url, app.url));
    assert.equal(current.status, 200);
    assert((await current.text()).includes('<script type="application/json" id="snapshot">'));
    // A tab that loads takes the document over with the pages it looks at, the others pending,
    // and only a client that reads whole pages has each written.
    state = await (
        await post('open', {
            document: state.document,
            revision: state.revision,
            sequence: String(BigInt(state.highWater) + 1n),
            bytes: Buffer.from(source).toString('base64'),
            name: 'loaded.litryn',
        })
    ).json();
    const loaded = async (form, viewport) => {
        const r = await post('lease', {
            takeover: true,
            ...form,
            looks: { viewport, list: [0, 0], ends: [0, 0] },
        });
        assert.equal(r.status, 200);
        state = await r.json();
        assert.equal(state.preview, 'current');
        assert.equal(state.artifact.sections, form.sections === true);
        if (!form.sections) return (await fetch(new URL(state.artifact.url, app.url))).text();
        return Buffer.from(await (await fetch(updateUrl(state))).arrayBuffer());
    };
    const first = await loaded({ sections: true }, [0, 1]),
        every = await loaded({ sections: true }, [0, 0]);
    assert(first.length * 2 < every.length, `${first.length} of ${every.length} bytes`);
    assert((await loaded({}, [0, 1])).includes('<script type="application/json" id="snapshot">'));
    assert.equal((await post('lease', { takeover: true, sections: 'yes' })).status, 400);
    console.log(
        'PASS native update host: exact uncompressed bytes/digest/identity, page-reference deltas against a named base, bounded concurrent transfers, cancellation, same-revision Retry, old capability and Origin refusal, full reconstruction, source deltas against a named source, a loaded tab sent the pages it looks at',
    );
} finally {
    await app.close();
}

// Rendering ahead (EDITOR_APP "Rendering ahead"): a typed command asking for it has its revision
// composed and sent in its own exchange, after its reply, and then that publication's update
// against the named base, with the headers `update.bin` gives it. The same edits on a host that
// renders only on request (`LITRYN_RENDER_AHEAD=off`), whose exchange holds the reply alone, then a
// render request and `update.bin`, give the same publications, sections and deltas byte for byte.
async function typedRenders(mode) {
    process.env.LITRYN_RENDER_AHEAD = mode;
    const host = await launchEditor({
        worker: process.argv[2],
        editorAssets: process.env.LITRYN_EDITOR_ASSETS,
        inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
        family: 'Tinos',
        fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
            (f) => `dependencies/fonts/tinos/Tinos-${f}.ttf`,
        ),
    });
    delete process.env.LITRYN_RENDER_AHEAD;
    const at = (route) => new URL(route, host.url),
        send = (route, body) =>
            fetch(at(route), {
                method: 'POST',
                headers: { Origin: at('').origin, 'Content-Type': 'application/json' },
                body: JSON.stringify({ writer, page, ...body }),
            });
    const records = [];
    try {
        let s = await (await send('lease', {})).json();
        s = await (
            await send('open', {
                document: s.document,
                revision: s.revision,
                sequence: String(BigInt(s.highWater) + 1n),
                bytes: Buffer.from(
                    fixtures().find((r) => r.name === 'varied-prose-100-tracking').source,
                ).toString('base64'),
                name: 'ahead.litryn',
            })
        ).json();
        s = await (
            await send('command', {
                document: s.document,
                revision: s.revision,
                sequence: String(BigInt(s.highWater) + 1n),
                kind: 'trust',
            })
        ).json();
        s = await (
            await send('render', { document: s.document, revision: s.revision, sections: true })
        ).json();
        const update = (state, base) =>
            fetch(at(state.artifact.url.replace('index.html', 'update.bin')), {
                headers: base ? { 'X-Litryn-Base': base } : {},
            });
        await (await update(s)).arrayBuffer();
        let base = s.artifact.publication,
            projection = s.projection;
        for (let k = 0; k < 3; k++) {
            // Typed into the first paragraph.
            // The render in the exchange carries its source as a delta against the reply's.
            const word = projection.indexOf('Composition') + 11;
            const exchanged = await send('command', {
                document: s.document,
                revision: s.revision,
                sequence: String(BigInt(s.highWater) + 1n),
                kind: 'source',
                changes: [{ from: word, to: word, text: 'x' }],
                render: { sections: true, base },
            });
            assert.equal(exchanged.headers.get('Content-Type'), EXCHANGE_TYPE);
            const parts = [];
            for await (const p of exchangeParts(exchanged.body))
                parts.push({ kind: p.kind, bytes: Buffer.from(p.bytes) });
            assert.equal(parts[0].kind, PART.reply);
            s = timedReply(parts[0].bytes).reply;
            projection = s.projection;
            let carried = null;
            if (mode === 'on') {
                assert.deepEqual(
                    parts.map((p) => p.kind),
                    [PART.reply, PART.render, PART.update],
                );
                s = timedReply(parts[1].bytes).reply;
                const line = parts[2].bytes.indexOf(10);
                carried = {
                    headers: JSON.parse(parts[2].bytes.subarray(0, line).toString()),
                    bytes: parts[2].bytes.subarray(line + 1),
                };
            } else {
                assert.equal(parts.length, 1, 'The exchange holds the reply alone');
                s = await (
                    await send('render', {
                        document: s.document,
                        revision: s.revision,
                        sections: true,
                    })
                ).json();
            }
            const response = await update(s, base),
                deltaType = response.headers.get('Content-Type'),
                delta = Buffer.from(await response.arrayBuffer());
            if (carried) {
                assert(carried.bytes.equals(delta), 'The carried update is the one served');
                for (const name of [
                    'Content-Type',
                    'X-Litryn-Document',
                    'X-Litryn-Revision',
                    'X-Litryn-Publication',
                    'X-Litryn-Generation',
                    'X-Litryn-Artifact-Length',
                    'X-Litryn-Artifact-Sha256',
                    'X-Litryn-Transfer-Length',
                ])
                    assert.equal(
                        carried.headers[name],
                        response.headers.get(name) ?? undefined,
                        name,
                    );
            }
            records.push({
                publication: s.artifact.publication,
                deltaType,
                delta,
                complete: Buffer.from(await (await update(s)).arrayBuffer()),
            });
            base = s.artifact.publication;
        }
    } finally {
        await host.close();
    }
    return records;
}
{
    const ahead = await typedRenders('on'),
        onRequest = await typedRenders('off');
    for (const [k, r] of ahead.entries()) {
        const o = onRequest[k];
        assert.equal(r.publication, o.publication);
        assert.equal(r.deltaType, 'application/vnd.litryn.sections-delta-v1');
        assert.equal(o.deltaType, r.deltaType);
        assert(
            r.delta.equals(o.delta),
            'The update in the exchange equals the one made on request',
        );
        assert(r.complete.equals(o.complete));
    }
    console.log(
        'PASS rendering ahead: a typed command carries the render of its revision and its update in its exchange, equal to those made on request, byte for byte',
    );
}
