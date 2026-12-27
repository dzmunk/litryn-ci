// A right click on text opens the text menu from the registry (EDITOR_APP "Text menu"): Cut, Copy
// and Paste through the page's own clipboard route (a browser that keeps its clipboard from menus
// says which keys do it, never an error), Select All, the formats, Link, and in a link Edit Link,
// Remove Link and Open Link, which the Insert menu offers there alone too; Remove Link keeps the
// text, one Undo step, and Edit Link asks for the new target in the editor's dialog. A right click
// outside the selection first puts the caret there; one on the selection keeps it. Made while a
// letter typed is still out (each command's reply held), its press waits its turn behind the letter
// and the menu its own behind the press: the menu is the place the press chose; Escape meanwhile
// gives both up, the caret staying where the letter left it; and one on a selection the keys after
// the letter make keeps it. Shift with the right click keeps the browser's own menu (Chrome).
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    answerAsks,
    awaitShownPage,
    awaitPublication,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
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
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
              ),
          });
const linked = 'See \\link("https://example.com"){the harbour site} and more words.';
const text = (body) => `\n\\paginate(text){${body}}\n`;
const menu = hook('canvas.text-menu');
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const source = async () =>
            Buffer.from(
                (
                    await b.evaluate(
                        `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
                    )
                ).source,
                'base64',
            ).toString();
        const ready = () => awaitPublication(b);
        const until = async (expected) => {
            await b.wait(async () => (await source()) === expected);
            await ready();
        };
        // A point of the page, in inches from its corner, on screen.
        const at = (x, y) =>
            b.evaluate(
                `(()=>{const f=${frame},s=f.contentDocument.querySelector('svg.page'),p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y}})()`,
            );
        const shown = () =>
            b.evaluate(
                `(()=>{const m=document.querySelector(${JSON.stringify(menu)});return m?[...m.querySelectorAll('button')].filter(e=>!e.hidden).map(e=>e.querySelector('.kit-menu__label').textContent):null})()`,
            );
        const open = async (x, y) => {
            const p = await at(x, y);
            await b.rightClick(p.x, p.y);
            await b.wait(async () => !!(await shown()));
            return shown();
        };
        // A right click on the middle of the selection the page shows.
        const openOnSelection = async () => {
            let p = null;
            const read = () =>
                b.evaluate(
                    `(()=>{const f=${frame},o=f.getBoundingClientRect(),r=[...f.contentDocument.querySelectorAll('[data-native-edit="range"]')].map(e=>e.getBoundingClientRect());if(!r.length)return null;const x=(Math.min(...r.map(b=>b.left))+Math.max(...r.map(b=>b.right)))/2,y=(r[0].top+r[0].bottom)/2;return{x:o.x+x,y:o.y+y}})()`,
                );
            await b.wait(async () => !!(p = await read()));
            assert(p, 'a selection is shown');
            await b.rightClick(p.x, p.y);
            await b.wait(async () => !!(await shown()));
            return shown();
        };
        const choose = async (item) => {
            await b.clickElement(item);
            await b.wait(async () => (await shown()) === null);
        };
        const said = () =>
            b.evaluate(`document.querySelector(${jsHook('status.notice')})?.textContent ?? ''`);

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await awaitShownPage(b);
        await ready();
        const file = path.join(process.env.TMPDIR ?? '/tmp', 'menu.litryn');
        await fs.writeFile(file, text(linked));
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await until(text(linked));
        // Every trusted clipboard event the page hears.
        await b.evaluate(
            `(()=>{const d=${frame}.contentDocument;window.litrynClip=[];for(const t of ['copy','cut','paste'])d.addEventListener(t,(e)=>{if(e.isTrusted)window.litrynClip.push(t)},true)})()`,
        );

        stage = 'a right click in a link offers the clipboard, the formats and the link';
        const inLink = [1.6, 1.12];
        const click = await at(...inLink);
        await b.click(click.x, click.y);
        const items = await open(...inLink);
        for (const label of ['Cut', 'Copy', 'Strong', 'Link…', 'Edit Link…', 'Remove Link'])
            assert(items.includes(label), `offers ${label}: ${JSON.stringify(items)}`);
        assert(
            items.some((l) => l.startsWith('Paste')),
            JSON.stringify(items),
        );

        stage = 'Remove Link keeps the text, one Undo step';
        await choose(`${menu} ${hook('menu.remove-link')}`);
        await until(text('See the harbour site and more words.'));
        await b.clickElement(hook('menu-bar.undo'));
        await until(text(linked));

        stage = 'Edit Link asks for the new address';
        await b.evaluate(answerAsks('https://example.org'));
        await b.click(click.x, click.y);
        await open(...inLink);
        await choose(`${menu} ${hook('menu.edit-link')}`);
        await until(text(linked.replace('example.com', 'example.org')));

        stage = 'a right click outside the selection moves the caret there first';
        const plain = await open(4, 1.12);
        assert(!plain.includes('Remove Link'), JSON.stringify(plain));
        await b.key('Escape');
        await b.wait(async () => (await shown()) === null);
        assert(await b.evaluate(`document.activeElement===${frame}`), 'the page has the keyboard');

        stage = 'the Insert menu offers the link’s commands where the text menu does';
        const insertMenu = async (offers) => {
            await b.clickElement(hook('menu.insert'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('menu.edit-link')}).disabled===${!offers}`,
                ),
            );
            await b.key('Escape');
        };
        await insertMenu(false);
        await b.click(click.x, click.y);
        await insertMenu(true);
        await b.click(...Object.values(await at(4, 1.12)));

        stage = 'Copy runs the browser’s own copy on the page';
        await b.key('ArrowLeft', ['Shift']);
        await b.key('ArrowLeft', ['Shift']);
        await openOnSelection();
        await choose(`${menu} ${hook('menu.copy')}`);
        await b.wait(
            async () =>
                (await b.evaluate('window.litrynClip.includes("copy")')) ||
                /keys only/.test(await said()),
        );

        stage = 'Paste pastes, or says which keys do';
        const before = await source();
        await open(4, 1.12);
        await choose(`${menu} ${hook('menu.paste')}`);
        await b.wait(
            async () =>
                (await b.evaluate('window.litrynClip.includes("paste")')) ||
                /press Ctrl\+V/.test(await said()),
        );
        if (!(await b.evaluate('window.litrynClip.includes("paste")')))
            assert.equal(await source(), before, 'a refused paste writes nothing');

        stage = 'Strong from the menu marks the selected text';
        await b.click(...Object.values(await at(4, 1.12)));
        await b.key('ArrowLeft', ['Shift']);
        await b.key('ArrowLeft', ['Shift']);
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('format.strong')})?.disabled`),
        );
        const marked = await source();
        await openOnSelection();
        await choose(`${menu} ${hook('menu.strong')}`);
        await b.wait(async () => (await source()) !== marked);
        assert.match(await source(), /\\strong\{[a-z.]+\}/);

        stage = 'Select All selects the story';
        await open(2, 1.12);
        await choose(`${menu} ${hook('menu.select-all')}`);
        await b.wait(() =>
            b.evaluate(
                `${frame}.contentWindow.litrynPreview?.selectionState().nativeSelection?.collapsed===false`,
            ),
        );

        // Each command's reply held a while: what follows a letter typed comes while it is out.
        const hold = () =>
            b.evaluate(
                `(()=>{const f=window.fetch;window.litrynUnheld=f;window.fetch=async(...a)=>{const r=await f.apply(window,a);if(String(a[0])==='command')await new Promise(t=>setTimeout(t,500));return r};})()`,
            );
        const release = () =>
            b.evaluate('(window.fetch=window.litrynUnheld,delete window.litrynUnheld)');
        const selection = () =>
            b.evaluate(
                `${frame}.contentWindow.litrynPreview?.selectionState().nativeSelection?.collapsed`,
            );
        const caretInLink = async () => {
            await b.click(click.x, click.y);
            await b.wait(async () => (await selection()) === true);
            await ready();
        };
        // The letters typed, in order, each landed where it should: `inLink` in the link's text,
        // the others after it.
        const landed = async (typed, inLink) => {
            await b.wait(async () => {
                const s = await source();
                return [...typed].every((l) => s.includes(l));
            });
            const s = await source(),
                body = s.indexOf('"){'),
                end = s.indexOf('}', body);
            for (const l of typed) {
                const at = s.indexOf(l);
                assert(inLink.includes(l) ? body < at && at < end : at > end, `${l} in ${s}`);
            }
        };

        stage = 'a right click while a letter typed lands moves the caret there once it has';
        await caretInLink();
        await hold();
        await b.type('z');
        const meanwhile = await open(4, 1.12);
        assert(!meanwhile.includes('Remove Link'), JSON.stringify(meanwhile));
        await b.key('Escape');
        await b.wait(async () => (await shown()) === null);
        await release();
        await b.type('j');
        await landed('zj', 'z');

        stage = 'Escape while that right click waits gives it up: no menu, the caret kept';
        await caretInLink();
        await hold();
        await b.type('v');
        const p = await at(4, 1.12);
        await b.rightClick(p.x, p.y);
        await b.key('Escape');
        await release();
        await b.wait(async () => (await source()).includes('v'));
        await ready();
        await b.evaluate('new Promise(r=>requestAnimationFrame(()=>requestAnimationFrame(r)))');
        assert.equal(await shown(), null, 'no menu opens');
        await b.type('q');
        await b.wait(async () => (await source()).includes('q'));
        assert((await source()).includes('vq'), await source());

        stage = 'a right click on a selection made while a letter is out keeps it';
        await caretInLink();
        await hold();
        await b.type('x');
        await b.key('ArrowLeft', ['Shift']);
        await b.key('ArrowLeft', ['Shift']);
        const onIt = await open(...inLink);
        assert(onIt.includes('Remove Link'), JSON.stringify(onIt));
        assert.equal(await selection(), false, 'the selection is kept');
        await b.key('Escape');
        await b.wait(async () => (await shown()) === null);
        await release();
        assert.equal(await selection(), false, 'the selection is kept');

        if (!/firefox/.test(browser)) {
            stage = 'Shift with the right click keeps the browser’s own menu';
            const p = await at(4, 1.12);
            await b.rightClick(p.x, p.y, { shift: true });
            await new Promise((resolve) => setTimeout(resolve, 300));
            assert.equal(await shown(), null, 'no text menu');
        }
        assert(!b.errors.length, JSON.stringify(b.errors));
        const heard = await b.evaluate('window.litrynClip');
        console.log(`PASS a right click on text opens its menu (${route}; page heard ${heard})`);
    });
} catch (error) {
    throw Error(`${stage}: ${error.message}`, { cause: error });
} finally {
    await app.close();
}
