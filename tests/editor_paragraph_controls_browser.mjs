import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { withEditorBrowser, clickExample } from './editor_browser_driver.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
const app =
    route === 'wasm'
        ? await launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS)
        : await launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS,
              inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
              family: 'Tinos',
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
                  path.resolve(`tests/fonts/tinos/Tinos-${n}.ttf`),
              ),
          });
const source = String.raw`\style(basic,font-family:"Tinos",font-size:12pt,language:"en-us",align:justify)
\document(style:basic)
\paginate(text,width:2.5in,margin:(top:0in,bottom:0in)){
\block(Body){Some hyphenation and ordinary words make a paragraph.}

Another paragraph.
}
\style(Body,hyphenate:true)
`;
let stage = 'start',
    observed;
try {
    await withEditorBrowser(browser, async (b) => {
        const state = async () =>
            (observed = await b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            ));
        const ready = () =>
            b.wait(async () => {
                try {
                    return await b.evaluate(
                        `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector('#native-frame')?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&document.querySelector('#document-pane').getAttribute('aria-busy')==='false'})()`,
                    );
                } catch {
                    return false;
                }
            });
        // An opened document is authorized, or shows 'Trust and run': wait for either.
        const authorize = async () => {
            await b.wait(
                async () =>
                    (await state()).authorized ||
                    (await b.evaluate('!document.querySelector("[data-command=trust]").hidden')),
            );
            if (!(await state()).authorized) await click('[data-command=trust]');
        };
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        const choose = async (selector, v) => {
            await b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.value=${JSON.stringify(String(v))};e.dispatchEvent(new Event('change',{bubbles:true}));})()`,
            );
        };
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    '!!document.querySelector(".cm-content")&&!!document.querySelector("#native-frame")?.contentWindow?.litrynPreview',
                );
            } catch {
                return false;
            }
        });
        await ready();
        const file = path.join(b.downloadDir, 'paragraph-controls.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files('#open-file', [file]);
        await b.wait(async () => (await state()).document === '2');
        await authorize();
        await ready();
        const first = async () => {
            const p = await b.evaluate(
                `(async()=>{const f=document.querySelector('iframe'),w=f.contentWindow,d=(await ${snapshotExpression('w')}),v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,p=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8,page=n(p+8),svg=w.document.querySelectorAll('svg.page')[page],pt=new w.DOMPoint(q(p+48)+(q(p+64)-q(p+48))*.05,(q(p+56)+q(p+72))/2).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+pt.x,y:r.y+pt.y};})()`,
            );
            await b.click(p.x, p.y);
            await b.wait(async () =>
                b.evaluate('!document.querySelector("#paragraph-controls").disabled'),
            );
        };
        stage = 'caret-query';
        await first();
        assert.match(
            await b.evaluate('document.querySelector("#paragraph-current").textContent'),
            /Body/,
        );
        assert.equal(
            await b.evaluate('document.querySelector("#paragraph-supplier-2").textContent'),
            'Paragraph style',
        );
        stage = 'local-off';
        const before = await state();
        assert(before.usage.automaticBreaks > 0);
        await choose('#paragraph-field-2', 0);
        await b.wait(async () => (await state()).revision !== before.revision);
        await ready();
        assert.equal(
            (await state()).projection,
            source.replace('\\block(Body', '\\block(Body,hyphenate:false'),
        );
        await b.wait(async () =>
            b.evaluate('!document.querySelector("#paragraph-controls").disabled'),
        );
        assert.equal(
            await b.evaluate('document.querySelector("#paragraph-supplier-2").textContent'),
            'Local override',
        );
        for (const [width, height] of [
            [1440, 1000],
            [1280, 800],
            [900, 700],
        ]) {
            await b.viewport(width, height);
            if (process.env.LITRYN_AUTHORING_SCREENSHOTS)
                await b.screenshot(
                    path.join(
                        process.env.LITRYN_AUTHORING_SCREENSHOTS,
                        `${route}-${browser}-paragraph-${width}.png`,
                    ),
                );
            assert(await b.evaluate('document.scrollingElement.scrollWidth<=innerWidth'));
        }
        assert.equal((await state()).usage.automaticBreaks, 0);
        stage = 'reset';
        const off = await state();
        await click('#paragraph-reset-2');
        await b.wait(async () => (await state()).revision !== off.revision);
        await ready();
        assert((await state()).projection.includes('\\block(Body){')); // the reset option leaves with its comma
        await b.wait(async () =>
            b.evaluate('!document.querySelector("#paragraph-controls").disabled'),
        );
        assert.equal(
            await b.evaluate('document.querySelector("#paragraph-supplier-2").textContent'),
            'Paragraph style',
        );
        assert.equal((await state()).usage.automaticBreaks, before.usage.automaticBreaks);
        stage = 'advanced';
        await click('#paragraph-advanced');
        await b.wait(async () =>
            b.evaluate('!document.querySelector("#advanced-typography-controls").disabled'),
        );
        await choose('#advanced-typography-scope', 'Body');
        await choose('#advanced-typography-field', 'scoring.auto-hyphen-penalty');
        await b.wait(async () =>
            b.evaluate('!document.querySelector("#advanced-typography-controls").disabled'),
        );
        await b.evaluate('document.querySelector("#advanced-typography-value").value="50"');
        const prior = await state();
        await click('#advanced-typography-form button[type=submit]');
        await b.wait(async () => (await state()).revision !== prior.revision);
        try {
            await ready();
        } catch (e) {
            console.error({
                errors: b.errors,
                ui: await b.evaluate('document.body.innerText.slice(-6000)'),
            });
            throw e;
        }
        assert((await state()).projection.includes('auto-hyphen-penalty:50'));
        stage = 'preset';
        await b.evaluate('document.querySelector("#style-preset-name").value="BookBody"');
        const a = await state();
        await click('#style-preset-form button');
        await b.wait(async () => (await state()).revision !== a.revision);
        try {
            await ready();
        } catch (e) {
            console.error({
                errors: b.errors,
                ui: await b.evaluate('document.body.innerText.slice(-6000)'),
            });
            throw e;
        }
        assert((await state()).projection.includes('\\style(\n  BookBody'));
        if (process.env.LITRYN_AUTHORING_SCREENSHOTS)
            await b.screenshot(
                path.join(
                    process.env.LITRYN_AUTHORING_SCREENSHOTS,
                    `${route}-${browser}-styles.png`,
                ),
            );
        stage = 'undo';
        await click('#styles-close');
        for (let i = 0; i < 4; i++) {
            const old = (await state()).revision;
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).revision !== old);
            await ready();
        }
        assert.equal((await state()).projection, source);
        stage = 'bundled-typography';
        await click('[data-command=examples]');
        await clickExample(b, 'Paragraph typography');
        await authorize();
        await ready();
        await first();
        for (const [width, height] of [
            [1440, 1000],
            [1280, 800],
            [900, 700],
        ]) {
            await b.viewport(width, height);
            if (process.env.LITRYN_AUTHORING_SCREENSHOTS)
                await b.screenshot(
                    path.join(
                        process.env.LITRYN_AUTHORING_SCREENSHOTS,
                        `${route}-${browser}-named-styles-${width}.png`,
                    ),
                );
            assert(await b.evaluate('document.scrollingElement.scrollWidth<=innerWidth'));
        }
        assert.deepEqual(b.errors, []);
        console.log(
            JSON.stringify({
                browser: b.version,
                caret: true,
                localOverride: true,
                inherit: true,
                sharedStyle: true,
                preset: true,
                exactUndo: true,
            }),
        );
    });
} catch (e) {
    console.error({ stage, route, observed });
    throw e;
} finally {
    await app.close();
}
