// JPEG images in the running editor. The JPEG images example opens from the gallery with its five
// files (a baseline colour, a progressive grey, an Adobe CMYK, one stored on its side with an EXIF
// orientation and one in Adobe RGB with its profile): its source is the example's bytes, and each
// image in the preview is the file's exact bytes as image/jpeg, which the browser decodes at 480
// by 300 pixels as shown with the picture's colours (the sun's yellow, the grey's luminance), the
// wide one through its profile. The preview checks that its paint markup admits them. The turned
// one's preview (its matrix, with the browser's own turning off) equals the browser turning it
// itself, pixel for pixel; one of the user's lands upright. The PNG forms example then opens with
// its grey, palette, 16-bit, interlaced, palette-with-tRNS and linear files, each painted as its
// exact bytes as image/png, the linear one decoded by its gamma; a PNG whose colour profile cannot
// be used is refused at placement naming why, and an interlaced one of the user's lands. The TIFF
// images example then opens with its RGB, 16-bit CMYK and transparent files, each painted as the
// engine's PNG of it (browsers show no TIFF) at the file's pixels with the picture's colours; a
// TIFF of the user's lands stored under images/ as .tif, one holding JPEG data is refused at
// placement naming why, and a project whose TIFF's data is damaged opens with Dependencies naming
// it refused and offering Replace from file… but not Convert to PNG.
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { clickExample, queriesQuiet, withEditorBrowser } from './editor_browser_driver.mjs';
import os from 'node:os';
import zlib from 'node:zlib';
import { createHash } from 'node:crypto';
import { decodeProject, encodeProject } from '../apps/editor/host/project.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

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
const example = await fs.readFile('examples/jpeg-images.litryn', 'utf8');
const files = await Promise.all(
    ['harbour', 'harbour-grey', 'harbour-cmyk', 'harbour-turned', 'harbour-wide'].map((name) =>
        fs.readFile(`examples/resources/${name}.jpg`),
    ),
);
const pngNames = [
    'river-grey',
    'river-palette',
    'river-16bit',
    'river-interlaced',
    'star-palette',
    'river-linear',
];
const pngExample = await fs.readFile('examples/png-forms.litryn', 'utf8');
const tiffExample = await fs.readFile('examples/tiff-images.litryn', 'utf8');
const starTiff = await fs.readFile('examples/resources/star.tif');
const pngFiles = await Promise.all(
    pngNames.map((name) => fs.readFile(`examples/resources/${name}.png`)),
);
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
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.matches(':disabled')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };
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

        stage = 'the JPEG images example opens with its five files';
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await clickExample(b, 'JPEG images');
        await b.wait(async () => (await source()) === example);
        await ready();
        const now = await state();
        assert.equal(now.renderStatus, 0, now.diagnostic);

        stage = 'each image is its file, as image/jpeg, decoded by the browser';
        const images = await b.evaluate(
            `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w.document,out=[];for(const u of d.querySelectorAll('svg[data-image] > use')){const href=d.getElementById(u.getAttribute('href').slice(1)).querySelector('image').getAttribute('href'),i=new w.Image();i.src=href;await i.decode();const c=d.createElement('canvas');c.width=i.naturalWidth;c.height=i.naturalHeight;const x=c.getContext('2d');x.drawImage(i,0,0);out.push({prefix:href.slice(0,23),data:href.slice(23),width:i.naturalWidth,height:i.naturalHeight,sun:[...x.getImageData(340,110,1,1).data],sea:[...x.getImageData(20,280,1,1).data]});}return out;})()`,
        );
        assert.equal(images.length, 5);
        for (const [i, image] of images.entries()) {
            assert.equal(image.prefix, 'data:image/jpeg;base64,');
            assert(
                files.some((file) => file.toString('base64') === image.data),
                `image ${i} is one of the example's files, exactly`,
            );
            assert.equal(image.width, 480);
            assert.equal(image.height, 300);
        }
        const near = (pixel, rgb, tolerance) =>
            rgb.every((v, k) => Math.abs(pixel[k] - v) <= tolerance);
        const byFile = (file) => images.find((image) => image.data === file.toString('base64'));
        // The sun is (255, 214, 120) in the colour and CMYK files, the turned one as shown and the
        // wide one through its profile; grey keeps its luminance.
        assert(near(byFile(files[0]).sun, [255, 214, 120], 24), JSON.stringify(byFile(files[0])));
        assert(near(byFile(files[3]).sun, [255, 214, 120], 24), JSON.stringify(byFile(files[3])));
        assert(near(byFile(files[4]).sun, [255, 214, 120], 24), JSON.stringify(byFile(files[4])));
        assert(
            near(byFile(files[4]).sea, byFile(files[0]).sea, 16),
            JSON.stringify(byFile(files[4])),
        );
        assert(near(byFile(files[2]).sun, [255, 214, 120], 40), JSON.stringify(byFile(files[2])));
        const grey = byFile(files[1]).sun;
        assert(grey[0] === grey[1] && grey[1] === grey[2] && Math.abs(grey[0] - 214) <= 24);
        assert(byFile(files[0]).sea[2] > byFile(files[0]).sea[0], 'the sea is blue');
        stage = "the turned JPEG's matrix equals the browser's own turning";
        // The preview's placement (its <use>'s matrix over its file's one definition, an <image>
        // with image-orientation:none) drawn alone, and the same file drawn by the browser's own
        // EXIF turning into the same 480 by 300: alike.
        const oracle = await b.evaluate(
            `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w.document;const picture=(u)=>d.getElementById(u.getAttribute('href').slice(1)).querySelector('image');const u=[...d.querySelectorAll('svg[data-image] > use')].find(i=>picture(i).getAttribute('href').endsWith(${JSON.stringify(files[3].toString('base64').slice(-40))}));if(!u)return{error:'no turned image'};const e=picture(u);const t=/matrix\\(([^)]*)\\)/.exec(u.getAttribute('transform')||'');if(!t)return{error:'no matrix'};if(e.getAttribute('style')!=='image-orientation:none')return{error:'no image-orientation:none'};const[a,b,c,dd]=t[1].split(' ').map(Number);const W=Number(u.getAttribute('width')),H=Number(u.getAttribute('height'));const across=Math.abs(a)*W+Math.abs(c)*H,k=480/across;const ex=-Math.min(0,a*W*k)-Math.min(0,c*H*k),ey=-Math.min(0,b*W*k)-Math.min(0,dd*H*k);const href=e.getAttribute('href');const svg=(inner)=>'data:image/svg+xml;base64,'+btoa('<svg xmlns="http://www.w3.org/2000/svg" width="480" height="300" viewBox="0 0 480 300">'+inner+'</svg>');const ours=svg('<image x="0" y="0" width="'+W*k+'" height="'+H*k+'" transform="matrix('+[a,b,c,dd,ex,ey].join(' ')+')" style="image-orientation:none" preserveAspectRatio="none" href="'+href+'"/>');const theirs=svg('<image x="0" y="0" width="480" height="300" preserveAspectRatio="none" href="'+href+'"/>');const draw=async(src)=>{const i=new w.Image();i.src=src;await i.decode();const c=d.createElement('canvas');c.width=480;c.height=300;const x=c.getContext('2d');x.drawImage(i,0,0);return x.getImageData(0,0,480,300).data;};const p=await draw(ours),q=await draw(theirs);let sum=0,most=0;for(let i=0;i<p.length;i++){const v=Math.abs(p[i]-q[i]);sum+=v;most=Math.max(most,v);}return{turn:[a,b,c,dd],mean:sum/p.length,most,opaque:p[3],computed:w.getComputedStyle(e).imageOrientation};})()`,
        );
        assert(!oracle.error, oracle.error);
        assert.deepEqual(oracle.turn, [0, 1, -1, 0], JSON.stringify(oracle));
        assert(oracle.opaque === 255 && oracle.mean < 2, JSON.stringify(oracle));
        // The definition's <image> has the browser's turning off where it stands, not only alone.
        assert.equal(oracle.computed, 'none', JSON.stringify(oracle));

        stage = "a photo of the user's stored on its side lands upright";
        const scratch = temporaryDirectory('litryn-jpeg-');
        // The example's turned harbour with a trailer after its image: new bytes.
        const side = path.join(scratch, 'side.jpg');
        await fs.writeFile(side, Buffer.concat([files[3], Buffer.from('trailer')]));
        const pagePoint = (x, y) =>
            b.evaluate(
                // A page's SVG user unit is the inch: a point in its top margin, scrolled into view.
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelector('svg.page'),at=()=>{const p=s.createSVGPoint();p.x=${x};p.y=${y};return p.matrixTransform(s.getScreenCTM());};let q=at();const h=f.clientHeight,w=f.clientWidth;if(q.y<40||q.y>h-40||q.x<20||q.x>w-20){f.contentWindow.scrollBy(q.x<20||q.x>w-20?q.x-w/2:0,q.y-h/2);q=at();}const r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y};})()`,
            );
        const placeAt = async (file, at = [5.5, 0.4]) => {
            await b.files(hook('image.place-file'), [file]);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('tool.image')}).getAttribute("aria-pressed")==="true"`,
                ),
            );
            await queriesQuiet(b);
            const point = await pagePoint(...at);
            await b.click(point.x, point.y);
        };
        const imageCount = (text) => text.split(String.raw`\image(`).length - 1;
        const landed = async (count) => {
            try {
                await b.wait(async () => imageCount(await source()) === count + 1);
            } catch (error) {
                const said = await b.evaluate(
                    `document.querySelector(${jsHook('canvas.error')})?.textContent ?? ''`,
                );
                error.message += ` (the editor said: ${said})`;
                throw error;
            }
            await ready();
        };
        const sides = imageCount(await source());
        // In the margin above the harbour, so the whole picture is on the page.
        await placeAt(side, [0.3, 0.1]);
        await landed(sides);
        // Each turned picture's box as painted: its own box's corners through its screen matrix
        // (Firefox's client rectangle for a transformed <use> is not its painted one).
        const upright = await b.evaluate(
            `(()=>{const d=document.querySelector(${jsHook('preview.frame')}).contentDocument;return [...d.querySelectorAll('svg[data-image] > use')].filter(i=>i.getAttribute('transform')).map(i=>{const m=i.getScreenCTM(),x=+i.getAttribute('x'),y=+i.getAttribute('y'),w=+i.getAttribute('width'),h=+i.getAttribute('height'),p=[[x,y],[x+w,y],[x,y+h],[x+w,y+h]].map(([px,py])=>new DOMPoint(px,py).matrixTransform(m)),xs=p.map(q=>q.x),ys=p.map(q=>q.y);return [Math.max(...xs)-Math.min(...xs),Math.max(...ys)-Math.min(...ys)];});})()`,
        );
        // The example's and the user's: each shown wider than tall, 480 by 300 as shown.
        assert.equal(upright.length, 2, JSON.stringify(upright));
        for (const [width, height] of upright)
            assert(Math.abs(width / height - 1.6) < 0.02, JSON.stringify(upright));
        const sided = await state();
        assert.equal(sided.renderStatus, 0, sided.diagnostic);

        // A JPEG cut short, placed with the image tool, is refused naming its problem (3215),
        // and the source is unchanged.
        stage = 'a JPEG cut short is refused, naming why';
        const cut = path.join(scratch, 'cut.jpg');
        await fs.writeFile(cut, files[0].subarray(0, files[0].length - 200));
        const before = await source();
        await placeAt(cut);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('canvas.error')}).textContent.includes("Image refused: This image's file ends before its picture does")`,
            ),
        );
        assert.equal(await source(), before, 'the refused file changes no source');

        // The refusal changed nothing, so the preview it retired comes back: an image placed
        // next lands, in the same document.
        stage = 'an image placed right after a refused one lands';
        await b.evaluate(`document.querySelector(${jsHook('canvas.error')}).textContent=''`);
        await placeAt(side, [0.3, 0.1]);
        await landed(imageCount(before));

        // A project whose photo was cut short on disk: it opens, refused at the image. The
        // Dependencies list says the bytes changed; accepting them shows the refusal, and Repair
        // image… saves a new JPEG from what the browser decodes, trimmed, and points the image
        // at it in one Undo step, the original kept.
        stage = 'a project holding a JPEG cut short opens, and Repair image… mends it';
        await fs.rm(b.downloadDir, { recursive: true, force: true });
        await fs.mkdir(b.downloadDir);
        await click(hook('file.save-project'));
        const savedProject = async () => {
            const name = (await fs.readdir(b.downloadDir)).find((n) =>
                n.endsWith('.litryn-project'),
            );
            if (!name) return null;
            try {
                return await decodeProject(await fs.readFile(path.join(b.downloadDir, name)));
            } catch {
                return null;
            }
        };
        await b.wait(async () => !!(await savedProject()));
        const project = await savedProject();
        const manifest = JSON.parse(project.entries.get('project.json'));
        const kept = manifest.assets.find((a) => a.source === 'resources/harbour.jpg');
        const cutShort = files[0].subarray(0, Math.floor(files[0].length * 0.6));
        const cutSha = createHash('sha256').update(cutShort).digest('hex');
        project.entries.delete(kept.path);
        kept.path = kept.path.replace(kept.sha256, cutSha);
        kept.sha256 = cutSha;
        kept.size = cutShort.length;
        manifest.assets.sort((x, y) => (x.path < y.path ? -1 : x.path > y.path ? 1 : 0));
        project.entries.set(kept.path, cutShort);
        project.entries.set('project.json', Buffer.from(JSON.stringify(manifest, null, 2) + '\n'));
        const broken = path.join(scratch, 'broken.litryn-project');
        await fs.writeFile(broken, await encodeProject(project));
        const beforeBroken = await state();
        await b.files(hook('file.open-input'), [broken]);
        await b.wait(async () => (await state()).document !== beforeBroken.document);
        const panel = () =>
            b.evaluate(`document.querySelector(${jsHook('dependencies.list')}).textContent`);
        const press = (row, label) =>
            b.evaluate(
                `[...document.querySelectorAll(${JSON.stringify(`${hook('dependencies.list')} [data-project-file="${row}"] button`)})].find((e)=>e.textContent===${JSON.stringify(label)}).click()`,
            );
        await click(hook('file.dependencies'));
        await b.wait(async () => /Changed on disk/.test(await panel()));
        await press('resources/harbour.jpg', 'Accept the changed file');
        await b.wait(async () => (await source()).includes(cutSha));
        await click(hook('file.dependencies'));
        await b.wait(async () =>
            /Refused: This image's file ends before its picture does/.test(await panel()),
        );
        await press('resources/harbour.jpg', 'Repair image…');
        await b.wait(() =>
            b.evaluate(`!!document.querySelector(${jsHook('image-copy.dialog')})?.open`),
        );
        const offered = await b.evaluate(
            `(()=>{const l=document.querySelector(${jsHook('image-copy.trim')}).parentElement;return{trim:!l.hidden&&document.querySelector(${jsHook('image-copy.trim')}).checked,size:document.querySelector(${jsHook('image-copy.size')}).textContent}})()`,
        );
        assert(offered.trim, 'the missing rows are offered as a trim: ' + JSON.stringify(offered));
        // Save copy encodes the copy before it sends the repair, so the wait is for the harbour's
        // own image naming its copy: the project's other images were under images/ already.
        const unrepaired = await source();
        const repairedHarbour =
            /\\image\("images\/([0-9a-f]{64})\.jpg", x: 1in, y: 0\.75in, width: 4in,\s*sha256: "([0-9a-f]{64})"\)/;
        await b.evaluate(`document.querySelector(${jsHook('image-copy.save')}).click()`);
        await b.wait(async () => repairedHarbour.test(await source()));
        await ready();
        const repaired = await source();
        const named = repairedHarbour.exec(repaired);
        assert(named, repaired);
        // The repair commits once: it points the one image at its copy and adds none.
        assert.equal(imageCount(repaired), imageCount(unrepaired), repaired);
        assert(!repaired.includes('"resources/harbour.jpg"'), repaired);
        assert.equal(named[2], named[1], 'the copy is named by its digest');
        assert.equal((await state()).renderStatus, 0, 'the engine admits the browser-made JPEG');
        await b.evaluate(`document.querySelector(${jsHook('dependencies.close')}).click()`);
        // Firefox reports the cut file its <img> decoded as a console error: the file's, expected.
        for (let i = b.errors.length; i-- > 0; )
            if (JSON.stringify(b.errors[i]).includes('Image corrupt or truncated'))
                b.errors.splice(i, 1);
        // One Undo step points the image back at the original, kept in the project. Each press
        // waits for its control to be enabled, as a person's would: the host's source changes
        // before the editor adopts Undo's reply and enables Redo, and a script's click on a
        // disabled control does nothing (Firefox under load lost Redo so).
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()).includes('"resources/harbour.jpg"'));
        await click(hook('edit.redo'));
        await b.wait(async () => (await source()) === repaired);
        await ready();

        // Convert on place: a BMP (no engine format) is offered as a PNG copy, which the image
        // tool then places, stored under images/ by its digest, with the BMP's very pixels.
        stage = 'a BMP placed with the image tool is converted to PNG';
        {
            const [w, h] = [4, 3];
            const stride = Math.ceil((w * 3) / 4) * 4;
            const bmp = Buffer.alloc(54 + stride * h);
            bmp.write('BM', 0, 'latin1');
            bmp.writeUInt32LE(bmp.length, 2);
            bmp.writeUInt32LE(54, 10);
            bmp.writeUInt32LE(40, 14);
            bmp.writeInt32LE(w, 18);
            bmp.writeInt32LE(h, 22);
            bmp.writeUInt16LE(1, 26);
            bmp.writeUInt16LE(24, 28);
            bmp.writeUInt32LE(stride * h, 34);
            // Bottom-up rows of BGR: red, green, blue, white across; each row darker upward.
            const colours = [
                [255, 0, 0],
                [0, 255, 0],
                [0, 0, 255],
                [255, 255, 255],
            ];
            for (let y = 0; y < h; ++y)
                for (let x = 0; x < w; ++x) {
                    const [r, g, bl] = colours[x].map((c) => c >> y);
                    bmp.set([bl, g, r], 54 + y * stride + x * 3);
                }
            const bmpPath = path.join(scratch, 'tiles.bmp');
            await fs.writeFile(bmpPath, bmp);
            const placedBefore = imageCount(await source());
            await b.files(hook('image.place-file'), [bmpPath]);
            await b.wait(() =>
                b.evaluate(`!!document.querySelector(${jsHook('image-copy.dialog')})?.open`),
            );
            await b.evaluate(`document.querySelector(${jsHook('image-copy.save')}).click()`);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('tool.image')}).getAttribute("aria-pressed")==="true"`,
                ),
            );
            await queriesQuiet(b);
            const point = await pagePoint(5.5, 0.4);
            await b.click(point.x, point.y);
            await landed(placedBefore);
            const placedSource = await source();
            const converted = /\\image\(\s*"(images\/[0-9a-f]{64}\.png)"/.exec(placedSource);
            assert(converted, placedSource);
            const pixels = await b.evaluate(
                `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w.document;const u=[...d.querySelectorAll('symbol image')].map(i=>i.getAttribute('href')).find(h=>h.startsWith('data:image/png')&&h.length<2000);const i=new w.Image();i.src=u;await i.decode();const c=d.createElement('canvas');c.width=i.naturalWidth;c.height=i.naturalHeight;const x=c.getContext('2d');x.drawImage(i,0,0);return {w:c.width,h:c.height,top:[...x.getImageData(0,0,4,1).data],bottom:[...x.getImageData(0,2,4,1).data]};})()`,
            );
            assert.equal(pixels.w, 4);
            assert.equal(pixels.h, 3);
            // The BMP's top row is its last stored, darkest (>> 2); its bottom row its first.
            assert.deepEqual(
                pixels.bottom,
                [255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255],
            );
            assert.deepEqual(
                pixels.top,
                [63, 0, 0, 255, 0, 63, 0, 255, 0, 0, 63, 255, 63, 63, 63, 255],
            );
            await ready();
        }

        // Replace converts as Place does: the same BMP chosen for the repaired JPEG is offered as a
        // PNG copy, stored under images/ by its digest (the placed copy's: the same pixels), and
        // the \\image naming the JPEG names it, in one Undo step.
        stage = 'a BMP chosen to replace an image is converted to PNG';
        {
            const before = await source();
            const jpeg = /\\image\("(images\/[0-9a-f]{64}\.jpg)"/.exec(before)?.[1];
            const png = /\\image\(\s*"(images\/[0-9a-f]{64}\.png)"/.exec(before)?.[1];
            assert(jpeg && png, before);
            await click(hook('file.dependencies'));
            await b.wait(async () => (await panel()).includes(jpeg));
            await b.evaluate(
                `(()=>{document.querySelector(${jsHook('dependencies.file')}).click=()=>{};[...document.querySelectorAll(${JSON.stringify(`${hook('dependencies.list')} [data-project-file="${jpeg}"] button`)})].find((e)=>e.textContent==='Replace from file…').click()})()`,
            );
            assert.match(
                await b.evaluate(`document.querySelector(${jsHook('dependencies.file')}).accept`),
                /\.bmp/,
            );
            await b.files(hook('dependencies.file'), [path.join(scratch, 'tiles.bmp')]);
            await b.wait(() =>
                b.evaluate(`!!document.querySelector(${jsHook('image-copy.dialog')})?.open`),
            );
            await b.evaluate(`document.querySelector(${jsHook('image-copy.save')}).click()`);
            await b.wait(async () => !(await source()).includes(jpeg));
            await ready();
            const replaced = await source();
            assert.equal(replaced.split(`"${png}"`).length - 1, 2, replaced);
            assert.equal((await state()).renderStatus, 0, 'the engine admits the converted copy');
            // The same open list must show both placements and the new minimum ppi.
            const rowText = () =>
                b.evaluate(
                    `document.querySelector(${JSON.stringify(hook('dependencies.list') + ' [data-project-file="' + png + '"]')})?.textContent ?? ''`,
                );
            await b.wait(async () => /Placed 2 times, \d+ ppi as placed/.test(await rowText()));
            await b.evaluate(`document.querySelector(${jsHook('dependencies.close')}).click()`);
        }

        stage = 'the PNG forms example opens, each PNG its exact file';
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await clickExample(b, 'PNG forms');
        await b.wait(async () => (await source()) === pngExample);
        await ready();
        const formed = await state();
        assert.equal(formed.renderStatus, 0, formed.diagnostic);
        const pngs = await b.evaluate(
            `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w.document,out=[];for(const u of d.querySelectorAll('svg[data-image] > use')){const href=d.getElementById(u.getAttribute('href').slice(1)).querySelector('image').getAttribute('href'),i=new w.Image();i.src=href;await i.decode();const c=d.createElement('canvas');c.width=i.naturalWidth;c.height=i.naturalHeight;const x=c.getContext('2d');x.drawImage(i,0,0);out.push({prefix:href.slice(0,22),data:href.slice(22),width:i.naturalWidth,height:i.naturalHeight,corner:[...x.getImageData(0,0,1,1).data]});}return out;})()`,
        );
        assert.equal(pngs.length, 6);
        for (const [k, file] of pngFiles.entries()) {
            const image = pngs.find((p) => p.data === file.toString('base64'));
            assert(image, `${pngNames[k]} paints as its exact file`);
            assert.equal(image.prefix, 'data:image/png;base64,');
            const star = pngNames[k] === 'star-palette';
            assert.deepEqual([image.width, image.height], star ? [160, 160] : [320, 200]);
            // The star's tRNS makes its corner clear; the grey river's corner is grey.
            if (star) assert.equal(image.corner[3], 0, JSON.stringify(image));
            if (k === 0) assert(image.corner[0] === image.corner[1] && image.corner[3] === 255);
        }
        // The linear river, decoded by its gAMA of 1.0, shows the 16-bit river's paper colour,
        // not its darker stored samples (Firefox approximates a gAMA alone, so within 10).
        const corner = (name) =>
            pngs.find((p) => p.data === pngFiles[pngNames.indexOf(name)].toString('base64')).corner;
        assert(
            corner('river-linear').every((v, k) => Math.abs(v - corner('river-16bit')[k]) <= 10),
            JSON.stringify([corner('river-linear'), corner('river-16bit')]),
        );

        stage = "an interlaced PNG of the user's lands";
        const mine = path.join(scratch, 'mine.png');
        // The example's interlaced river with a text chunk of its own: new bytes, read for nothing.
        const note = Buffer.from('Comment\0mine', 'latin1');
        const noteHead = Buffer.alloc(8);
        noteHead.writeUInt32BE(note.length);
        noteHead.write('tEXt', 4, 'latin1');
        const noteCrc = Buffer.alloc(4);
        noteCrc.writeUInt32BE(zlib.crc32(Buffer.concat([noteHead.subarray(4), note])));
        const interlaced = pngFiles[3];
        await fs.writeFile(
            mine,
            Buffer.concat([
                interlaced.subarray(0, 33),
                noteHead,
                note,
                noteCrc,
                interlaced.subarray(33),
            ]),
        );
        // A refused file leaves its message; this placement's outcome is its own.
        await b.evaluate(`document.querySelector(${jsHook('canvas.error')}).textContent=''`);
        // Top left in the margin above the rivers, so the whole picture is on the page.
        const count = imageCount(await source());
        await placeAt(mine, [0.5, 0.2]);
        // One more image, its file stored under images/ by its bytes.
        await landed(count);
        const placed = await state();
        assert.equal(placed.renderStatus, 0, placed.diagnostic);
        stage = 'a PNG whose colour profile cannot be used is refused, naming why';
        const greyPng = pngFiles[0];
        // An iCCP of 40 zero bytes: no ICC profile, refused 3093.
        const profile = Buffer.concat([
            Buffer.from('display\0\0', 'latin1'),
            zlib.deflateSync(Buffer.alloc(40)),
        ]);
        const head = Buffer.alloc(8);
        head.writeUInt32BE(profile.length);
        head.write('iCCP', 4, 'latin1');
        const crc = Buffer.alloc(4);
        crc.writeUInt32BE(zlib.crc32(Buffer.concat([head.subarray(4), profile])));
        const profiled = path.join(scratch, 'profiled.png');
        await fs.writeFile(
            profiled,
            Buffer.concat([greyPng.subarray(0, 33), head, profile, crc, greyPng.subarray(33)]),
        );
        const unprofiled = await source();
        await b.evaluate(`document.querySelector(${jsHook('canvas.error')}).textContent=''`);
        await placeAt(profiled);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('canvas.error')}).textContent.includes("Image refused: This image's embedded colour profile cannot be used")`,
            ),
        );
        assert.equal(await source(), unprofiled, 'the refused file changes no source');

        stage = 'the TIFF images example opens, each TIFF painted as its PNG';
        await b.evaluate(`document.querySelector(${jsHook('canvas.error')}).textContent=''`);
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await clickExample(b, 'TIFF images');
        await b.wait(async () => (await source()) === tiffExample);
        await ready();
        const tiffed = await state();
        assert.equal(tiffed.renderStatus, 0, tiffed.diagnostic);
        const tiffs = await b.evaluate(
            `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,d=w.document,out=[];for(const u of d.querySelectorAll('svg[data-image] > use')){const href=d.getElementById(u.getAttribute('href').slice(1)).querySelector('image').getAttribute('href'),i=new w.Image();i.src=href;await i.decode();const c=d.createElement('canvas');c.width=i.naturalWidth;c.height=i.naturalHeight;const x=c.getContext('2d');x.drawImage(i,0,0);const at=(u,v)=>[...x.getImageData(Math.floor(c.width*u),Math.floor(c.height*v),1,1).data];out.push({prefix:href.slice(0,22),width:i.naturalWidth,height:i.naturalHeight,sun:at(340/480,110/300),sea:at(20/480,280/300),corner:at(0,0),middle:at(0.5,0.5)});}return out;})()`,
        );
        // Three placements, each an engine-made PNG (no image/tiff reaches the browser).
        assert.equal(tiffs.length, 3, JSON.stringify(tiffs));
        for (const t of tiffs) assert.equal(t.prefix, 'data:image/png;base64,');
        const sized = (w, h) => tiffs.find((t) => t.width === w && t.height === h);
        const rgb = sized(480, 300),
            cmyk = sized(320, 200),
            starred = sized(160, 160);
        assert(rgb && cmyk && starred, JSON.stringify(tiffs));
        // The RGB harbour's sun is the JPEG's (255, 214, 120), the CMYK one's within a CMYK round
        // trip, the sea blue in both; the star is clear at its corner and opaque at its centre.
        assert(near(rgb.sun, [255, 214, 120], 24), JSON.stringify(rgb));
        assert(near(cmyk.sun, [255, 214, 120], 48), JSON.stringify(cmyk));
        assert(rgb.sea[2] > rgb.sea[0] && cmyk.sea[2] > cmyk.sea[0], 'the sea is blue');
        assert(starred.corner[3] === 0 && starred.middle[3] === 255, JSON.stringify(starred));

        stage = 'a TIFF holding JPEG data is refused, naming why';
        const scanned = path.join(scratch, 'scanned.tif');
        await fs.copyFile('tests/tiff/refused-jpeg.tif', scanned);
        const unscanned = await source();
        await b.evaluate(`document.querySelector(${jsHook('canvas.error')}).textContent=''`);
        await placeAt(scanned);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('canvas.error')}).textContent.includes("Image refused: This TIFF holds JPEG-compressed data")`,
            ),
        );
        assert.equal(await source(), unscanned, 'the refused TIFF changes no source');

        // The refusal changed nothing; a TIFF placed next lands and the preview is current again.
        stage = "a TIFF of the user's lands, stored as .tif";
        await b.evaluate(`document.querySelector(${jsHook('canvas.error')}).textContent=''`);
        const tiled = path.join(scratch, 'tiles.tif');
        await fs.copyFile('tests/tiff/rgba16-packbits-tiles.tif', tiled);
        const tiffCount = imageCount(await source());
        await placeAt(tiled, [0.3, 0.1]);
        await landed(tiffCount);
        assert(/\\image\(\s*"images\/[0-9a-f]{64}\.tif"/.test(await source()), await source());
        assert.equal((await state()).renderStatus, 0);

        // A project whose star's data is damaged on disk opens, refused at the image; once its
        // changed bytes are accepted, Dependencies names the damage and offers Replace from file…
        // but not Convert to PNG, which a browser cannot make from a TIFF.
        stage = 'a project holding a damaged TIFF opens, and Dependencies names it';
        await b.evaluate(`document.querySelector(${jsHook('canvas.error')}).textContent=''`);
        await fs.rm(b.downloadDir, { recursive: true, force: true });
        await fs.mkdir(b.downloadDir);
        await click(hook('file.save-project'));
        try {
            await b.wait(async () => !!(await savedProject()));
        } catch (error) {
            const said = await b.evaluate(
                `JSON.stringify({notice:document.querySelector(${jsHook('status.notice')})?.textContent,files:${JSON.stringify(b.downloadDir)}})`,
            );
            error.message += ` (${said}; ${(await fs.readdir(b.downloadDir)).join(', ')})`;
            throw error;
        }
        const tiffProject = await savedProject();
        const tiffManifest = JSON.parse(tiffProject.entries.get('project.json'));
        const starAsset = tiffManifest.assets.find((a) => a.source === 'resources/star.tif');
        const damagedStar = Buffer.from(starTiff);
        for (let k = 16; k < 40; ++k) damagedStar[k] ^= 0x5a; // Inside its first strip's data.
        const damagedSha = createHash('sha256').update(damagedStar).digest('hex');
        tiffProject.entries.delete(starAsset.path);
        starAsset.path = starAsset.path.replace(starAsset.sha256, damagedSha);
        starAsset.sha256 = damagedSha;
        starAsset.size = damagedStar.length;
        tiffManifest.assets.sort((x, y) => (x.path < y.path ? -1 : x.path > y.path ? 1 : 0));
        tiffProject.entries.set(starAsset.path, damagedStar);
        tiffProject.entries.set(
            'project.json',
            Buffer.from(JSON.stringify(tiffManifest, null, 2) + '\n'),
        );
        const damagedProject = path.join(scratch, 'damaged.litryn-project');
        await fs.writeFile(damagedProject, await encodeProject(tiffProject));
        const beforeDamaged = await state();
        await b.files(hook('file.open-input'), [damagedProject]);
        await b.wait(async () => (await state()).document !== beforeDamaged.document);
        await click(hook('file.dependencies'));
        await b.wait(async () => /Changed on disk/.test(await panel()));
        await press('resources/star.tif', 'Accept the changed file');
        await b.wait(async () => (await source()).includes(damagedSha));
        await click(hook('file.dependencies'));
        await b.wait(async () => /Refused: This image's data is damaged/.test(await panel()));
        const offers = await b.evaluate(
            `(()=>{const rows=[...document.querySelectorAll(${jsHook('dependencies.list', ' [data-project-file]')})],row=(p)=>rows.find((r)=>r.dataset.projectFile===p);return{star:[...row('resources/star.tif').querySelectorAll('button')].map((e)=>e.textContent),harbour:row('resources/harbour-cmyk16.tif')?.querySelector('p')?.textContent}})()`,
        );
        assert(offers.star.includes('Replace from file…'), JSON.stringify(offers));
        assert(!offers.star.includes('Convert to PNG'), JSON.stringify(offers));
        assert(
            /^TIFF · 320 × 200 pixels · natural 160 ppi · CMYK/.test(offers.harbour),
            offers.harbour,
        );
        await b.evaluate(`document.querySelector(${jsHook('dependencies.close')}).click()`);

        await fs.rm(scratch, { recursive: true, force: true });
        assert.deepEqual(b.errors, []);
        console.log(
            'PASS jpeg: the JPEG images example opens; its colour, progressive grey and CMYK ' +
                'files paint as their exact bytes and the browser decodes each; a JPEG cut short ' +
                'is refused at placement, naming why; the turned JPEG equals the browser turning ' +
                "it and one of the user's lands upright; the PNG forms example paints its grey, " +
                'palette, 16-bit, interlaced, tRNS and linear files as their exact bytes, a PNG ' +
                'with an unusable profile is refused naming why and an interlaced one lands; the ' +
                'TIFF images example paints its RGB, 16-bit CMYK and transparent TIFFs as the ' +
                "engine's PNGs, a user's TIFF lands as .tif, one holding JPEG data is refused " +
                'naming why and a damaged one is named in Dependencies without Convert to PNG',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
}
