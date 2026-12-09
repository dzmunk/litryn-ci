import assert from 'node:assert/strict';
import path from 'node:path';
import http from 'node:http';
import { inspectionAbi } from '../tools/inspection_abi.mjs';
import { launchEditor } from '../tools/editor.mjs';
const app = await launchEditor({
    worker: process.argv[2] || 'build-native-edit/litryn_editor_worker',
    editorAssets: process.argv[3] || process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
    inspectionAssets:
        process.argv[4] || process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
});
// The session reports the reader's interface version from the one source (cli/inspection_abi.h).
assert.equal(app.snapshot().protocols.abi, inspectionAbi());
assert.equal(app.snapshot().protocols.inspection, 16);
const origin = new URL(app.url).origin,
    w = 'writer-aaaaaaaaaaaaaaaaaaaa',
    p = 'page-aaaaaaaaaaaaaaaaaaaa',
    other = 'page-bbbbbbbbbbbbbbbbbbbb';
const post = async (route, body, headers = {}) =>
    fetch(new URL(route, app.url), {
        method: 'POST',
        headers: { Origin: origin, 'Content-Type': 'application/json', ...headers },
        body: JSON.stringify({ writer: w, page: p, ...body }),
    });
try {
    assert.equal((await post('lease', {}, { Origin: 'https://example.invalid' })).status, 403);
    assert.equal(
        await new Promise((resolve, reject) => {
            const request = http.get(
                app.url,
                { headers: { Host: 'unrelated.invalid' } },
                (response) => {
                    response.resume();
                    resolve(response.statusCode);
                },
            );
            request.on('error', reject);
        }),
        403,
    );
    assert.equal(
        (await post('command', { document: '1', sequence: '2', revision: '1', kind: 'undo' }))
            .status,
        403,
    );
    let r = await post('lease', {});
    assert.equal(r.status, 200);
    let state = await r.json();
    assert.equal((await post('lease', { page: other })).status, 409);
    const namedBefore = structuredClone(state),
        rename = {
            document: state.document,
            revision: state.revision,
            nameVersion: state.nameVersion,
            name: 'Draft æ.litryn',
        };
    state = await (await post('rename', rename)).json();
    assert.equal(state.name, 'Draft æ.litryn');
    for (const key of ['source', 'revision', 'highWater', 'steps', 'publication', 'content'])
        assert.deepEqual(state[key], namedBefore[key]);
    assert.equal((await (await post('rename', rename)).json()).nameVersion, state.nameVersion);
    assert.equal((await post('rename', { ...rename, name: 'Changed.litryn' })).status, 409);
    assert.equal(
        (await post('rename', { ...rename, revision: String(BigInt(rename.revision) + 1n) }))
            .status,
        409,
    );
    for (const name of [
        '../bad.litryn',
        'bad/name.litryn',
        'bad\\name.litryn',
        'bad\n.litryn',
        'x'.repeat(129) + '.litryn',
    ])
        assert.equal(
            (await post('rename', { ...rename, nameVersion: state.nameVersion, name })).status,
            400,
        );
    assert.equal(app.snapshot().name, 'Draft æ.litryn');

    const source = {
        document: state.document,
        sequence: String(BigInt(state.highWater) + 1n),
        revision: state.revision,
        kind: 'source',
        changes: [{ from: state.units, to: state.units, text: '\nHello.' }],
    };
    r = await post('command', source);
    assert.equal(r.status, 200);
    state = await r.json();
    const rev = state.revision,
        cursor = state.cursor;
    r = await post('command', source);
    state = await r.json();
    assert(state.replayed);
    assert.equal(state.revision, rev);
    assert.equal(state.cursor, cursor);
    const open = {
        document: state.document,
        sequence: String(BigInt(state.highWater) + 1n),
        revision: state.revision,
        bytes: Buffer.from('New exact\r\nsource').toString('base64'),
        name: 'test.litryn',
    };
    state = await (await post('open', open)).json();
    assert.equal(state.document, '2');
    assert.equal(state.projection, 'New exact\nsource');
    assert(!state.trusted);
    assert.equal(state.steps, 0);
    state = await (await post('open', open)).json();
    assert(state.replayed);
    assert.equal(state.document, '2');
    assert.equal(state.steps, 0);
    assert.equal(
        (await post('open', { ...open, bytes: Buffer.from('Different').toString('base64') }))
            .status,
        400,
    );
    r = await post('lease', { page: other, takeover: true });
    assert.equal(r.status, 200);
    assert.equal(
        (await post('command', { document: '2', sequence: '1', revision: '1', kind: 'undo' }))
            .status,
        403,
    );
    assert.equal((await post('release', {})).status, 403);
    r = await post('release', { page: other });
    assert.equal(r.status, 200);
    assert.equal((await post('lease', {})).status, 200);
    assert.equal((await fetch(new URL('../../package.json', app.url))).status, 403);
    console.log(
        'PASS application host: origin/Host/capability, single-writer takeover/retirement, lost-response replay, exact Open and consent reset',
    );
} finally {
    await app.close();
}
