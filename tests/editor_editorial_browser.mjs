// The editorial publication in the running editor, through visible controls: the gallery opens it
// with its library and images, source and canvas edits are exact, Layers restacks one generated
// page, Hide stays in this workspace, export and project reopen work. At each step the editor's
// canonical facts equal `litryn compile` of the same bytes, in a process with no editor state.
// argv: worker, browser, litryn CLI.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    withEditorBrowser,
    openLayers,
    openSourcePane,
    closeSourcePane,
    downloadCheck,
} from './editor_browser_driver.mjs';
import { caretAtOffset } from './story_fixture.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const [worker, browser = 'google-chrome', cli] = process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
});
const directory = temporaryDirectory('litryn-editorial-');
const original = await fs.readFile('examples/editorial-publication/publication.litryn');
const library = await fs.readFile('examples/editorial-publication/styles/press.litryn');
let saved = 0;
// The same bytes outside the editor: a fresh directory holding only what the document declares.
const compile = async (source, extension) => {
    const at = path.join(directory, `saved-${++saved}`);
    await fs.mkdir(path.join(at, 'styles'), { recursive: true });
    await fs.writeFile(path.join(at, 'styles/press.litryn'), library);
    await fs.cp('examples/editorial-publication/images', path.join(at, 'images'), {
        recursive: true,
    });
    const input = path.join(at, 'publication.litryn');
    await fs.writeFile(input, source);
    const output = path.join(at, 'out.' + extension);
    const done = spawnSync(
        path.resolve(cli),
        ['compile', input, '-o', output, '--font-dir', path.resolve('dependencies/fonts/tinos')],
        { encoding: 'utf8' },
    );
    assert.equal(done.status, 0, done.stderr);
    return fs.readFile(output);
};
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64');
        // Every page exact: what a test reads of the pages or the facts is of the whole document.
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&!p.pendingPages()&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                ),
            );
        const click = async (selector, inset) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.matches(':disabled')&&e.getBoundingClientRect().height>0})()`,
                ),
            );
            await b.clickElement(selector, inset);
        };
        // The page's own query route with the lease this page already holds: facts of what is
        // installed, unchanged source and history.
        const facts = async () => {
            const reply = await b.evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),owner=window.acceptanceOwner;if(!owner||s.preview!=='current'||!s.artifact)throw Error('No current publication');const r=await fetch('layout-facts',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({...owner,document:s.document,revision:s.revision,publication:s.artifact.publication})});if(!r.ok)throw Error(await r.text());const q=await r.json(),t=await(await fetch('state')).json();if(q.status||q.factsPublication!==s.artifact.publication||q.document!==s.document||q.revision!==s.revision||t.source!==s.source||t.highWater!==s.highWater)throw Error('Facts changed the session');return q.facts})()`,
            );
            return Buffer.from(reply, 'base64');
        };
        const agrees = async (label) => {
            await ready();
            const bytes = await source();
            assert(
                (await facts()).equals(await compile(bytes, 'ltf')),
                `${label}: the editor and litryn compile agree`,
            );
            return bytes;
        };
        const pages = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')});return f.contentDocument.querySelectorAll('svg.page').length})()`,
            );
        // One Undo at a time back to `expected`: Firefox types each key on its own, one history
        // step a key, where Chrome inserts typed text as one.
        const undoTo = async (expected) => {
            let left = (await state()).cursor;
            do {
                const before = (await state()).cursor;
                await click(hook('edit.undo'));
                await b.wait(async () => (await state()).cursor !== before);
            } while (--left > 0 && !(await source()).equals(expected));
            await b.wait(async () => (await source()).equals(expected));
            await ready();
        };

        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await ready();
        await b.evaluate('window.confirm=()=>true');
        // Records the lease this page already uses for its own requests; it opens nothing.
        await b.evaluate(
            `(()=>{const original=window.fetch;window.fetch=async(...a)=>{try{const body=a[1]?.body&&typeof a[1].body==='string'?JSON.parse(a[1].body):null;if(body?.writer&&body?.page)window.acceptanceOwner={writer:body.writer,page:body.page};}catch{}return original(...a)};})()`,
        );

        stage = 'the gallery opens it with its library and images';
        const before = (await state()).document;
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await b.evaluate(
            `[...document.querySelectorAll(${jsHook('examples.list', ' button')})].find((e)=>e.textContent==='Editorial publication').click()`,
        );
        await b.wait(async () => (await state()).document !== before);
        await ready();
        assert((await source()).equals(original), 'exact bytes');
        const opened = await state();
        assert.equal(opened.steps, 0, 'empty history');
        assert(opened.filesGeneration >= 3, 'its library and both image files came with it');
        assert.equal(opened.authorized, true, 'no Lua: nothing asks for trust');
        await agrees('as opened');
        assert.equal(
            await pages(),
            7,
            'cover, three feature pages and the page written among them, the dispatch, back',
        );
        assert.deepEqual(
            await b.evaluate(
                `[...document.querySelectorAll(${jsHook('pages.list', ' button[data-generated=true]')})].map(e=>e.querySelector(${jsHook('pages.generated')}).textContent)`,
            ),
            ['feature · 1', 'feature · 2', 'feature · 3', 'dispatch · 1'],
        );

        stage = 'a source edit stays one exact step';
        await openSourcePane(b);
        // The whole document is longer than the viewport: its center may be out of reach.
        await b.evaluate(`document.querySelector('.cm-content').focus()`);
        const edited = original.toString();
        const at = edited.indexOf('Three weeks of low water');
        await caretAtOffset(b, at);
        await b.type('N');
        const typed = Buffer.from(edited.slice(0, at) + 'N' + edited.slice(at));
        await b.wait(async () => (await source()).equals(typed));
        await agrees('after a source edit');
        await undoTo(original);
        await closeSourcePane(b);
        await ready();

        stage = 'typing on the canvas edits its own story';
        // A glyph of the dispatch, on the page its flow generated: the place a reader would click.
        const glyph = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,svg=[...w.document.querySelectorAll('svg.page')][5];svg.scrollIntoView({block:'center'});const inked=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.page===5&&g.ink),g=inked[Math.floor(inked.length/3)],p=svg.createSVGPoint();p.x=(g.ink[0]+g.ink[2])/2;p.y=(g.ink[1]+g.ink[3])/2;const s=p.matrixTransform(svg.getScreenCTM()),q=f.getBoundingClientRect();return{x:q.x+s.x,y:q.y+s.y}})()`,
        );
        await b.click(glyph.x, glyph.y);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().story==='dispatch'`,
            ),
        );
        await b.type('Z');
        await b.wait(async () => (await source()).length === original.length + 1);
        const visual = (await source()).toString();
        const inserted = [...visual].findIndex((c, i) => c !== edited[i]);
        assert.equal(visual[inserted], 'Z');
        assert.equal(visual.slice(0, inserted) + visual.slice(inserted + 1), edited, 'one byte');
        assert(inserted > edited.indexOf('\\paginate(dispatch'), 'inside the dispatch');
        assert(inserted < edited.indexOf('\\story(colophon'), 'inside the dispatch');
        await agrees('after a canvas edit');
        await undoTo(original);

        stage = 'Layers restacks the page written in the feature and nothing else';
        await b.evaluate(`document.querySelector(${jsHook('pages.panel')}).hidden=false`);
        await openLayers(b);
        await click(`${hook('pages.list')} li:nth-child(3) ${hook('pages.select')}`);
        const rows = () =>
            b.evaluate(
                `[...document.querySelectorAll(${jsHook('layers.list', ' li')})].map(e=>e.dataset.layer)`,
            );
        // `#` stands for an id-less object's row, keyed by its node number, which restacking
        // renumbers.
        const hasRows = (...expected) =>
            b.wait(async () => {
                const got = await rows();
                return (
                    got.length === expected.length &&
                    got.every((key, i) =>
                        expected[i] === '#' ? /^#[0-9]+$/.test(key) : key === expected[i],
                    )
                );
            });
        // Front first, as the panel shows it, from the order written in the source: the page's own
        // objects over the feature's decorations, each with its repeated text beneath it.
        // The art's crop window is a group around it, listed above its child, and the panel is a
        // rectangle behind them; none of them has an id.
        await hasRows(
            'sidebar-frame',
            '#',
            '#',
            '#',
            '@decoration:running',
            '@item:folio',
            '@decoration:feature-wash',
        ).catch(async (error) => {
            throw Error(`${error.message}: rows ${JSON.stringify(await rows())}`);
        });
        const row = (key) => `${hook('layers.list')} [data-layer=${JSON.stringify(key)}]`;
        const { cursor, revision } = await state();
        // The panel is the backmost of the page's own objects.
        const panel = (await rows())[3];
        await click(`${row(panel)} ${hook('layers.select')}`);
        await click(hook('arrange.forward'));
        // The rows read the same before and after the step (`#` matches any unnamed row), so
        // they cannot tell that it landed: the new revision does.
        await b.wait(async () => (await state()).revision !== revision);
        await hasRows(
            'sidebar-frame',
            '#',
            '#',
            '#',
            '@decoration:running',
            '@item:folio',
            '@decoration:feature-wash',
        );
        assert.equal((await state()).cursor, cursor + 1, 'one Undo step');
        const restacked = await agrees('after a Layers reorder');
        // One step forward: the panel is now written after the art's group, in front of it.
        assert(
            restacked.indexOf('\\image("images/river.png", x:') <
                restacked.indexOf('\\rectangle(x: 3.9in'),
        );
        assert.equal(restacked.length, original.length, 'moved, nothing written or lost');
        assert.equal(
            restacked.toString().split('\n').sort().join('\n'),
            edited.split('\n').sort().join('\n'),
            'the same lines',
        );
        assert.equal(await pages(), 7, 'page order and count stand');
        await undoTo(original);

        stage = 'Hide stays in this workspace';
        const held = await state();
        const glyphs = () =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow;return w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.page===2).length})()`,
            );
        const all = await glyphs();
        await click(`${row('sidebar-frame')} ${hook('layers.visibility')}`);
        await b.wait(async () => (await glyphs()) < all);
        const hiddenCount = await glyphs();
        assert(hiddenCount > 0, 'the folio on this page stays');
        const during = await state();
        assert.equal(during.revision, held.revision);
        assert.equal(during.artifact.publication, held.artifact.publication, 'nothing recomposed');
        assert((await facts()).equals(await compile(original, 'ltf')), 'output ignores Hide');
        await click(`${row('sidebar-frame')} ${hook('layers.visibility')}`);
        await b.wait(async () => (await glyphs()) === all);

        stage = 'a repeated reading-order name refuses, and the document stays open and exact';
        await openSourcePane(b);
        // The source is wider than the window: click its visible part, past the gutter.
        await click('.cm-content', { x: 120 });
        const orderAt = edited.indexOf('feature, sidebar, dispatch');
        await caretAtOffset(b, orderAt);
        await b.type('dispatch, ');
        await b.wait(async () => (await source()).length === original.length + 10);
        await b.wait(async () => ((await state()).problems ?? []).length > 0);
        const refused = await source();
        assert.equal(refused.toString().indexOf('dispatch, feature'), orderAt);
        await undoTo(original);
        await closeSourcePane(b);
        await ready();

        stage = 'export uses the composed publication';
        await click(hook('export.open'));
        await click(hook('export.preflight'));
        await b
            .wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('export.result')}).textContent.includes('7 pages')`,
                ),
            )
            .catch(async (error) => {
                // What Preflight showed instead, the session queue and the page's pending pages.
                const seen = await b.evaluate(
                    `JSON.stringify({result:document.querySelector(${jsHook('export.result')})?.textContent,error:document.querySelector(${jsHook('export.error')})?.textContent,controls:document.querySelector(${jsHook('export.controls')})?.disabled,active:document.activeElement?.id,queue:JSON.parse(document.querySelector(${jsHook('problems.diagnostics')})?.textContent||'{}').queue??null,pending:document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.pendingPages?.()??null})`,
                );
                throw Error(`Preflight never said 7 pages: ${seen}`, { cause: error });
            });
        const expected = await compile(original, 'pdf');
        const downloads = new Set(await fs.readdir(b.downloadDir));
        await click(hook('export.pdf-proof'));
        const whole = downloadCheck(b.downloadDir, downloads, '.pdf', expected.length);
        let pdf;
        await b.wait(async () => !!(pdf = await whole()));
        const exported = await fs.readFile(pdf);
        assert.equal(exported.subarray(0, 5).toString(), '%PDF-');
        assert(exported.equals(expected), 'the same document as compile');
        await click(hook('export.close'));

        stage = 'a saved project reopens with its closure and is the same document';
        await click(hook('file.save-project'));
        let projectName;
        await b.wait(async () => {
            projectName = (await fs.readdir(b.downloadDir)).find((n) =>
                n.endsWith('.litryn-project'),
            );
            return !!projectName;
        });
        const projectPath = path.join(b.downloadDir, projectName);
        // Firefox replaces its placeholder with the finished file: briefly gone means not yet.
        const size = async () => (await fs.stat(projectPath).catch(() => null))?.size ?? 0;
        await b.wait(async () => {
            const a = await size();
            await new Promise((resolve) => setTimeout(resolve, 150));
            return a > 0 && a === (await size());
        });
        const document_ = (await state()).document;
        await b.files(hook('file.open-input'), [projectPath]);
        await b.wait(async () => (await state()).document !== document_);
        await ready();
        assert((await source()).equals(original), 'the project holds the exact source');
        assert.equal((await state()).steps, 0);
        await agrees('after reopening the project');
        const fromProject = path.join(directory, 'project.ltf');
        const done = spawnSync(path.resolve(cli), ['compile', projectPath, '-o', fromProject], {
            encoding: 'utf8',
        });
        assert.equal(done.status, 0, done.stderr);
        assert((await fs.readFile(fromProject)).equals(await facts()), 'project and session agree');
    });
    console.log('PASS editorial publication journey');
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
    await fs.rm(directory, { recursive: true, force: true });
}
