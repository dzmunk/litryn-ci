import assert from 'node:assert/strict';
import path from 'node:path';
import { createHash } from 'node:crypto';
import { createNativePublishing } from '../apps/publishing/native.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { withEditorBrowser } from './editor_browser_driver.mjs';
import { typographyJourney, typographySource } from './typography_journey.mjs';
const [worker, nativeAssets, browserAssets, browser = 'google-chrome'] = process.argv.slice(2);
const engine = await createNativePublishing({
    worker,
    assets: nativeAssets,
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
    ),
});
let native;
try {
    native = await typographyJourney(engine, typographySource);
} finally {
    engine.close();
}
const app = await launchBrowserEditor(browserAssets);
try {
    await withEditorBrowser(browser, async (b) => {
        await b.navigate(new URL('publishing.html', app.url).href);
        const wasm = await b.evaluate(
            `(async()=>{const {createBrowserPublishing}=await import('./publishing-sdk.js');const engine=await createBrowserPublishing(new URL('./',location.href));try{return await (${typographyJourney.toString()})(engine,${JSON.stringify(typographySource)})}finally{engine.close()}})()`,
        );
        for (const key of ['source', 'settings', 'preflight', 'facts', 'proof'])
            assert.deepEqual(wasm[key], native[key], key);
        assert.deepEqual(
            wasm.changes.map((r) => r.after),
            native.changes.map((r) => r.after),
        );
        assert(wasm.exactUndo && wasm.exactRedo);
        assert.deepEqual(b.errors, []);
        console.log(
            JSON.stringify({
                browser: b.version,
                nativeWasm: true,
                preset: true,
                paragraphApplication: true,
                localOffReset: true,
                exactUndo: true,
                exactRedo: true,
                canonical: createHash('sha256').update(new Uint8Array(wasm.facts)).digest('hex'),
                proof: createHash('sha256').update(new Uint8Array(wasm.proof)).digest('hex'),
            }),
        );
    });
} finally {
    await app.close();
}
