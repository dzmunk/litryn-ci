// The interface stays calm while the person types (EDITOR_APP "Calm while typing"): with
// Properties for text, the Styles dock and Layers shown, 60 characters are typed into a paragraph
// at a person's pace. Properties for text keeps the last reading while the keys land and reads
// the paragraph again only once typing rests: none of its fields empties, is disabled, rebuilt
// or hidden, its "Reading…" note never shows, and it is read a couple of times at most, not once
// a key. The rulers over the page view are not drawn again, and a press on one just before leaves
// the keyboard in the text (EDITOR_APP "Rulers and the page edge"). Every other measure is
// reported, not required (a guiding rule): layout shifts (Chrome's layout-shift entries), each
// panel's box and scroll before, during and after, and the elements each panel added or removed.
// argv: worker, browser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { pause, withEditorBrowser } from './editor_browser_driver.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
import { fieldControl, hook, jsHook } from './editor_hooks.mjs';

const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
    ),
});
const source = String.raw`\style(basic,font-family:"Tinos",font-size:12pt,language:"en-us",align:justify)
\style(Body,hyphenate:true)
\document(style:basic)
\paginate(text,width:4in,margin:(top:0.5in,bottom:0.5in)){
\block(Body){Some words make a paragraph to type into.}

Another paragraph.
}
`;
const typed = 'The quick brown fox jumps over the lazy dog while we watch it.'.slice(0, 60);
assert.equal(typed.length, 60);
// The panels watched, by their hooks.
const PANELS = ['properties.panel', 'dock.panel', 'layers.panel', 'status.notice'];
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
        const ready = () =>
            b.wait(async () => {
                try {
                    return await b.evaluate(
                        `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                    );
                } catch {
                    return false;
                }
            });
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await ready();
        stage = 'open';
        const file = path.join(b.downloadDir, 'typing-calm.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await state()).document === '2');
        await ready();
        stage = 'panels';
        // Design shows Layers; Window › Styles shows the dock under Properties.
        await click(hook('view.workspace-design'));
        await click(hook('menu.window'));
        await click(hook('menu.styles'));
        // The caret at the end of the first paragraph's first line.
        const p = await b.evaluate(
            `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,p=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8,page=n(p+8),svg=w.document.querySelectorAll('svg.page')[page],pt=new w.DOMPoint(q(p+48)+(q(p+64)-q(p+48))*.5,(q(p+56)+q(p+72))/2).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+pt.x,y:r.y+pt.y};})()`,
        );
        await b.click(p.x, p.y);
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector(${JSON.stringify(fieldControl('paragraph.alignment'))}).disabled`,
            ),
        );
        await pause(500);
        stage = 'the rulers';
        // A canvas drawn again loses what is put in its first pixel.
        const canvases = `[${jsHook('canvas.ruler-top', ' canvas')},${jsHook('canvas.ruler-left', ' canvas')}].map((s)=>document.querySelector(s))`;
        await b.wait(() => b.evaluate(`${canvases}.every((c)=>c?.width>0)`));
        await b.evaluate(
            `${canvases}.forEach((c)=>{const g=c.getContext('2d');g.setTransform(1,0,0,1,0,0);g.fillStyle='#0f0';g.fillRect(0,0,1,1)})`,
        );
        const unmarked = () =>
            b.evaluate(
                `${canvases}.filter((c)=>c.getContext('2d').getImageData(0,0,1,1).data.join()!=='0,255,0,255').length`,
            );
        assert.equal(await unmarked(), 0, 'both rulers are marked');
        await b.clickElement(hook('canvas.ruler-top'));
        stage = 'observe';
        await b.evaluate(`(()=>{
            const hooks=${JSON.stringify(PANELS)},q=(h)=>document.querySelector('[data-test="'+h+'"]');
            const box=(e)=>{if(!e||e.closest('[hidden]'))return null;const r=e.getBoundingClientRect();return [r.x,r.y,r.width,r.height].map(Math.round).join(',')};
            const watch={textWhere:[],where:{},shift:0,shifts:[],added:{},removed:{},attributes:{},textEmptied:0,textDisabled:0,textNote:0,textChildren:0,readings:0,boxes:{},scrolls:{},samples:0};
            window.calm=watch;
            for(const h of hooks){watch.where[h]={};watch.added[h]=0;watch.removed[h]=0;watch.attributes[h]=0;watch.boxes[h]=new Set([box(q(h))]);watch.scrolls[h]=new Set([q(h)?.scrollTop??0]);}
            try{const o=new PerformanceObserver((l)=>{for(const e of l.getEntries()){if(e.hadRecentInput)continue;watch.shift+=e.value;watch.shifts.push((e.sources||[]).map(s=>s.node?.dataset?.test||s.node?.className||s.node?.nodeName).join('|'))}});o.observe({type:'layout-shift',buffered:false});watch.observer=o}catch{watch.shift=null}
            const text=q('properties.text');let revision=text.dataset.revision;
            watch.mutations=hooks.map((h)=>{const e=q(h);if(!e)return null;const m=new MutationObserver((rs)=>{for(const r of rs){const t=r.target.nodeType===1?r.target:r.target.parentElement;if(!t||!t.getClientRects().length||t.closest('[hidden]'))continue;const where=(t.closest('[data-test]')?.dataset.test??t.nodeName)+':'+(r.attributeName??'child');watch.where[h][where]=(watch.where[h][where]||0)+1;if(r.type==='childList'){watch.added[h]+=r.addedNodes.length;watch.removed[h]+=r.removedNodes.length}else if(r.type==='attributes')watch.attributes[h]++}});m.observe(e,{subtree:true,childList:true,attributes:true,attributeFilter:['hidden','disabled','class','style']});return m});
            const textWatch=new MutationObserver((rs)=>{for(const r of rs){if(r.type==='childList'&&!(r.target.nodeName==='SELECT')){watch.textChildren+=r.addedNodes.length+r.removedNodes.length;watch.textWhere.push(r.target.closest('[data-test]')?.dataset.test??r.target.nodeName)}if(r.attributeName==='data-revision'&&text.dataset.revision!==revision){revision=text.dataset.revision;watch.readings++}}});
            textWatch.observe(text,{subtree:true,childList:true,attributes:true,attributeFilter:['data-revision']});
            watch.textWatch=textWatch;
            watch.timer=setInterval(()=>{watch.samples++;
                for(const h of hooks){watch.boxes[h].add(box(q(h)));watch.scrolls[h].add(q(h)?.scrollTop??0)}
                const align=document.querySelector(${JSON.stringify(fieldControl('paragraph.alignment'))});
                if(align.disabled)watch.textDisabled++;
                if(!align.value)watch.textEmptied++;
                const note=q('properties.text-state');if(note&&!note.hidden&&/Reading/.test(note.textContent))watch.textNote++;
            },16);
        })()`);
        stage = 'type';
        const before = Buffer.from((await state()).source, 'base64').toString();
        const started = Date.now();
        // Each a key pressed, as a keyboard sends it (its keydown, then its text), so the editor
        // knows typing goes on.
        for (const character of typed) {
            await b.repeat(character, 1, 0);
            await pause(70);
        }
        const typingMs = Date.now() - started;
        await b.wait(async () => {
            const now = Buffer.from((await state()).source, 'base64').toString();
            return now.length === before.length + typed.length;
        });
        await ready();
        // Typing rests: the paragraph is read again once.
        await pause(1200);
        const measures =
            await b.evaluate(`(()=>{const w=window.calm;clearInterval(w.timer);w.observer?.disconnect();w.mutations.forEach(m=>m?.disconnect());w.textWatch.disconnect();
            const out={typingMs:${typingMs},samples:w.samples,layoutShift:w.shift,shiftSources:w.shifts.slice(0,12),readings:w.readings,textEmptied:w.textEmptied,textDisabled:w.textDisabled,textNote:w.textNote,textChildren:w.textChildren,textWhere:w.textWhere.slice(0,8),panels:{}};
            for(const h of Object.keys(w.boxes))out.panels[h]={boxes:[...w.boxes[h]].length,scrolls:[...w.scrolls[h]].length,added:w.added[h],removed:w.removed[h],attributes:w.attributes[h],where:Object.entries(w.where[h]).sort((a,b)=>b[1]-a[1]).slice(0,6)};
            return out})()`);
        console.log(`MEASURES ${browser} ${JSON.stringify(measures)}`);
        const after = Buffer.from((await state()).source, 'base64').toString();
        assert(after.includes(typed), 'the characters typed are in the source');
        assert.equal(await unmarked(), 0, 'no ruler is drawn again for what is typed');
        stage = 'properties for text';
        assert.equal(measures.textNote, 0, 'Properties for text never says Reading… while typing');
        assert.equal(measures.textDisabled, 0, 'its fields stay writable');
        assert.equal(measures.textEmptied, 0, 'no field empties');
        assert.equal(measures.textChildren, 0, 'no element of it is rebuilt');
        assert(
            measures.readings >= 1 && measures.readings <= 4,
            `read a couple of times, not once a key (${measures.readings})`,
        );
        console.log(
            'PASS calm typing: Properties for text keeps its last reading while 60 characters are typed and reads the paragraph again once typing rests; the rulers are not drawn again',
        );
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
