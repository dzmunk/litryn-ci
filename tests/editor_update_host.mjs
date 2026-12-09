// Real native update transfer: exact identities/bytes, bounded overlap and retirement.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { launchEditor } from '../tools/editor.mjs';
import { sectionRootInput, sections, sectionUnits } from '../apps/editor/host/sections.mjs';
import { applySectionsDelta, sectionBytes, sectionSlice } from '../apps/editor/src/publication.ts';
import { fixtures } from './editor_prose_fixtures.mjs';
const app = await launchEditor({
    worker: process.argv[2],
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
        (f) => `tests/fonts/tinos/Tinos-${f}.ttf`,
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
    const replies = await Promise.all(Array.from({ length: 8 }, () => fetch(url)));
    assert(
        replies.some((r) => r.status === 409),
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
    const current = await fetch(new URL(state.artifact.url, app.url));
    assert.equal(current.status, 200);
    assert((await current.text()).includes('<script type="application/json" id="snapshot">'));
    console.log(
        'PASS native update host: exact uncompressed bytes/digest/identity, page-reference deltas against a named base, bounded concurrent transfers, cancellation, same-revision Retry, old capability and Origin refusal, full reconstruction',
    );
} finally {
    await app.close();
}
