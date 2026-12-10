// Source completion in the real editor, before trust: the document's setup would fail if
// it ever ran, so a working list proves the schema arrived as data. Before trust the page margin
// its Lua computes stands in as an inch with warning 4010 at the call; the bundled example,
// trusted, has the Lua's margin and follows an edit of the call.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { chooseSplit, withEditorBrowser } from './editor_browser_driver.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';

const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`tests/fonts/tinos/Tinos-${f}.ttf`),
    ),
});
const scratch = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-completion-'));
const example = await fs.readFile('examples/declared-commands.litryn', 'utf8');
const file = path.join(scratch, 'Declared.litryn');
const poisoned =
    example.replace('return doc.format(', "error('setup must not run') return doc.format(") +
    "\\lua{error('setup must not run')}\n";
await fs.writeFile(file, poisoned);
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const click = async (selector, inset) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&e.getBoundingClientRect().height>0;})()`,
                ),
            );
            await b.clickElement(selector, inset);
        };
        const listed = () =>
            b.evaluate(
                'Array.from(document.querySelectorAll(".source-completion li b")).map((e)=>e.textContent)',
            );
        const showing = (labels) =>
            b.wait(async () => JSON.stringify(await listed()) === JSON.stringify(labels));
        const selected = () =>
            b.evaluate(
                'document.querySelector(".source-completion [aria-selected=true] b")?.textContent',
            );
        const settle = () => new Promise((resolve) => setTimeout(resolve, 500));
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector('#native-frame')?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector('#document-pane').getAttribute('aria-busy')==='false';})()`,
                ),
            );
        // Read-only oracle over the installed publication's native packet: the left edge of the
        // first page's leftmost text cell, its margin, in page inches to a hundredth.
        const margin = async () =>
            Math.round(
                (await b.evaluate(
                    `(async()=>{const w=document.querySelector('#native-frame').contentWindow,d=await ${snapshotExpression('w')},packet=w.litrynFlatPacket(d.native),v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,cells=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;let left=Infinity;for(let i=0;i<n(120);i++){const p=cells+i*96;if(n(p+80)&2||n(p+8)!==0)continue;left=Math.min(left,q(p+48));}return left;})()`,
                )) * 100,
            ) / 100;
        const text = async () => Buffer.from((await state()).source, 'base64').toString();
        const ending = (tail) => b.wait(async () => (await text()).endsWith(tail));

        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate('!!document.querySelector(".cm-content")');
            } catch {
                return false;
            }
        });
        await b.evaluate('window.confirm=()=>true');
        await b.files('#open-file', [file]);
        await b.wait(async () => (await text()).includes('setup must not run'));
        assert.equal((await state()).trusted, false);

        // Before trust the margin Lua computes is a stand-in of its kind, an inch, with warning
        // 4010 at the call (LANGUAGE_12 §9a); nothing ran and Export waits for trust.
        await ready();
        const site = Buffer.byteLength(poisoned.slice(0, poisoned.indexOf('\\inset(2)')));
        let shown;
        try {
            await b.wait(async () => {
                shown = (await state()).problems;
                return shown.length === 1 && shown[0].code === 4010 && shown[0].from === site;
            });
        } catch (error) {
            throw Error(`${error.message}: problems ${JSON.stringify(shown)}`);
        }
        await b.wait(() =>
            b.evaluate(
                `/^Problems · 1 warning$/.test(document.querySelector('#problems-button').textContent)`,
            ),
        );
        const warned = await b.evaluate(
            `[...document.querySelectorAll('#problem-list button[data-severity="warning"]')].map((e)=>e.textContent)`,
        );
        assert(
            warned.length === 1 &&
                /^Warning: Needs trust: this value comes from Lua/.test(warned[0]),
            JSON.stringify(warned),
        );
        assert.equal(await margin(), 1, 'the stand-in margin is an inch');
        assert(
            await b.evaluate('document.querySelector("#publishing-proof-controls").disabled'),
            'export waits for trust',
        );
        await chooseSplit(b);
        // The first line is wider than the window: click its visible part, past the gutter
        // that stands over its start.
        await click('.cm-line', { x: 120 });
        await b.key('End', ['Control']);

        // Typing a command opener offers the declared commands.
        await b.type('\n\\');
        await showing(['note', 'marked', 'inset']);
        await b.type('no');
        await showing(['note']);
        await b.key('Enter');
        await ending('\\note');
        await b.wait(async () => (await listed()).length === 0);

        // Option names, then enum values, with the native list's own order.
        await b.type('(');
        await showing(['kind', 'size']);
        await b.type('ki');
        await showing(['kind']);
        await b.key('Tab');
        await ending('\\note(kind: ');
        await b.key(' ', ['Control']);
        await showing(['info', 'warn']);
        assert.equal(await selected(), 'info');
        await b.key('ArrowDown');
        await b.wait(async () => (await selected()) === 'warn');
        // Ctrl-Space asked for a fresh schema; its late reply must not undo the user's choice.
        await settle();
        assert.equal(await selected(), 'warn');
        await b.key('Enter');
        await ending('\\note(kind: warn');

        // Escape dismisses, and an Enter with no list is an ordinary newline.
        await b.type(', ');
        await showing(['size']);
        await b.key('Escape');
        await b.wait(async () => (await listed()).length === 0);
        // Nor may a late reply reopen a dismissed list, which would take this Enter.
        await settle();
        assert.deepEqual(await listed(), []);
        await b.key('Enter');
        await ending('\\note(kind: warn, \n');

        // Nothing ran: the document is still untrusted and its failing setup never fired.
        const final = await state();
        assert.equal(final.trusted, false);
        assert.doesNotMatch(final.diagnostic || '', /must not run/);

        // A command returning a length stands in an option (LANGUAGE_12 §9a): the bundled
        // example opens trusted, its page margin is \inset(2), and a changed call recomposes the
        // page from what its Lua now returns.
        const paint = () =>
            b.evaluate(
                `[...document.querySelector('#native-frame').contentDocument.querySelectorAll('[data-lines]')].map((e)=>e.dataset.lines+':'+e.innerHTML).join('|')`,
            );
        await b.evaluate('document.querySelector("[data-command=examples]").click()');
        await b.evaluate(
            `[...document.querySelectorAll('#example-list button')].find(e=>e.textContent==='Declared commands').click()`,
        );
        await b.wait(async () => (await state()).name === 'Declared commands.litryn');
        await ready();
        assert.equal((await state()).authorized, true, 'the bundled example opens trusted');
        // Trusted, the Lua's 12mm + 2 × 3mm is the margin, and no stand-in is warned.
        assert.equal(await margin(), Math.round((18 / 25.4) * 100) / 100);
        assert.deepEqual((await state()).problems, []);
        const before = await paint();
        const call = (await text()).indexOf('\\inset(2)');
        assert(call > 0);
        await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.focus();v.dispatch({changes:{from:${call + 7},to:${call + 8},insert:'4'},userEvent:'input.type'})})()`,
        );
        await b.wait(async () => (await text()).includes('margin: \\inset(4)'));
        await ready();
        assert.notEqual(await paint(), before, 'the margin Lua computes recomposed the page');
        assert.equal((await state()).diagnostic || '', '');
    });
    console.log(
        'PASS source completion offers declared commands, inputs and choices before trust; a Lua-valued margin stands in as an inch with warning 4010 before trust and follows its call once trusted',
    );
} finally {
    await app.close();
    await fs.rm(scratch, { recursive: true, force: true });
}
