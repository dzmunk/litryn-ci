// Run against an editor worker built with LITRYN_BUILD_HYPHENATION_LIANG=OFF (the paragraph
// optimizer is mandatory in editor builds). A document asking for automatic hyphenation with no
// provider refuses visibly instead of composing as though it had asked for none.
import assert from 'node:assert/strict';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { storySource } from './story_fixture.mjs';
const worker = new EditorWorker(process.argv[2], [
    'Tinos',
    ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
        (f) => `dependencies/fonts/tinos/Tinos-${f}.ttf`,
    ),
]);
try {
    const source = storySource(
        '\\style(basic,font-family:"Tinos",language:"en-us",align:justify,hyphenate:true)\n\\document(style:basic)\n',
        'Hyphenation is requested here.',
    );
    assert.equal((await worker.request(1, 1, 0, 0, Buffer.from(source))).status, 0);
    const state = await worker.request(15, 1, 0, 1);
    assert.equal(state.composition.capabilities & 6, 2);
    await worker.request(8, 1, 1, 1);
    for (const operation of [6, 19]) {
        const render = await worker.request(operation, 1, 0, 1);
        assert(render.usage.unavailable);
        assert.equal(render.html, '');
        assert.equal(render.sections, null);
        assert.equal(render.projection, source);
        assert.equal(render.revision, '1');
    }
    // Switching Auto off is an ordinary checked edit; the same worker then composes.
    const off = Buffer.alloc(16);
    off.writeBigUInt64BE(1n); // the composition field `hyphenate`
    let r = await worker.request(16, 1, 2, 1, off);
    assert(r.committed);
    r = await worker.request(6, 1, 0, 2);
    assert.equal(r.renderStatus, 0);
    assert(!r.usage.unavailable);
    r = await worker.request(4, 1, 3, 2);
    assert.equal(r.projection, source);
    r = await worker.request(6, 1, 0, 3);
    assert(r.usage.unavailable);
    assert.equal(r.html, '');
    console.log(
        'PASS unavailable Liang hyphenation refuses explicitly; Auto off composes; exact source/Undo retained',
    );
} finally {
    worker.close();
}
