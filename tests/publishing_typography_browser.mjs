// A separate browser SDK owner performs the same checked style transaction as
// the native demonstration. Neither host borrows the other's parsed model.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { createHash } from 'node:crypto';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { withEditorBrowser } from './editor_browser_driver.mjs';
import { createNativePublishing, nextCommand } from '../apps/publishing/native.mjs';
const [worker, nativeAssets, browserAssets, browser = 'google-chrome'] = process.argv.slice(2);
const source = await fs.readFile('examples/typography-styles.litryn');
const changed = Buffer.from(
    source.toString().replace('auto-hyphen-penalty: 0', 'auto-hyphen-penalty: 20000'),
);
// A signed range part through each host's wire: the caption's letter spacing minimum.
const letter = {
    kind: 'style-composition',
    style: 'Caption',
    field: 'letter-spacing.min',
    inherit: false,
    value: '-0.4%',
};
const native = await createNativePublishing({
    worker,
    assets: nativeAssets,
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
    ),
});
let facts, proof, lettered;
try {
    let s = await native.snapshot();
    s = await native.openSource(nextCommand(s), changed);
    s = await native.mutate(nextCommand(s), letter);
    assert.equal(s.result.status, 0);
    lettered = Buffer.from(s.source);
    assert.match(lettered.toString(), /letter-spacing: \(min: -0\.4%\)/);
    s = await native.mutate(nextCommand(s), { kind: 'trust' });
    s = await native.compose({ document: s.document, revision: s.revision });
    assert(s.layout.publication);
    const token = { document: s.document, revision: s.revision };
    facts = (await native.facts(token, s.layout.publication.publication)).bytes;
    proof = (await native.proof(token, s.layout.publication.publication, { format: 'pdf' })).bytes;
    assert(facts && proof);
} finally {
    native.close();
}
const app = await launchBrowserEditor(browserAssets);
try {
    await withEditorBrowser(browser, async (b) => {
        await b.navigate(new URL('publishing.html', app.url).href);
        const actual = await b.evaluate(`(async()=>{
 const {createBrowserPublishing,nextCommand}=await import('./publishing-sdk.js');
 const engine=await createBrowserPublishing(new URL('./',location.href));
 const original=new TextEncoder().encode(${JSON.stringify(source.toString())});
 const check=(ok)=>{if(!ok)throw Error('Typography SDK assertion')};
 const same=(a,b)=>a.length===b.length&&a.every((v,i)=>v===b[i]);
 try{
 let s=await engine.snapshot();s=await engine.openSource(nextCommand(s),original);check(!s.trusted&&s.result.status===0);
 const association=nextCommand(s),command={kind:'style-composition',style:'Body',field:'scoring.auto-hyphen-penalty',inherit:false,value:20000};
 s=await engine.mutate(association,command);check(s.result.status===0&&s.result.committed&&!s.trusted);
 const edited=s.source;check(new TextDecoder().decode(edited)===${JSON.stringify(changed.toString())});
 s=await engine.mutate(association,command);check(s.result.replayed&&same(s.source,edited));
 s=await engine.mutate(nextCommand(s),{kind:'undo'});check(same(s.source,original));
 s=await engine.mutate(nextCommand(s),{kind:'redo'});check(same(s.source,edited));
 s=await engine.mutate(nextCommand(s),${JSON.stringify(letter)});check(s.result.status===0);
 const lettered=new TextDecoder().decode(s.source);
 s=await engine.mutate(nextCommand(s),{kind:'trust'});s=await engine.compose({document:s.document,revision:s.revision});check(!!s.layout.publication);
 const token={document:s.document,revision:s.revision},p=s.layout.publication.publication;
 const flight=await engine.preflight(token,p);check(flight.state.result.status===0&&flight.report.blocked===0);
 const facts=await engine.facts(token,p),proof=await engine.proof(token,p,{format:'pdf'});check(facts.bytes&&proof.bytes);
 return {facts:Array.from(facts.bytes),proof:Array.from(proof.bytes),exactUndo:true,exactRedo:true,replay:true,source:new TextDecoder().decode(edited),lettered};
 }finally{engine.close()}
})()`);
        assert.deepEqual(Buffer.from(actual.facts), facts);
        assert.deepEqual(Buffer.from(actual.proof), proof);
        assert.equal(actual.source, changed.toString());
        assert.equal(actual.lettered, lettered.toString());
        console.log(
            JSON.stringify({
                browser: b.version,
                exactUndo: actual.exactUndo,
                exactRedo: actual.exactRedo,
                replay: actual.replay,
                nativeWasmCanonicalEqual: true,
                nativeWasmPdfEqual: true,
                canonical: createHash('sha256').update(facts).digest('hex'),
                source: createHash('sha256').update(changed).digest('hex'),
            }),
        );
    });
} finally {
    await app.close();
}
