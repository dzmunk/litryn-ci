// Starter files, Fit and Extend, and workspace preferences through visible controls.
// Saved source is compiled headlessly by a separate process that knows no editor state.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    withEditorBrowser,
    openSourcePane,
    queriesQuiet,
    selectObject,
} from './editor_browser_driver.mjs';
import { caretAtOffset } from './story_fixture.mjs';
import { hook, hookKey, jsHook, jsHookKey, jsRefusal } from './editor_hooks.mjs';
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
const directory = temporaryDirectory('litryn-starters-');
const compile = async (source, name, ...extra) => {
    const input = path.join(directory, name + '.litryn');
    await fs.writeFile(input, source);
    return spawnSync(
        path.resolve(cli),
        [
            'compile',
            input,
            '--check',
            '--font-dir',
            path.resolve('dependencies/fonts/tinos'),
            ...extra,
        ],
        { encoding: 'utf8' },
    );
};
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.matches(':disabled')&&e.getBoundingClientRect().height>0;})()`,
                ),
            );
            await b.clickElement(selector);
        };
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false';})()`,
                ),
            );
        const statusText = () =>
            b.evaluate(`document.querySelector(${jsHook('story.capacity')}).textContent`);
        const visibleStatus = () =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${jsHook('status.capacity')});return e.getBoundingClientRect().height>0?e.textContent:''})()`,
            );
        // Page paint without the canvas chrome layer: the bytes the document draws. A glyph
        // canvas's backing store is as many device pixels as its laid-out size takes at the
        // view's zoom and pixel ratio (app/native_glyph_canvas.js): a property of the view, not
        // of the output, so its width and height attributes are left out; its laid-out size,
        // in its style, is compared.
        const paint = () =>
            b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page')].map((svg)=>{const c=svg.cloneNode(true);for(const e of [...c.querySelectorAll('*')])if([...e.attributes].some((a)=>a.name.startsWith('data-publishing')))e.remove();for(const e of c.querySelectorAll('canvas')){e.removeAttribute('width');e.removeAttribute('height');}return c.innerHTML;}).join('\\n')`,
            );
        const openStarter = async (id) => {
            const before = (await state()).document;
            await click(hook('menu.file'));
            await click(hook('file.new'));
            await b.wait(() => b.evaluate(`document.querySelector(${jsHook('new.dialog')}).open`));
            await click(hookKey('new.starter', id));
            await b.wait(async () => (await state()).document !== before);
            await ready();
        };
        await b.viewport(1440, 900);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await ready();
        await b.evaluate('window.confirm=()=>true');

        stage = 'starter-copies';
        // The editorial starter's image names a file beside it; a saved copy keeps it there.
        await fs.cp('examples/starters/images', path.join(directory, 'images'), {
            recursive: true,
        });
        for (const [id, file, extra, prose] of [
            [
                'report',
                'examples/starters/report.litryn',
                [],
                'We recommend that the trustees approve',
            ],
            ['fixed-page', 'examples/starters/fixed-page.litryn', [], 'Entry is free'],
            ['book', 'examples/starters/book.litryn', [], 'The garden in January'],
            // Last, so that the document open after the loop is the one with an image.
            ['editorial', 'examples/starters/editorial.litryn', [], 'Few people know this stretch'],
        ]) {
            const expected = await fs.readFile(file, 'utf8');
            await openStarter(id);
            const now = await state();
            assert.equal(await source(), expected, id + ' copies exact source bytes');
            assert.equal(now.steps, 0, id + ' starts with empty history');
            assert.equal(now.preview, 'current', id + ' renders with no setup');
            // A new document opens clean: no warning, the Editorial cover's picture included.
            assert.deepEqual(now.problems, [], id + ' opens with no problem or warning');
            // The saved bytes compile in another directory with no session and no starter.
            const compiled = await compile(await source(), id + '-saved', ...extra);
            assert.equal(compiled.status, 0, compiled.stderr);
            // Editing the document leaves the starter alone: the next copy is pristine.
            await openSourcePane(b);
            // Wrapped beside the page, a long source runs past the pane: click its first lines.
            await b.clickElement('.cm-content', { x: 40, y: 20 });
            const at = expected.indexOf(prose);
            assert(at > 0, id + ' has story prose');
            await caretAtOffset(b, at);
            await b.type('x');
            await b.wait(
                async () => (await source()) === expected.slice(0, at) + 'x' + expected.slice(at),
            );
            await ready();
            await openStarter(id);
            assert.equal(await source(), expected, id + ' copies pristine bytes again');
            assert.equal((await state()).steps, 0);
        }
        // The editorial image's file was copied into the project, not referenced by name.
        const project = await b.evaluate(
            '(async()=>{const r=await fetch("state");return (await r.json()).filesGeneration;})()',
        );
        assert.equal(project, 1, "the image's file joined the document");
        assert(
            !(await b.evaluate('JSON.stringify(Object.keys(localStorage))')).includes('starter'),
            'no browser state records the starter',
        );

        stage = 'gallery';
        // File > New: Blank document first, then a card for every starter in the catalogue's
        // order. The card shown larger beside the grid is the one marked, and what the button
        // there makes: the blank document until another is pointed at or looked for.
        const listed = JSON.parse(
            await fs.readFile('examples/starters/starters.json', 'utf8'),
        ).filter((starter) => starter.id !== 'blank');
        const gallery = () =>
            b.evaluate(
                `(()=>{const list=document.querySelector(${jsHook('new.starters')}),preview=list.querySelector(${jsHook('new.preview')}),create=list.querySelector(${jsHook('new.create')}),cards=[...list.querySelectorAll(${jsHook('new.starter')})];return {first:create.previousElementSibling===null&&create.nextElementSibling===cards[0]?'new.create':null,marked:[...list.querySelectorAll('[aria-current="true"]')].map((c)=>c.innerText.trim()).join(),keyboard:document.activeElement.innerText.trim(),cards:cards.map((c)=>c.dataset.testKey),shown:cards.filter((c)=>!c.hidden).map((c)=>c.dataset.testKey),empty:!list.querySelector(${jsHook('new.empty')}).hidden,preview:preview.hidden?null:preview.querySelector('h3').textContent,image:[preview.querySelector('img'),list.querySelector(${jsHook('new.starter', ' img')})].every((i)=>i.complete&&i.naturalWidth>0)}})()`,
            );
        await click(hook('menu.file'));
        await click(hook('file.new'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('new.dialog')}).open`));
        const shown = await gallery();
        assert.equal(shown.first, 'new.create', 'Blank document is the first card');
        assert.deepEqual(
            shown.cards,
            listed.map((starter) => starter.id),
        );
        assert.deepEqual(shown.shown, shown.cards, 'every template, unsearched');
        // The first pages show, in the grid and larger: images the page's policy admits.
        await b.wait(async () => (await gallery()).image);
        const marks = async (name) => {
            const now = await gallery();
            assert.deepEqual([now.preview, now.marked], [name, name], 'shown larger and marked');
            return now;
        };
        assert.equal((await marks('Blank document')).keyboard, 'Blank document');
        // With the keyboard in the grid, pointing takes it along: Enter makes what is marked.
        const point = async (id) => {
            const [x, y] = await b.evaluate(
                `(()=>{const r=document.querySelector(${jsHookKey('new.starter', id)}).getBoundingClientRect();return [r.x+r.width/2,r.y+r.height/2]})()`,
            );
            await b.move(x, y);
        };
        await point('letter-modern');
        await b.wait(async () => (await gallery()).preview === 'Modern letter');
        assert.equal((await marks('Modern letter')).keyboard, 'Modern letter');
        // Search reads names, categories and descriptions, ignoring case and accents.
        await click(hook('new.search'));
        await b.type('INVOICE');
        await b.wait(
            async () => (await gallery()).shown.join() === 'invoice-classic,invoice-modern',
        );
        for (let k = 0; k < 'INVOICE'.length; ++k) await b.key('Backspace');
        await b.type('cafe');
        await b.wait(async () => (await gallery()).shown.join() === 'menu-modern');
        await marks('Café menu');
        await b.type('zz');
        await b.wait(async () => (await gallery()).empty);
        await marks('Blank document');
        for (let k = 0; k < 'cafezz'.length; ++k) await b.key('Backspace');
        await b.wait(async () => (await gallery()).shown.length === listed.length);
        // A category shows its own templates.
        await click(hookKey('new.category', 'Letters'));
        const letters = listed.filter((starter) => starter.category === 'Letters').map((s) => s.id);
        await b.wait(async () => (await gallery()).shown.join() === letters.join());
        // Pointing at a card shows it larger; the button there makes it.
        await marks('Classic letter');
        await point('letter-bold');
        await b.wait(async () => (await gallery()).preview === 'Bold letter');
        await marks('Bold letter');
        let before = (await state()).document;
        await click(hook('new.use'));
        await b.wait(async () => (await state()).document !== before);
        await ready();
        assert.equal(
            await source(),
            await fs.readFile('examples/starters/letter-bold.litryn', 'utf8'),
        );
        // At the next New it makes the blank document, which is shown again.
        await click(hook('menu.file'));
        await click(hook('file.new'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('new.dialog')}).open`));
        await marks('Blank document');
        before = (await state()).document;
        await click(hook('new.use'));
        await b.wait(async () => (await state()).document !== before);
        await ready();
        assert.equal(await source(), await fs.readFile('examples/starters/blank.litryn', 'utf8'));
        assert.equal((await state()).name, 'Untitled.litryn');

        stage = 'every-starter';
        // Every starter opens clean: its exact bytes, its pictures, no problem and no warning.
        // The next New shows every template again.
        for (const { id } of listed) {
            if (['report', 'fixed-page', 'book', 'editorial', 'letter-bold'].includes(id)) continue;
            await openStarter(id);
            assert.equal(
                await source(),
                await fs.readFile(`examples/starters/${id}.litryn`, 'utf8'),
            );
            const now = await state();
            assert.equal(now.preview, 'current', id + ' renders with no setup');
            assert.deepEqual(now.problems, [], id + ' opens with no problem or warning');
        }

        stage = 'fixed-capacity-overset';
        before = (await state()).document;
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await b.evaluate(
            `[...document.querySelectorAll(${jsHook('examples.list', ' button')})].find((e)=>e.textContent==='Fixed capacity').click()`,
        );
        await b.wait(async () => (await state()).document !== before);
        await ready();
        const original = await fs.readFile('examples/fixed-capacity.litryn', 'utf8');
        assert.equal(await source(), original);
        await b.wait(async () => (await statusText()).includes('1 overset'));
        assert.equal((await compile(original, 'overset')).status, 7);

        stage = 'fit';
        // Select installs its handles on first use, after the page itself is ready.
        await selectObject(b, 'brief-frame');
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHookKey('properties.object', 'brief-frame', ':not([hidden])')})`,
            ),
        );
        await click(hook('story.fit-frame'));
        await b
            .wait(async () => (await source()) !== original)
            .catch(async (error) => {
                console.error(await b.evaluate(jsRefusal));
                throw error;
            });
        await ready();
        const fitted = await source();
        assert.match(fitted, /width: 4\.5in, height: [0-9.]+in\)/);
        assert.equal(
            fitted,
            original.replace(
                'width: 4.5in, height: 2in)',
                /width: 4\.5in, height: [0-9.]+in\)/.exec(fitted)[0],
            ),
            'Fit changes only the height value',
        );
        await b.wait(async () => (await statusText()).includes('0 overset'));
        assert.equal((await compile(fitted, 'fitted')).status, 0, 'saved source compiles');
        const proofHeadless = await compile(fitted, 'fitted-again');
        assert.equal(proofHeadless.status, 0);

        stage = 'fit-undo';
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === original);
        await ready();
        await b.wait(async () => (await statusText()).includes('1 overset'));
        const untouched = await state();

        stage = 'extend';
        await click(hook('story.extend'));
        await b.wait(async () => (await source()) !== original);
        await ready();
        const extended = await source();
        assert(extended.includes('\\page(width: 6in, height: 9in)'), extended);
        assert(extended.includes('through: [brief-frame, frame1'), extended);
        // Each new frame copies the first one's own paint as written.
        assert(
            extended.includes('    fill: (r: 246, g: 241, b: 228),\n    corner: 4pt\n  )\n}'),
            extended,
        );
        assert(extended.includes('\\page(notes, width: 6in, height: 9in)'), 'blank page stays');
        assert(
            extended.includes('\\line(x: 0.75in, y: 8.4in, to: (x: 4.5in, y: 0in),'),
            'unrelated object stays',
        );
        assert(extended.indexOf('\\page(width: 6in') < extended.indexOf('\\page(notes'));
        await b.wait(async () => (await statusText()).includes('0 overset'));
        assert.equal((await compile(extended, 'extended')).status, 0);
        const later = await state();
        assert.equal(later.cursor, untouched.cursor + 1, 'Extend is one history step');
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === original);
        await ready();
        await b.wait(async () => (await statusText()).includes('1 overset'));

        stage = 'refusal-reason';
        await click(hook('edit.redo'));
        await b.wait(async () => (await source()) === extended);
        await ready();
        await click(hook('edit.undo'));
        await b.wait(async () => (await source()) === original);
        await ready();

        stage = 'workspace-preferences';
        // Nothing here is document meaning: same source, revision, publication, paint.
        const identity = async () => {
            const s = await state();
            return [s.source, s.revision, s.artifact?.publication, s.steps].join('|');
        };
        // The Undo's pages past the viewport complete once the session is quiet (PUBLISHING
        // "Pending pages"), as a new publication of the revision: the views are compared after it.
        await queriesQuiet(b);
        const held = await identity(),
            painted = await paint();
        assert(painted.length > 0);
        const unchanged = async (label) => {
            await ready();
            assert.equal(await identity(), held, label + ' changes no source or publication');
            assert.equal(await paint(), painted, label + ' changes no output');
        };
        stage = 'writing-view';
        await click(hook('view.workspace-write'));
        await b.wait(() => b.evaluate('document.body.dataset.workspace==="write"'));
        await unchanged('Writing');
        assert.equal(
            await b.evaluate(
                `getComputedStyle(document.querySelector(${jsHook('tool.palette')})).display`,
            ),
            'none',
        );
        assert.equal(
            await b.evaluate(
                `document.querySelector(${jsHook('workspace.main')}).dataset.sourcePane`,
            ),
            'closed',
        );
        assert.equal(
            await visibleStatus(),
            'brief-text: overset',
            'Writing shows the overset state',
        );
        assert.equal(
            await b.evaluate(
                `getComputedStyle(document.querySelector(${jsHook('tool.palette')})).display`,
            ),
            'none',
            'Writing has no tools rail',
        );
        // Write opens Outline on the left; Window › Layers shows Layers, and again closes it.
        const leftTab = () =>
            b.evaluate(
                `(()=>{const p=document.querySelector(${jsHook('pages.panel')});if(p.hidden||!p.getClientRects().length)return 'closed';return [['pages',${jsHook('left.pages')}],['layers',${jsHook('left.layers')}],['outline',${jsHook('left.outline')}]].find(([,t])=>document.querySelector(t).getAttribute('aria-selected')==='true')[0]})()`,
            );
        await b.wait(async () => (await leftTab()) === 'outline');
        assert(
            await b.evaluate(
                `!!document.querySelector(${jsHook('outline.panel')}).getClientRects().length`,
            ),
        );
        await click(hook('menu.window'));
        await click(hook('layers.toggle'));
        await b.wait(async () => (await leftTab()) === 'layers');
        await click(hook('menu.window'));
        await click(hook('layers.toggle'));
        await b.wait(async () => (await leftTab()) === 'closed');
        await click(hook('menu.window'));
        await click(hook('outline.toggle'));
        await b.wait(async () => (await leftTab()) === 'outline');
        stage = 'writing-persists';
        assert.deepEqual(
            await b.evaluate(
                '(({workspace,leftTab})=>({workspace,leftTab}))(JSON.parse(localStorage.getItem("litryn-workspace")))',
            ),
            { workspace: 'write', leftTab: 'outline' },
        );
        stage = 'design-view';
        await click(hook('view.workspace-design'));
        await b.wait(() => b.evaluate('document.body.dataset.workspace==="design"'));
        await unchanged('Design');
        assert.notEqual(
            await b.evaluate(
                `getComputedStyle(document.querySelector(${jsHook('tool.palette')})).display`,
            ),
            'none',
        );
        assert.equal(
            await visibleStatus(),
            'brief-text: overset',
            'Design shows the overset state',
        );

        stage = 'zoom';
        await b.evaluate(
            `(()=>{const z=document.querySelector(${jsHook('view.zoom')});z.value='1.5';z.dispatchEvent(new Event('change',{bubbles:true}));})()`,
        );
        await unchanged('Zoom');
        await b.evaluate(
            `(()=>{const z=document.querySelector(${jsHook('view.zoom')});z.value='1';z.dispatchEvent(new Event('change',{bubbles:true}));})()`,
        );
        await unchanged('Zoom back');

        stage = 'panels';
        await b.evaluate(`document.querySelector(${jsHook('properties.toggle')}).click()`);
        await unchanged('Properties panel');
        await b.evaluate(`document.querySelector(${jsHook('properties.toggle')}).click()`);
        await b.evaluate(`document.querySelector(${jsHook('pages.toggle')}).click()`);
        await unchanged('Pages panel');
        await b.evaluate(`document.querySelector(${jsHook('pages.toggle')}).click()`);

        stage = 'declaration-format';
        await b.evaluate(`document.querySelector(${jsHook('view.declarations-compact')}).click()`);
        await unchanged('Declaration format');
        await b.evaluate(`document.querySelector(${jsHook('view.declarations-readable')}).click()`);
        await unchanged('Declaration format back');
    });
    console.log('PASS starters, Fit, Extend, headless compile and workspace preferences');
} catch (error) {
    console.error('Failed stage: ' + stage);
    throw error;
} finally {
    await app.close?.();
    await fs.rm(directory, { recursive: true, force: true });
}
