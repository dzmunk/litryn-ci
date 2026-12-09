// Placed SVG in the running editor. The Placed SVG example opens from the gallery with its
// drawing: its source is the example's bytes, each placed SVG is an empty image in its place (the
// editor's handle on its geometry) followed by native paint of the image's source, never the
// file itself, and the page's paint, rendered by the browser, matches the browser's own
// rendering of the file at the image's place and size. The small copy keeps its shape. The
// cartouche's words are text set in the document's declared Tinos, painted as outlines, its name
// underlined where the browser underlines it, and refused at its image once its italic face is no longer declared (its family renamed). The
// banner's letters, placed by lists of x, dy and rotate and by runs going on from one another,
// and the arch's letter-spaced name on its path stand where the browser's own layout of the file
// puts them; the arch's gradient-filled line shades as the browser shades it.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { openSourcePane, clickExample, withEditorBrowser } from './editor_browser_driver.mjs';
import { caretAtOffset } from './story_fixture.mjs';
import { hook, jsHook } from './editor_hooks.mjs';

const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
const app =
    route === 'wasm'
        ? await launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS)
        : await launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS,
              inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
              family: 'Tinos',
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
              ),
          });
const example = await fs.readFile('examples/placed-svg.litryn', 'utf8');
const drawing = (await fs.readFile('examples/resources/compass.svg')).toString('base64');
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview,d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'&&d.revision===s.revision&&d.queue.pendingCommands===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)})()`,
                ),
            );
        await b.viewport(1280, 800);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector(${jsHook('file.new')})&&!!document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await b.evaluate('window.confirm=()=>true');
        await b.wait(() =>
            b.evaluate(`!!document.querySelector(${jsHook('problems.diagnostics')})?.textContent`),
        );
        await ready();
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };

        stage = 'the Placed SVG example opens with its drawing';
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await clickExample(b, 'Placed SVG');
        await b.wait(async () => (await source()) === example);
        await ready();
        const now = await state();
        assert.equal(now.renderStatus, 0, now.diagnostic);

        stage = 'each placed SVG is its place, then native paint of its source';
        const places = await b.evaluate(
            `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument,out=[];for(const e of d.querySelectorAll('svg[data-image]')){const source=e.getAttribute('data-image').split(' ')[1],r=e.querySelector('image').getBoundingClientRect();out.push({href:e.querySelector('image').getAttribute('href'),width:r.width,height:r.height,paths:d.querySelectorAll('g[data-scope] path[data-graphic^="1 '+source+' "]').length});}return out;})()`,
        );
        // The two roses, then the cartouche, the tide board, the banner and the arch (their words
        // are text, later stages').
        assert.equal(places.length, 6);
        for (const place of places) {
            assert.equal(
                place.href,
                'data:image/svg+xml;base64,' +
                    Buffer.from('<svg xmlns="http://www.w3.org/2000/svg"/>').toString('base64'),
            );
        }
        for (const place of places.slice(0, 2)) {
            assert(place.paths >= 20, `the drawing's records: ${place.paths}`);
            assert(Math.abs(place.width / place.height - 1) < 0.01, 'a square rose');
        }
        assert.equal(places[0].paths, places[1].paths);
        const sizes = places
            .slice(0, 2)
            .map((p) => p.width)
            .sort((x, y) => x - y);
        assert(Math.abs(sizes[1] / sizes[0] - 2) < 0.02, `2in and 1in wide: ${sizes}`);
        const html = await b.evaluate(
            `document.querySelector(${jsHook('preview.frame')}).contentDocument.documentElement.outerHTML`,
        );
        assert(!html.includes(drawing.slice(0, 64)), "the file's own bytes never reach the page");

        stage = "the page's paint is the browser's own rendering of the file";
        const compared = await b.evaluate(
            `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w.document,page=d.querySelector('svg.page'),copy=page.cloneNode(true);for(const e of copy.querySelectorAll('foreignObject,svg[data-image],rect.paper'))e.remove();const vb=page.viewBox.baseVal,scale=96;copy.setAttribute('width',vb.width*scale);copy.setAttribute('height',vb.height*scale);copy.setAttribute('xmlns','http://www.w3.org/2000/svg');const load=(src)=>new Promise((ok,bad)=>{const i=new w.Image();i.onload=()=>ok(i);i.onerror=bad;i.src=src;});const painted=await load('data:image/svg+xml;base64,'+w.btoa(unescape(encodeURIComponent(new w.XMLSerializer().serializeToString(copy)))));const own=await load('data:image/svg+xml;base64,${drawing}');const size=2*scale,a=d.createElement('canvas'),c=d.createElement('canvas');a.width=c.width=size;a.height=c.height=size;const x=a.getContext('2d'),y=c.getContext('2d');x.fillStyle=y.fillStyle='#fff';x.fillRect(0,0,size,size);y.fillRect(0,0,size,size);x.drawImage(painted,-(0.75-vb.x)*scale,-(0.75-vb.y)*scale);y.drawImage(own,0,0,size,size);const p=x.getImageData(0,0,size,size).data,q=y.getImageData(0,0,size,size).data;let sum=0,inked=0;for(let k=0;k<p.length;k+=4){sum+=Math.abs(p[k]-q[k])+Math.abs(p[k+1]-q[k+1])+Math.abs(p[k+2]-q[k+2]);inked+=q[k]<250?1:0;}return{mean:sum/(p.length/4*3),inked:inked/(p.length/4)};})()`,
        );
        assert(compared.inked > 0.5, `the rose is drawn: ${JSON.stringify(compared)}`);
        assert(compared.mean < 4, `the paint matches the file: ${JSON.stringify(compared)}`);

        stage = 'the Crop tool shows the drawing faintly behind its window';
        // The large rose (0.75in, 0.75in), selected and cropped: its whole drawing stands behind
        // the window at its rectangle, a copy whose paths carry no record names, so the page's
        // own drawing is counted as before; after an edge narrows the window it still does.
        const inFrame = (selector) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),e=f.contentDocument.querySelector(${JSON.stringify(selector)});if(!e)return null;const o=f.getBoundingClientRect(),r=e.getBoundingClientRect();return{x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2,box:[r.x,r.y,r.width,r.height]}})()`,
            );
        // The canvas shows its objects under the frame tool.
        await click(hook('tool.select'));
        const roseAt = () =>
            b.evaluate(
                `(()=>{for(const g of document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('[data-publishing-object][aria-label^="Image"]')){const r=g.querySelector('rect');if(r&&Math.abs(Number(r.getAttribute('x'))-0.75)<0.01&&Math.abs(Number(r.getAttribute('y'))-0.75)<0.01)return g.dataset.publishingObject}return null})()`,
            );
        await b.wait(async () => !!(await roseAt()));
        const rose = await roseAt();
        await ready();
        const object = await inFrame(`[data-publishing-object=${JSON.stringify(rose)}] rect`);
        await b.click(object.x, object.y);
        await click(hook('tool.crop'));
        await b.wait(async () => !!(await inFrame('[data-publishing-crop-behind]')));
        const faint = () =>
            b.evaluate(
                `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument,e=d.querySelector('[data-publishing-crop-behind]'),r=e.getBoundingClientRect();return{paths:[...e.querySelectorAll('path')].filter((p)=>!p.closest('clipPath')).length,named:e.querySelectorAll('[data-graphic],[data-scope],[id]').length,opacity:e.getAttribute('opacity'),box:[r.x,r.y,r.width,r.height]}})()`,
            );
        const whole = await faint();
        assert.equal(whole.paths, places[0].paths, 'the whole drawing behind the window');
        assert.equal(whole.named, 0, 'its copies carry no record names or ids');
        assert.equal(whole.opacity, '.35');
        // The page's own drawing of it: the scope its window clips, after its place.
        const drawn = () =>
            b.evaluate(
                `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument,place=d.querySelector('svg[data-image]'),s=place.getAttribute('data-image').split(' ')[1];let e=d.querySelector('g[data-scope] path[data-graphic^="1 '+s+' "]');while(e.parentElement!==place.parentElement)e=e.parentElement;const r=e.firstElementChild.getBoundingClientRect(),i=place.querySelector('image').getBoundingClientRect();return{box:[r.x,r.y,r.width,r.height],image:[i.x,i.y,i.width,i.height],paths:d.querySelectorAll('g[data-scope] path[data-graphic^="1 '+s+' "]').length}})()`,
            );
        const painted = await drawn();
        assert.equal(painted.paths, places[0].paths, "the page's drawing counted as before");
        const near = (got, want) =>
            got.forEach((v, i) =>
                assert(
                    Math.abs(v - want[i]) <= (browser === 'firefox' ? 4 : 2),
                    `${got} against ${want}`,
                ),
            );
        near(whole.box, painted.box);
        const right = await inFrame('[data-publishing-crop-handle=right]');
        const inch = painted.image[2] / 2;
        await b.drag(right, { x: right.x - inch / 2, y: right.y });
        await b.wait(async () => (await source()).includes('clip: bounds'));
        await ready();
        await b.wait(async () => !!(await inFrame('[data-publishing-crop-behind]')));
        const narrowed = await faint();
        assert.equal(narrowed.paths, places[0].paths);
        // The window is narrower; the drawing behind it is whole, where it was.
        const after = await drawn();
        assert(after.image[2] > painted.image[2] * 0.99, 'the image keeps its size');
        // Measured together: the drag may scroll the pane.
        near(narrowed.box, after.box);
        near(after.box.slice(2), painted.box.slice(2));
        stage = "the cartouche's words are the document's Tinos, painted as their outlines";
        // Its frame's fill and stroke, then its name's underline (text-decoration, drawn before
        // its text) and its name, then its bearing's wavy underline and its bearing, each one
        // filled outline in its colour inside the drawing's scopes.
        const cartouche = places[2];
        assert(Math.abs(cartouche.width / cartouche.height - 4) < 0.05, 'a 2in by 0.5in drawing');
        assert.equal(cartouche.paths, 6, "the cartouche's records");
        const words = await b.evaluate(
            `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument,s=[...d.querySelectorAll('svg[data-image]')][2].getAttribute('data-image').split(' ')[1],out={};for(const p of d.querySelectorAll('g[data-scope] path[data-graphic^="1 '+s+' "]')){const f=p.getAttribute('fill');if(f==='#5c4a24'||f==='#7a1f1f')out[f]=(p.getAttribute('d')||'').split(/[MLQCZ]/).length;}return{out}})()`,
        );
        assert(words.out['#5c4a24'] > 100, `North Cape as outlines: ${JSON.stringify(words)}`);
        assert(words.out['#7a1f1f'] > 100, `its italic line as outlines: ${JSON.stringify(words)}`);
        // Its underline skips ink (text-decoration-skip-ink: auto, the browsers' default): two
        // pieces, apart where the p's descender crosses it.
        const pieces = await b.evaluate(
            `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument,s=[...d.querySelectorAll('svg[data-image]')][2].getAttribute('data-image').split(' ')[1];const p=[...d.querySelectorAll('g[data-scope] path[data-graphic^="1 '+s+' "]')].find((e)=>e.getAttribute('fill')==='#5c4a24');return ((p&&p.getAttribute('d'))||'').split('M').length-1})()`,
        );
        assert.equal(pieces, 2, "North Cape's underline in two pieces, apart at the p");

        const fontData = async (face) =>
            (await fs.readFile(`examples/mixed-publication/fonts/Tinos-${face}.ttf`)).toString(
                'base64',
            );
        stage = "the cartouche's name is underlined where the browser underlines it";
        // "North Cape" and its underline, painted natively (the cartouche's third and fourth
        // records), against the browser's own rendering of the file with its frame and italic
        // line removed: ink masks at 600 pixels to the placed inch overlap above 0.7 (0.762 in
        // Chrome, whose underline is thicker than the face's, 0.805 in Firefox), and in the band
        // from 1 to 5 user units below the baseline (the underline's, Tinos's own position and
        // thickness, 1.4 to 2.3 units below at 17 units) both paint ink in at least 80% of the
        // columns the name's ink spans.
        const labelFile = (await fs.readFile('examples/resources/chart-label.svg', 'utf8'))
            .replace(/<rect[^>]*\/>/, '')
            .replace(/<text x="100" y="41"[\s\S]*?<\/text>/, '')
            .replace(
                '<g ',
                `<style>@font-face{font-family:'Tinos';src:url(data:font/ttf;base64,${await fontData('Regular')})}</style><g `,
            );
        const underline = await b.evaluate(
            `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w.document,page=d.querySelector('svg.page'),source=[...d.querySelectorAll('svg[data-image]')][2].getAttribute('data-image').split(' ')[1],copy=page.cloneNode(true);let n=0;for(const e of copy.querySelectorAll('foreignObject,svg[data-image],rect,image,use,text,circle,ellipse,line,polyline,polygon,path')){const mine=e.localName==='path'&&(e.getAttribute('data-graphic')||'').startsWith('1 '+source+' ');const keep=mine&&(n===2||n===3);n+=mine?1:0;if(!keep&&!e.closest('clipPath,mask,defs'))e.remove();}const vb=page.viewBox.baseVal,scale=600;copy.setAttribute('width',vb.width*scale);copy.setAttribute('height',vb.height*scale);copy.setAttribute('xmlns','http://www.w3.org/2000/svg');const load=(src)=>new Promise((ok,bad)=>{const i=new w.Image();i.onload=()=>ok(i);i.onerror=bad;i.src=src;});const painted=await load('data:image/svg+xml;base64,'+w.btoa(unescape(encodeURIComponent(new w.XMLSerializer().serializeToString(copy)))));const own=await load('data:image/svg+xml;base64,'+${JSON.stringify(Buffer.from(labelFile).toString('base64'))});await new Promise((r)=>w.setTimeout(r,200));const width=scale*2,height=scale*0.5,a=d.createElement('canvas'),c=d.createElement('canvas');a.width=c.width=width;a.height=c.height=height;const x=a.getContext('2d'),y=c.getContext('2d');x.fillStyle=y.fillStyle='#fff';x.fillRect(0,0,width,height);y.fillRect(0,0,width,height);x.drawImage(painted,-(0.75-vb.x)*scale,-(2.75-vb.y)*scale);y.drawImage(own,0,0,width,height);const p=x.getImageData(0,0,width,height).data,q=y.getImageData(0,0,width,height).data;const unit=width/200,top=Math.round(25*unit),bottom=Math.round(29*unit);let both=0,either=0,inked=0;const cols=[new Set(),new Set()],band=[new Set(),new Set()];for(let k=0;k<p.length;k+=4){const s=p[k]+p[k+1]+p[k+2]<420,t=q[k]+q[k+1]+q[k+2]<420,col=(k/4)%width,row=Math.floor(k/4/width);both+=s&&t?1:0;either+=s||t?1:0;inked+=t?1:0;if(s)cols[0].add(col);if(t)cols[1].add(col);if(row>=top&&row<bottom){if(s)band[0].add(col);if(t)band[1].add(col);}}return{overlap:both/either,inked:inked/(p.length/4),painted:band[0].size/Math.max(cols[0].size,1),browser:band[1].size/Math.max(cols[1].size,1)};})()`,
        );
        assert(underline.inked > 0.01, `the browser drew North Cape: ${JSON.stringify(underline)}`);
        assert(underline.overlap > 0.7, `set as the browser sets it: ${JSON.stringify(underline)}`);
        assert(
            underline.painted > 0.8 && underline.browser > 0.8,
            `underlined where the browser underlines it: ${JSON.stringify(underline)}`,
        );
        console.log(`North Cape underlined with ${browser}: ${JSON.stringify(underline)}`);
        stage = "the cartouche's bearing is underlined by a wave where the browser draws one";
        // "bearing true north"'s wavy underline (the cartouche's fifth record), painted natively,
        // against the browser's own rendering of the file with its frame and its name removed, the
        // wave there the ink of the bearing drawn with it and not without it: at 600
        // pixels to the placed inch, in the band from 1 to 5 units below the bearing's baseline
        // at 41, both paint ink in at least 80% of the columns the native wave spans (0.923 in
        // Chrome, 0.944 in Firefox), and the wave's ink reaches across at least 1.2 units of that
        // band natively (Tinos's thickness at 10 units is 0.49, the wave four of them: 1.83
        // measured) and 0.9 in the browser (a wave, no flat line: Chrome's 3.3; Firefox rounds
        // the thickness to a pixel and draws a wave three pixels deep, 1 unit here).
        const waveFile = (await fs.readFile('examples/resources/chart-label.svg', 'utf8'))
            .replace(/<rect[^>]*\/>/, '')
            .replace(/<text x="100" y="24"[\s\S]*?<\/text>/, '')
            .replace(
                '<g ',
                `<style>@font-face{font-family:'Tinos';font-style:italic;src:url(data:font/ttf;base64,${await fontData('Italic')})}</style><g `,
            );
        const wave = await b.evaluate(
            `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w.document,page=d.querySelector('svg.page'),source=[...d.querySelectorAll('svg[data-image]')][2].getAttribute('data-image').split(' ')[1],copy=page.cloneNode(true);let n=0;for(const e of copy.querySelectorAll('foreignObject,svg[data-image],rect,image,use,text,circle,ellipse,line,polyline,polygon,path')){const mine=e.localName==='path'&&(e.getAttribute('data-graphic')||'').startsWith('1 '+source+' ');const keep=mine&&n===4;n+=mine?1:0;if(!keep&&!e.closest('clipPath,mask,defs'))e.remove();}const vb=page.viewBox.baseVal,scale=600;copy.setAttribute('width',vb.width*scale);copy.setAttribute('height',vb.height*scale);copy.setAttribute('xmlns','http://www.w3.org/2000/svg');const load=(src)=>new Promise((ok,bad)=>{const i=new w.Image();i.onload=()=>ok(i);i.onerror=bad;i.src=src;});const painted=await load('data:image/svg+xml;base64,'+w.btoa(unescape(encodeURIComponent(new w.XMLSerializer().serializeToString(copy)))));const own=await load('data:image/svg+xml;base64,'+${JSON.stringify(Buffer.from(waveFile).toString('base64'))}),plain=await load('data:image/svg+xml;base64,'+${JSON.stringify(Buffer.from(waveFile.replace(' style="text-decoration: underline wavy"', '')).toString('base64'))});await new Promise((r)=>w.setTimeout(r,200));const width=scale*2,height=scale*0.5,a=d.createElement('canvas'),c=d.createElement('canvas'),e=d.createElement('canvas');a.width=c.width=e.width=width;a.height=c.height=e.height=height;const x=a.getContext('2d'),y=c.getContext('2d'),z=e.getContext('2d');x.fillStyle=y.fillStyle=z.fillStyle='#fff';x.fillRect(0,0,width,height);y.fillRect(0,0,width,height);z.fillRect(0,0,width,height);x.drawImage(painted,-(0.75-vb.x)*scale,-(2.75-vb.y)*scale);y.drawImage(own,0,0,width,height);z.drawImage(plain,0,0,width,height);const p=x.getImageData(0,0,width,height).data,q=y.getImageData(0,0,width,height).data,o=z.getImageData(0,0,width,height).data;for(let k=0;k<q.length;k+=4)if(o[k]+o[k+1]+o[k+2]<600)q[k]=q[k+1]=q[k+2]=255;const unit=width/200,top=Math.round(42*unit),bottom=Math.round(46*unit);const measure=(data)=>{const cols=new Map();for(let row=top;row<bottom;row++)for(let col=0;col<width;col++){const k=(row*width+col)*4;if(data[k]+data[k+1]+data[k+2]<600){const r=cols.get(col)||[row,row];r[0]=Math.min(r[0],row);r[1]=Math.max(r[1],row);cols.set(col,r);}}let lo=Infinity,hi=-Infinity,ys=[Infinity,-Infinity];for(const [col,r] of cols){lo=Math.min(lo,col);hi=Math.max(hi,col);ys[0]=Math.min(ys[0],r[0]);ys[1]=Math.max(ys[1],r[1]);}return{cols:cols.size,lo,hi,reach:(ys[1]-ys[0]+1)/unit};};const own_=measure(p),theirs=measure(q);let shared=0;for(let col=own_.lo;col<=own_.hi;col++){let s=false,t=false;for(let row=top;row<bottom&&!(s&&t);row++){const k=(row*width+col)*4;s=s||p[k]+p[k+1]+p[k+2]<600;t=t||q[k]+q[k+1]+q[k+2]<600;}shared+=s&&t?1:0;}return{native:own_,browser:theirs,shared:shared/Math.max(1,own_.hi-own_.lo+1)};})()`,
        );
        assert(
            wave.native.cols > 0 && wave.browser.cols > 0 && wave.shared > 0.8,
            `a wave under the bearing where the browser draws one: ${JSON.stringify(wave)}`,
        );
        assert(
            wave.native.reach >= 1.2 && wave.browser.reach >= 0.9,
            `a wave, not a flat line: ${JSON.stringify(wave)}`,
        );
        console.log(`bearing's wave with ${browser}: ${JSON.stringify(wave)}`);
        stage = "the tide board's port name, written once, is set twice by tref";
        // Its frame's fill and stroke, then three runs: the name large, the time letter-spaced with
        // two spaces kept (xml:space="preserve") after its underline in rust (its group's), the
        // name in italic; the two names' outlines are the same word's.
        const board = places[3];
        assert(Math.abs(board.width / board.height - 2) < 0.05, 'a 1.5in by 0.75in drawing');
        assert.equal(board.paths, 6, "the board's records");
        const names = await b.evaluate(
            `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument,s=[...d.querySelectorAll('svg[data-image]')][3].getAttribute('data-image').split(' ')[1];return [...d.querySelectorAll('g[data-scope] path[data-graphic^="1 '+s+' "]')].map(p=>[p.getAttribute('fill'),(p.getAttribute('d')||'').split(/[MLQCZ]/).length])})()`,
        );
        assert.deepEqual(
            names.map(([fill]) => (fill.startsWith('url(#litryn-gradient') ? 'gradient' : fill)),
            ['gradient', 'none', '#1f3f5c', '#7a1f1f', '#1f3f5c', '#7a1f1f'],
            JSON.stringify(names),
        );
        assert(names[2][1] > 100 && names[5][1] > 100, `Kirkwall twice: ${JSON.stringify(names)}`);
        // The time alone (its record, the fifth), painted natively, against the browser's own
        // layout of the file with its frame and its two trefs (which browsers no longer draw)
        // removed: ink masks at 600 pixels to the placed inch, compared unmoved and moved by up to
        // two pixels either way; measured 0.882 in Chrome and 0.935 in Firefox, best unmoved.
        const boardFile = (await fs.readFile('examples/resources/tide-sign.svg', 'utf8'))
            .replace(/<rect[^>]*\/>/, '')
            .replace(/<text[^>]*><tref[^>]*\/><\/text>/g, '')
            .replace(' text-decoration="underline"', '')
            .replace(
                '<g ',
                `<style>@font-face{font-family:'Tinos';src:url(data:font/ttf;base64,${await fontData('Regular')})}@font-face{font-family:'Tinos';font-style:italic;src:url(data:font/ttf;base64,${await fontData('Italic')})}</style><g `,
            );
        const boardOverlap = await b.evaluate(
            `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w.document,page=d.querySelector('svg.page'),source=[...d.querySelectorAll('svg[data-image]')][3].getAttribute('data-image').split(' ')[1],copy=page.cloneNode(true);let n=0;for(const e of copy.querySelectorAll('foreignObject,svg[data-image],rect,image,use,text,circle,ellipse,line,polyline,polygon,path')){const mine=e.localName==='path'&&(e.getAttribute('data-graphic')||'').startsWith('1 '+source+' ');const keep=mine&&n++===4;if(!keep&&!e.closest('clipPath,mask,defs'))e.remove();}const vb=page.viewBox.baseVal,scale=600;copy.setAttribute('width',vb.width*scale);copy.setAttribute('height',vb.height*scale);copy.setAttribute('xmlns','http://www.w3.org/2000/svg');const load=(src)=>new Promise((ok,bad)=>{const i=new w.Image();i.onload=()=>ok(i);i.onerror=bad;i.src=src;});const painted=await load('data:image/svg+xml;base64,'+w.btoa(unescape(encodeURIComponent(new w.XMLSerializer().serializeToString(copy)))));const own=await load('data:image/svg+xml;base64,'+${JSON.stringify(Buffer.from(boardFile).toString('base64'))});await new Promise((r)=>w.setTimeout(r,200));const width=scale*1.5,height=scale*0.75,a=d.createElement('canvas'),c=d.createElement('canvas');a.width=c.width=width;a.height=c.height=height;const x=a.getContext('2d'),y=c.getContext('2d');x.fillStyle=y.fillStyle='#fff';y.fillRect(0,0,width,height);y.drawImage(own,0,0,width,height);const q=y.getImageData(0,0,width,height).data;const measure=(dx)=>{x.fillRect(0,0,width,height);x.drawImage(painted,-(3.5-vb.x)*scale+dx,-(2.4-vb.y)*scale);const p=x.getImageData(0,0,width,height).data;let both=0,either=0,inked=0;for(let k=0;k<p.length;k+=4){const s=p[k]+p[k+1]+p[k+2]<420,t=q[k]+q[k+1]+q[k+2]<420;both+=s&&t?1:0;either+=s||t?1:0;inked+=t?1:0;}return{overlap:both/either,inked:inked/(p.length/4)};};const shifts=[-2,-1,0,1,2].map((dx)=>measure(dx).overlap),own_=measure(0);return{overlap:own_.overlap,inked:own_.inked,shifts,best:shifts.indexOf(Math.max(...shifts))-2};})()`,
        );
        assert(
            boardOverlap.inked > 0.005,
            `the browser drew the board's time: ${JSON.stringify(boardOverlap)}`,
        );
        assert(
            boardOverlap.overlap > 0.75 && Math.abs(boardOverlap.best) <= 1,
            `spaced and kept as the browser sets it: ${JSON.stringify(boardOverlap)}`,
        );
        console.log(
            `board ink overlap with ${browser}: ${boardOverlap.overlap.toFixed(3)}; moved -2 to 2 ` +
                `pixels ${boardOverlap.shifts.map((v) => v.toFixed(3)).join(' ')}`,
        );

        stage = "the board's time is underlined by its group, where and as the browser draws it";
        // The underline (the fourth record), painted natively from the text-decoration of the
        // group around the time (CSS Text Decoration 3 §2.1), against the browser's own: its ink
        // drawn with the decoration and not without, in the file with its frame and trefs
        // removed: at 600 pixels to the placed inch, both spanning the same columns within 6
        // pixels, the browser's ink rust, the group's fill, not the time's navy, and each ink mask
        // within 3 pixels across and, in Chrome, 3 down (half a unit) of the other in at least
        // 80% of its pixels: native 0.937 and Chrome 1.0 (Firefox: 0.957 and 1.0). Chrome takes the line's place and
        // thickness from the group's own face (Tinos at the initial 16 units), as CSS Text
        // Decoration 3 §2.4 has the decorating box's first available font give them and as the
        // native paint does; Firefox draws a line one pixel thick a third of a unit under the
        // baseline whatever the face, so there the masks are compared within 12 pixels (two
        // units) down.
        const groupFile = (await fs.readFile('examples/resources/tide-sign.svg', 'utf8'))
            .replace(/<rect[^>]*\/>/, '')
            .replace(/<text[^>]*><tref[^>]*\/><\/text>/g, '')
            .replace(
                '<g ',
                `<style>@font-face{font-family:'Tinos';src:url(data:font/ttf;base64,${await fontData('Regular')})}</style><g `,
            );
        const grouped = await b.evaluate(
            `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w.document,page=d.querySelector('svg.page'),source=[...d.querySelectorAll('svg[data-image]')][3].getAttribute('data-image').split(' ')[1],copy=page.cloneNode(true);let n=0;for(const e of copy.querySelectorAll('foreignObject,svg[data-image],rect,image,use,text,circle,ellipse,line,polyline,polygon,path')){const mine=e.localName==='path'&&(e.getAttribute('data-graphic')||'').startsWith('1 '+source+' ');const keep=mine&&n++===3;if(!keep&&!e.closest('clipPath,mask,defs'))e.remove();}const vb=page.viewBox.baseVal,scale=600;copy.setAttribute('width',vb.width*scale);copy.setAttribute('height',vb.height*scale);copy.setAttribute('xmlns','http://www.w3.org/2000/svg');const load=(src)=>new Promise((ok,bad)=>{const i=new w.Image();i.onload=()=>ok(i);i.onerror=bad;i.src=src;});const painted=await load('data:image/svg+xml;base64,'+w.btoa(unescape(encodeURIComponent(new w.XMLSerializer().serializeToString(copy))))),own=await load('data:image/svg+xml;base64,'+${JSON.stringify(Buffer.from(groupFile).toString('base64'))}),plain=await load('data:image/svg+xml;base64,'+${JSON.stringify(Buffer.from(groupFile.replace(' text-decoration="underline"', '')).toString('base64'))});await new Promise((r)=>w.setTimeout(r,200));const width=scale*1.5,height=scale*0.75,canvas=()=>{const c=d.createElement('canvas');c.width=width;c.height=height;const x=c.getContext('2d');x.fillStyle='#fff';x.fillRect(0,0,width,height);return x;};const x=canvas(),y=canvas(),z=canvas();x.drawImage(painted,-(3.5-vb.x)*scale,-(2.4-vb.y)*scale);y.drawImage(own,0,0,width,height);z.drawImage(plain,0,0,width,height);const p=x.getImageData(0,0,width,height).data,q=y.getImageData(0,0,width,height).data,o=z.getImageData(0,0,width,height).data;const ink=(data,k)=>data[k]+data[k+1]+data[k+2]<600;const N=new Uint8Array(width*height),B=new Uint8Array(width*height);let red=0,blue=0;for(let i=0;i<width*height;i++){N[i]=ink(p,i*4)?1:0;B[i]=ink(q,i*4)&&!ink(o,i*4)?1:0;if(B[i]){red+=q[i*4];blue+=q[i*4+2];}}const near=(from,to,reach)=>{let all=0,close=0,lo=Infinity,hi=-Infinity;for(let row=0;row<height;row++)for(let col=0;col<width;col++){if(!from[row*width+col])continue;all++;lo=Math.min(lo,col);hi=Math.max(hi,col);let found=false;for(let dy=-reach;dy<=reach&&!found;dy++)for(let dx=-3;dx<=3&&!found;dx++){const r=row+dy,c=col+dx;found=r>=0&&r<height&&c>=0&&c<width&&to[r*width+c]===1;}close+=found?1:0;}return{all,close:close/Math.max(1,all),lo,hi};};const reach=${browser === 'firefox' ? 12 : 3};return{reach,native:near(N,B,reach),browser:near(B,N,reach),rust:red>blue};})()`,
        );
        assert(
            grouped.native.all > 500 && grouped.browser.all > 300,
            `both drew the group's underline: ${JSON.stringify(grouped)}`,
        );
        assert(
            grouped.native.close >= 0.8 &&
                grouped.browser.close >= 0.8 &&
                grouped.rust &&
                Math.abs(grouped.native.lo - grouped.browser.lo) <= 6 &&
                Math.abs(grouped.native.hi - grouped.browser.hi) <= 6,
            `the group's underline where the browser draws it: ${JSON.stringify(grouped)}`,
        );
        console.log(`the time's group underline with ${browser}: ${JSON.stringify(grouped)}`);

        stage = "the board's face is the browser's elliptical radial gradient";
        // Its face (the first record), painted natively, against the browser's own rendering of
        // the file with its text and its frame's stroke removed: a radialGradient in the box's
        // units, on a box 147 by 72 an ellipse (elliptical radial gradients). The
        // colours at its centre and at a half and nine tenths of each radius, across, down and
        // along the diagonals, are the browser's within 6 in each channel; and half way out across
        // is the colour half way out down (an ellipse: a circle would be lighter down).
        const faceFile = (await fs.readFile('examples/resources/tide-sign.svg', 'utf8'))
            .replace(/<g [\s\S]*<\/g>/, '')
            .replace(' stroke="#1f3f5c" stroke-width="3"', '');
        const face = await b.evaluate(
            `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w.document,page=d.querySelector('svg.page'),source=[...d.querySelectorAll('svg[data-image]')][3].getAttribute('data-image').split(' ')[1],copy=page.cloneNode(true);let n=0;for(const e of copy.querySelectorAll('foreignObject,svg[data-image],rect,image,use,text,circle,ellipse,line,polyline,polygon,path')){const mine=e.localName==='path'&&(e.getAttribute('data-graphic')||'').startsWith('1 '+source+' ');const keep=mine&&n++===0;if(!keep&&!e.closest('clipPath,mask,defs'))e.remove();}const vb=page.viewBox.baseVal,scale=600;copy.setAttribute('width',vb.width*scale);copy.setAttribute('height',vb.height*scale);copy.setAttribute('xmlns','http://www.w3.org/2000/svg');const load=(src)=>new Promise((ok,bad)=>{const i=new w.Image();i.onload=()=>ok(i);i.onerror=bad;i.src=src;});const painted=await load('data:image/svg+xml;base64,'+w.btoa(unescape(encodeURIComponent(new w.XMLSerializer().serializeToString(copy)))));const own=await load('data:image/svg+xml;base64,'+${JSON.stringify(Buffer.from(faceFile).toString('base64'))});await new Promise((r)=>w.setTimeout(r,200));const width=scale*1.5,height=scale*0.75,a=d.createElement('canvas'),c=d.createElement('canvas');a.width=c.width=width;a.height=c.height=height;const x=a.getContext('2d'),y=c.getContext('2d');x.fillStyle=y.fillStyle='#fff';x.fillRect(0,0,width,height);y.fillRect(0,0,width,height);x.drawImage(painted,-(3.5-vb.x)*scale,-(2.4-vb.y)*scale);y.drawImage(own,0,0,width,height);const unit=width/150,at=(ctx,u,v)=>[...ctx.getImageData(Math.round(u*unit),Math.round(v*unit),1,1).data].slice(0,3);const points=[];for(const f of [0,0.5,0.9])for(const [dx,dy] of [[1,0],[0,1],[-1,0],[0,-1],[0.7071,0.7071],[-0.7071,-0.7071]])points.push([75+f*dx*73.5,37.5+f*dy*36]);return{points,native:points.map(([u,v])=>at(x,u,v)),browser:points.map(([u,v])=>at(y,u,v))};})()`,
        );
        let faceWorst = 0;
        face.points.forEach((point, i) =>
            face.native[i].forEach((v, c) => {
                faceWorst = Math.max(faceWorst, Math.abs(v - face.browser[i][c]));
            }),
        );
        assert(faceWorst <= 6, `the face is the browser's gradient: ${JSON.stringify(face)}`);
        // Points 6 and 7 are half way out across and down.
        for (const colours of [face.native, face.browser])
            colours[6].forEach((v, c) =>
                assert(Math.abs(v - colours[7][c]) <= 3, `an ellipse: ${JSON.stringify(face)}`),
            );
        assert(
            face.native[0][0] - face.native[12][0] > 30,
            `shaded from the centre out: ${JSON.stringify(face)}`,
        );
        console.log(`board face against ${browser}: worst channel ${faceWorst}`);

        stage = "the banner's letters take their own places, as the browser lays the file out";
        // Its frame's fill and stroke, then five runs: HARBOUR (x and rotate lists; white, and its
        // stroke a record of its own), the swell (dy), and the pilot's line going on in three runs,
        // the middle one italic. Then its text alone (every record after the frame's two),
        // painted natively, against the browser's own layout of the file, its Tinos given as fonts
        // of the file: ink masks at 600 pixels to the placed inch (the banner 1in wide), whose
        // overlap is 0.93 in Chrome and 0.95 in Firefox, HARBOUR outlined, and 0.67 when one is moved
        // by a single pixel.
        const banner = places[4];
        assert(Math.abs(banner.width / banner.height - 2) < 0.05, 'a 1in by 0.5in banner');
        assert.equal(banner.paths, 8, "the banner's records");
        const bannerFile = (await fs.readFile('examples/resources/harbour-banner.svg', 'utf8'))
            .replace(/<rect[^>]*\/>/, '')
            .replace(
                '<g ',
                `<style>@font-face{font-family:'Tinos';src:url(data:font/ttf;base64,${await fontData('Regular')})}@font-face{font-family:'Tinos';font-style:italic;src:url(data:font/ttf;base64,${await fontData('Italic')})}</style><g `,
            );
        const overlap = await b.evaluate(
            `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w.document,page=d.querySelector('svg.page'),source=[...d.querySelectorAll('svg[data-image]')][4].getAttribute('data-image').split(' ')[1],copy=page.cloneNode(true);let n=0;for(const e of copy.querySelectorAll('foreignObject,svg[data-image],rect,image,use,text,circle,ellipse,line,polyline,polygon,path')){const mine=e.localName==='path'&&(e.getAttribute('data-graphic')||'').startsWith('1 '+source+' ');const keep=mine&&n++>=2;if(!keep&&!e.closest('clipPath,mask,defs'))e.remove();}const vb=page.viewBox.baseVal,scale=600;copy.setAttribute('width',vb.width*scale);copy.setAttribute('height',vb.height*scale);copy.setAttribute('xmlns','http://www.w3.org/2000/svg');const load=(src)=>new Promise((ok,bad)=>{const i=new w.Image();i.onload=()=>ok(i);i.onerror=bad;i.src=src;});const painted=await load('data:image/svg+xml;base64,'+w.btoa(unescape(encodeURIComponent(new w.XMLSerializer().serializeToString(copy)))));const own=await load('data:image/svg+xml;base64,'+${JSON.stringify(Buffer.from(bannerFile).toString('base64'))});await new Promise((r)=>w.setTimeout(r,200));const width=scale,height=scale/2,a=d.createElement('canvas'),c=d.createElement('canvas');a.width=c.width=width;a.height=c.height=height;const x=a.getContext('2d'),y=c.getContext('2d');x.fillStyle=y.fillStyle='#fff';x.fillRect(0,0,width,height);y.fillRect(0,0,width,height);x.drawImage(painted,-(4.75-vb.x)*scale,-(1.25-vb.y)*scale);y.drawImage(own,0,0,width,height);const p=x.getImageData(0,0,width,height).data,q=y.getImageData(0,0,width,height).data;let both=0,either=0,inked=0;for(let k=0;k<p.length;k+=4){const s=p[k]+p[k+1]+p[k+2]<420,t=q[k]+q[k+1]+q[k+2]<420;both+=s&&t?1:0;either+=s||t?1:0;inked+=t?1:0;}return{overlap:both/either,inked:inked/(p.length/4)};})()`,
        );
        assert(
            overlap.inked > 0.03,
            `the browser drew the banner's words: ${JSON.stringify(overlap)}`,
        );
        assert(
            overlap.overlap > 0.85,
            `placed as the browser places them: ${JSON.stringify(overlap)}`,
        );
        console.log(`banner ink overlap with ${browser}: ${overlap.overlap.toFixed(3)}`);

        stage = "the arch's name follows its curve, as the browser sets the file's textPath";
        // Its rope's stroke, "SAFE HAVEN" spread to its textLength, the name on the arch (a textPath
        // centred at half its length), the motto's overline and the
        // motto bent along the rope (method="stretch", which browsers set upright, so it is left out
        // of the comparison with the rope). The name, painted natively, against the browser's own
        // layout of the file: ink masks at 600 pixels to the placed inch, above 0.75 overlap, and
        // the paint moved by whole pixels across [-2, 2] overlaps best within one pixel (1/600 inch)
        // of where it stands, the name letter-spaced: 0.928 in Chrome, best unmoved; 0.815 in
        // Firefox, best moved one pixel right (Firefox's own textPath stands a pixel from Chrome's).
        const arch = places[5];
        assert(Math.abs(arch.width / arch.height - 3) < 0.05, 'a 2.25in by 0.75in arch');
        assert.equal(arch.paths, 5, "the arch's records");
        const archSource = await fs.readFile('examples/resources/harbour-arch.svg', 'utf8');
        const archFile = archSource
            .replace(/<use[^>]*\/>/, '')
            .replace(/<text x="112.5"[\s\S]*?<\/text>/, '')
            .replace(/<text font-size="8"[\s\S]*?<\/text>/, '')
            .replace(
                '<g ',
                `<style>@font-face{font-family:'Tinos';src:url(data:font/ttf;base64,${await fontData('Regular')})}</style><g `,
            );
        const archOverlap = await b.evaluate(
            `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w.document,page=d.querySelector('svg.page'),source=[...d.querySelectorAll('svg[data-image]')][5].getAttribute('data-image').split(' ')[1],copy=page.cloneNode(true);for(const e of copy.querySelectorAll('foreignObject,svg[data-image],rect,image,use,text,circle,ellipse,line,polyline,polygon,path')){const keep=e.localName==='path'&&(e.getAttribute('data-graphic')||'').startsWith('1 '+source+' ')&&e.getAttribute('fill')==='#1f3f5c';if(!keep&&!e.closest('clipPath,mask,defs'))e.remove();}const vb=page.viewBox.baseVal,scale=600;copy.setAttribute('width',vb.width*scale);copy.setAttribute('height',vb.height*scale);copy.setAttribute('xmlns','http://www.w3.org/2000/svg');const load=(src)=>new Promise((ok,bad)=>{const i=new w.Image();i.onload=()=>ok(i);i.onerror=bad;i.src=src;});const painted=await load('data:image/svg+xml;base64,'+w.btoa(unescape(encodeURIComponent(new w.XMLSerializer().serializeToString(copy)))));const own=await load('data:image/svg+xml;base64,'+${JSON.stringify(Buffer.from(archFile).toString('base64'))});await new Promise((r)=>w.setTimeout(r,200));const width=scale*2.25,height=scale*0.75,a=d.createElement('canvas'),c=d.createElement('canvas');a.width=c.width=width;a.height=c.height=height;const x=a.getContext('2d'),y=c.getContext('2d');x.fillStyle=y.fillStyle='#fff';x.fillRect(0,0,width,height);y.fillRect(0,0,width,height);y.drawImage(own,0,0,width,height);const q=y.getImageData(0,0,width,height).data;const measure=(dx)=>{x.fillRect(0,0,width,height);x.drawImage(painted,-(3.5-vb.x)*scale+dx,-(0.25-vb.y)*scale);const p=x.getImageData(0,0,width,height).data;let both=0,either=0,inked=0;for(let k=0;k<p.length;k+=4){const s=p[k]+p[k+1]+p[k+2]<420,t=q[k]+q[k+1]+q[k+2]<420;both+=s&&t?1:0;either+=s||t?1:0;inked+=t?1:0;}return{overlap:both/either,inked:inked/(p.length/4)};};const shifts=[-2,-1,0,1,2].map((dx)=>measure(dx).overlap),own_=measure(0);return{overlap:own_.overlap,inked:own_.inked,shifts,best:shifts.indexOf(Math.max(...shifts))-2};})()`,
        );
        assert(
            archOverlap.inked > 0.02,
            `the browser drew the arch's name: ${JSON.stringify(archOverlap)}`,
        );
        assert(
            archOverlap.overlap > 0.75 && Math.abs(archOverlap.best) <= 1,
            `set along the arch as the browser sets it: ${JSON.stringify(archOverlap)}`,
        );
        console.log(
            `arch ink overlap with ${browser}: ${archOverlap.overlap.toFixed(3)}; moved -2 to 2 ` +
                `pixels ${archOverlap.shifts.map((v) => v.toFixed(3)).join(' ')}`,
        );

        stage = '"SAFE HAVEN" shades across its glyph cells as the browser shades it';
        // Its gradient, in its object's box units, runs across the box of its glyph cells (each
        // letter's advance wide, from the face's ascent to its descent): the painted words alone
        // (the paths filled with a gradient) against the browser's own rendering of the file with
        // only that line. Ink masks at 600 pixels to the placed inch overlap above 0.6, and the
        // mean colour of the ink in the line's left and right quarters is the browser's within 24
        // of 255 in each channel, sea blue at the left and sand at the right: 0.839 in Chrome and
        // 0.992 in Firefox, the colours within 1 of the browser's in both.
        const shoreFile = archSource
            .replace(/<use[^>]*\/>/, '')
            .replace(/<text font-size="15"[\s\S]*?<\/text>/, '')
            .replace(/<text font-size="8"[\s\S]*?<\/text>/, '')
            .replace(
                '<g ',
                `<style>@font-face{font-family:'Tinos';src:url(data:font/ttf;base64,${await fontData('Regular')})}</style><g `,
            );
        const shore = await b.evaluate(
            `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w.document,page=d.querySelector('svg.page'),source=[...d.querySelectorAll('svg[data-image]')][5].getAttribute('data-image').split(' ')[1],copy=page.cloneNode(true);for(const e of copy.querySelectorAll('foreignObject,svg[data-image],rect,image,use,text,circle,ellipse,line,polyline,polygon,path')){const keep=e.localName==='path'&&(e.getAttribute('data-graphic')||'').startsWith('1 '+source+' ')&&(e.getAttribute('fill')||'').startsWith('url(');if(!keep&&!e.closest('clipPath,mask,defs'))e.remove();}const vb=page.viewBox.baseVal,scale=600;copy.setAttribute('width',vb.width*scale);copy.setAttribute('height',vb.height*scale);copy.setAttribute('xmlns','http://www.w3.org/2000/svg');const load=(src)=>new Promise((ok,bad)=>{const i=new w.Image();i.onload=()=>ok(i);i.onerror=bad;i.src=src;});const painted=await load('data:image/svg+xml;base64,'+w.btoa(unescape(encodeURIComponent(new w.XMLSerializer().serializeToString(copy)))));const own=await load('data:image/svg+xml;base64,'+${JSON.stringify(Buffer.from(shoreFile).toString('base64'))});await new Promise((r)=>w.setTimeout(r,200));const width=scale*2.25,height=scale*0.15,a=d.createElement('canvas'),c=d.createElement('canvas');a.width=c.width=width;a.height=c.height=height;const x=a.getContext('2d'),y=c.getContext('2d');x.fillStyle=y.fillStyle='#fff';x.fillRect(0,0,width,height);y.fillRect(0,0,width,height);x.drawImage(painted,-(3.5-vb.x)*scale,-(0.25-vb.y)*scale);y.drawImage(own,0,0,width,scale*0.75);const p=x.getImageData(0,0,width,height).data,q=y.getImageData(0,0,width,height).data;let both=0,either=0,inked=0;const mean=[[0,0,0,0],[0,0,0,0],[0,0,0,0],[0,0,0,0]];for(let k=0;k<p.length;k+=4){const s=p[k]+p[k+1]+p[k+2]<420,t=q[k]+q[k+1]+q[k+2]<420;both+=s&&t?1:0;either+=s||t?1:0;inked+=t?1:0;const col=(k/4)%width,side=col<width*0.375?0:col>=width*0.625?1:-1;if(side>=0&&s&&t){for(let i=0;i<3;i++){mean[side][i]+=p[k+i];mean[side+2][i]+=q[k+i];}mean[side][3]++;mean[side+2][3]++;}}return{overlap:both/either,inked:inked/(p.length/4),colours:mean.map((m)=>m.slice(0,3).map((v)=>Math.round(v/Math.max(m[3],1))))};})()`,
        );
        assert(shore.inked > 0.01, `the browser drew "SAFE HAVEN": ${JSON.stringify(shore)}`);
        assert(shore.overlap > 0.6, `set as the browser sets it: ${JSON.stringify(shore)}`);
        const [paintedLeft, paintedRight, ownLeft, ownRight] = shore.colours;
        for (const [mine, theirs] of [
            [paintedLeft, ownLeft],
            [paintedRight, ownRight],
        ]) {
            assert(
                mine.every((v, i) => Math.abs(v - theirs[i]) <= 24),
                `shaded as the browser shades it: ${JSON.stringify(shore)}`,
            );
        }
        assert(
            paintedRight[0] - paintedLeft[0] > 40,
            `sea blue at the left, sand at the right: ${JSON.stringify(shore)}`,
        );
        console.log(`"SAFE HAVEN" with ${browser}: ${JSON.stringify(shore)}`);

        stage = "the motto's overline bends along the rope with its letters";
        // The overline (the first record in the motto's colour, drawn before it), painted
        // natively as one ribbon bent along the rope, against the browser's own overline of the
        // file's motto (its ink drawn with text-decoration and not without; browsers set
        // method="stretch" upright, each letter's line turned with it, so the lines agree where
        // the rope is nearly straight): at 600 pixels to the placed inch, ink masks each within
        // 3 pixels (half a unit) of the other in at least 80% of its pixels: native 1.0 and the
        // browser 0.865 in Chrome, 1.0 and 0.950 in Firefox.
        const mottoFile = archSource
            .replace(/<use[^>]*\/>/, '')
            .replace(/<text x="112.5"[\s\S]*?<\/text>/, '')
            .replace(/<text font-size="15"[\s\S]*?<\/text>/, '')
            .replace(
                '<g ',
                `<style>@font-face{font-family:'Tinos';font-style:italic;src:url(data:font/ttf;base64,${await fontData('Italic')})}</style><g `,
            );
        const motto = await b.evaluate(
            `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w.document,page=d.querySelector('svg.page'),source=[...d.querySelectorAll('svg[data-image]')][5].getAttribute('data-image').split(' ')[1],copy=page.cloneNode(true);let n=0;for(const e of copy.querySelectorAll('foreignObject,svg[data-image],rect,image,use,text,circle,ellipse,line,polyline,polygon,path')){const mine=e.localName==='path'&&(e.getAttribute('data-graphic')||'').startsWith('1 '+source+' ')&&e.getAttribute('fill')==='#7a1f1f';const keep=mine&&n===0;n+=mine?1:0;if(!keep&&!e.closest('clipPath,mask,defs'))e.remove();}const vb=page.viewBox.baseVal,scale=600;copy.setAttribute('width',vb.width*scale);copy.setAttribute('height',vb.height*scale);copy.setAttribute('xmlns','http://www.w3.org/2000/svg');const load=(src)=>new Promise((ok,bad)=>{const i=new w.Image();i.onload=()=>ok(i);i.onerror=bad;i.src=src;});const painted=await load('data:image/svg+xml;base64,'+w.btoa(unescape(encodeURIComponent(new w.XMLSerializer().serializeToString(copy))))),own=await load('data:image/svg+xml;base64,'+${JSON.stringify(Buffer.from(mottoFile).toString('base64'))}),plain=await load('data:image/svg+xml;base64,'+${JSON.stringify(Buffer.from(mottoFile.replace(' text-decoration="overline"', '')).toString('base64'))});await new Promise((r)=>w.setTimeout(r,200));const width=scale*2.25,height=scale*0.75,canvas=()=>{const c=d.createElement('canvas');c.width=width;c.height=height;const x=c.getContext('2d');x.fillStyle='#fff';x.fillRect(0,0,width,height);return x;};const x=canvas(),y=canvas(),z=canvas();x.drawImage(painted,-(3.5-vb.x)*scale,-(0.25-vb.y)*scale);y.drawImage(own,0,0,width,height);z.drawImage(plain,0,0,width,height);const p=x.getImageData(0,0,width,height).data,q=y.getImageData(0,0,width,height).data,o=z.getImageData(0,0,width,height).data;const ink=(data,k)=>data[k]+data[k+1]+data[k+2]<600;const N=new Uint8Array(width*height),B=new Uint8Array(width*height);for(let i=0;i<width*height;i++){N[i]=ink(p,i*4)?1:0;B[i]=ink(q,i*4)&&!ink(o,i*4)?1:0;}const near=(from,to)=>{let all=0,close=0;for(let row=0;row<height;row++)for(let col=0;col<width;col++){if(!from[row*width+col])continue;all++;let found=false;for(let dy=-3;dy<=3&&!found;dy++)for(let dx=-3;dx<=3&&!found;dx++){const r=row+dy,c=col+dx;found=r>=0&&r<height&&c>=0&&c<width&&to[r*width+c]===1;}close+=found?1:0;}return{all,close:close/Math.max(1,all)};};return{native:near(N,B),browser:near(B,N)};})()`,
        );
        assert(
            motto.native.all > 500 && motto.browser.all > 500,
            `both drew the motto's overline: ${JSON.stringify(motto)}`,
        );
        assert(
            motto.native.close >= 0.8 && motto.browser.close >= 0.8,
            `bent along the rope where the browser draws it: ${JSON.stringify(motto)}`,
        );
        console.log(`motto's overline with ${browser}: ${JSON.stringify(motto)}`);

        stage = 'a run whose face the document does not declare is refused at its image';
        // The second \\font renamed Tinosx: Tinos has no italic face, so the italic line has none.
        const before = await source();
        const italic = before.indexOf(
            '\\font("Tinos", file: "mixed-publication/fonts/Tinos-Italic.ttf"',
        );
        assert(italic > 0);
        const at = italic + '\\font("Tinos'.length;
        await openSourcePane(b);
        await caretAtOffset(b, at);
        await b.type('x');
        const renamed = before.slice(0, at) + 'x' + before.slice(at);
        const seen = async () =>
            JSON.stringify({
                source: (await source()).slice(italic - 80, italic + 80),
                problems: await b.evaluate(
                    `document.querySelector(${jsHook('problems.list')})?.textContent??null`,
                ),
                status: (await state()).renderStatus,
                focus: await b.evaluate('document.activeElement?.className??null'),
            });
        try {
            await b.wait(async () => (await source()) === renamed);
        } catch (error) {
            throw Error(`${error.message}: the family was not renamed: ${await seen()}`);
        }
        try {
            await b.wait(() =>
                b.evaluate(
                    `/this SVG has text a placed SVG cannot set/i.test(document.querySelector(${jsHook('problems.list')}).textContent)`,
                ),
            );
        } catch (error) {
            throw Error(`${error.message}: no refusal in the problem list: ${await seen()}`);
        }
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === before);
        await ready();
        assert.equal((await state()).renderStatus, 0);
        assert.deepEqual(b.errors, []);
        console.log(
            'PASS placed SVG: the Placed SVG example opens; each drawing is native paint in its ' +
                "place, as the browser renders the file, never the file's own bytes; the Crop " +
                "tool shows the whole drawing faintly behind its window; the cartouche's text " +
                'is set in the declared Tinos as outlines, and refused at its image without its face; ' +
                "the tide board's port name is set twice by tref; the banner's letters take " +
                'their own places as the browser lays the file out',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
