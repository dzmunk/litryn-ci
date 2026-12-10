// Starter files, Fit and Extend, and workspace preferences through visible controls.
// Saved source is compiled headlessly by a separate process that knows no editor state.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { withEditorBrowser } from './editor_browser_driver.mjs';
import { caretAtOffset } from './story_fixture.mjs';

const [worker, browser = 'google-chrome', cli] = process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`tests/fonts/tinos/Tinos-${f}.ttf`),
    ),
});
const directory = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-starters-'));
const compile = async (source, name, ...extra) => {
    const input = path.join(directory, name + '.litryn');
    await fs.writeFile(input, source);
    return spawnSync(
        path.resolve(cli),
        ['compile', input, '--check', '--font-dir', path.resolve('tests/fonts/tinos'), ...extra],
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
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector('#native-frame')?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector('#document-pane').getAttribute('aria-busy')==='false';})()`,
                ),
            );
        const statusText = () =>
            b.evaluate('document.querySelector("#publishing-capacity").textContent');
        const visibleStatus = () =>
            b.evaluate(
                `(()=>{const e=document.querySelector('#capacity-status');return e.getBoundingClientRect().height>0?e.textContent:''})()`,
            );
        const visibleNote = () =>
            b.evaluate(
                `[...document.querySelectorAll('.scope-note')].filter((e)=>getComputedStyle(e).display!=='none').map((e)=>e.id).join()`,
            );
        // Page paint without the canvas chrome layer: the bytes the document draws. A glyph
        // canvas's backing store is as many device pixels as its laid-out size takes at the
        // view's zoom and pixel ratio (cli/native_glyph_canvas.js): a property of the view, not
        // of the output, so its width and height attributes are left out; its laid-out size,
        // in its style, is compared.
        const paint = () =>
            b.evaluate(
                `[...document.querySelector('#native-frame').contentDocument.querySelectorAll('svg.page')].map((svg)=>{const c=svg.cloneNode(true);for(const e of [...c.querySelectorAll('*')])if([...e.attributes].some((a)=>a.name.startsWith('data-publishing')))e.remove();for(const e of c.querySelectorAll('canvas')){e.removeAttribute('width');e.removeAttribute('height');}return c.innerHTML;}).join('\\n')`,
            );
        const openStarter = async (id) => {
            const before = (await state()).document;
            await click('details.app-menu:first-of-type summary');
            await click('[data-command=new]');
            await b.wait(() => b.evaluate('document.querySelector("#new-publication").open'));
            await click(`[data-starter=${id}]`);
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
            ['report', 'examples/starters/report.litryn', [], 'Say what should happen next'],
            ['fixed-page', 'examples/starters/fixed-page.litryn', [], 'Add the one further'],
            ['editorial', 'examples/starters/editorial.litryn', [], 'Add sections with headings'],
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
            await click('[data-mode=source]');
            await click('.cm-content');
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

        stage = 'fixed-capacity-overset';
        const before = (await state()).document;
        await click('details.app-menu:first-of-type summary');
        await click('[data-command=examples]');
        await b.wait(() => b.evaluate('document.querySelector("#examples").open'));
        await b.evaluate(
            `[...document.querySelectorAll('#example-list button')].find((e)=>e.textContent==='Fixed capacity').click()`,
        );
        await b.wait(async () => (await state()).document !== before);
        await ready();
        const original = await fs.readFile('examples/fixed-capacity.litryn', 'utf8');
        assert.equal(await source(), original);
        await b.wait(async () => (await statusText()).includes('1 overset'));
        assert.equal((await compile(original, 'overset')).status, 7);

        stage = 'fit';
        await click('#publishing-frame-tool');
        const framePoint = await b.evaluate(
            `(()=>{const f=document.querySelector('#native-frame'),g=f.contentDocument.querySelector('[data-publishing-object="brief-frame"] rect');g.scrollIntoView({block:'center'});const r=g.getBoundingClientRect(),q=f.getBoundingClientRect();return{x:q.x+r.x+r.width/2,y:q.y+r.y+r.height/2};})()`,
        );
        await b.click(framePoint.x, framePoint.y);
        await b.wait(() =>
            b.evaluate('document.querySelector("#publishing-frame").value==="brief-frame"'),
        );
        await click('#publishing-fit');
        await b
            .wait(async () => (await source()) !== original)
            .catch(async (error) => {
                console.error(
                    await b.evaluate(
                        'document.querySelector("#publishing-canvas-error").textContent',
                    ),
                );
                throw error;
            });
        await ready();
        const fitted = await source();
        assert.match(fitted, /width:4\.5in,height:[0-9.]+in\)/);
        assert.equal(
            fitted,
            original.replace(
                'width:4.5in,height:2in)',
                /width:4\.5in,height:[0-9.]+in\)/.exec(fitted)[0],
            ),
            'Fit changes only the height value',
        );
        await b.wait(async () => (await statusText()).includes('0 overset'));
        assert.equal((await compile(fitted, 'fitted')).status, 0, 'saved source compiles');
        const proofHeadless = await compile(fitted, 'fitted-again');
        assert.equal(proofHeadless.status, 0);

        stage = 'fit-undo';
        await click('[data-command=undo]');
        await b.wait(async () => (await source()) === original);
        await ready();
        await b.wait(async () => (await statusText()).includes('1 overset'));
        const untouched = await state();

        stage = 'extend';
        await click('#publishing-extend');
        await b.wait(async () => (await source()) !== original);
        await ready();
        const extended = await source();
        assert(extended.includes('\\page(width: 6in, height: 9in)'), extended);
        assert(extended.includes('through:[brief-frame,frame1'), extended);
        // Each new frame copies the first one's own paint as written.
        assert(
            extended.includes('    fill: (r:246,g:241,b:228),\n    corner: 4pt\n  )\n}'),
            extended,
        );
        assert(extended.includes('\\page(notes,width:6in,height:9in)'), 'blank page stays');
        assert(
            extended.includes('\\line(x:0.75in,y:8.4in,to:(x:4.5in,y:0in),'),
            'unrelated object stays',
        );
        assert(extended.indexOf('\\page(width: 6in') < extended.indexOf('\\page(notes'));
        await b.wait(async () => (await statusText()).includes('0 overset'));
        assert.equal((await compile(extended, 'extended')).status, 0);
        const later = await state();
        assert.equal(later.cursor, untouched.cursor + 1, 'Extend is one history step');
        await click('[data-command=undo]');
        await b.wait(async () => (await source()) === original);
        await ready();
        await b.wait(async () => (await statusText()).includes('1 overset'));

        stage = 'refusal-reason';
        await click('[data-command=redo]');
        await b.wait(async () => (await source()) === extended);
        await ready();
        await click('[data-command=undo]');
        await b.wait(async () => (await source()) === original);
        await ready();

        stage = 'workspace-preferences';
        // Nothing here is document meaning: same source, revision, publication, paint.
        const identity = async () => {
            const s = await state();
            return [s.source, s.revision, s.artifact?.publication, s.steps].join('|');
        };
        const held = await identity(),
            painted = await paint();
        assert(painted.length > 0);
        const unchanged = async (label) => {
            await ready();
            assert.equal(await identity(), held, label + ' changes no source or publication');
            assert.equal(await paint(), painted, label + ' changes no output');
        };
        stage = 'writing-view';
        await click('#view-writing');
        await b.wait(() => b.evaluate('document.body.dataset.workspaceView==="writing"'));
        await unchanged('Writing');
        assert.equal(
            await b.evaluate(
                'getComputedStyle(document.querySelector("#publishing-tools")).display',
            ),
            'none',
        );
        assert.equal(
            await b.evaluate('document.querySelector("#workspace").dataset.mode'),
            'document',
        );
        assert.equal(
            await visibleStatus(),
            'brief-text: overset',
            'Writing shows the overset state',
        );
        assert.equal(await visibleNote(), 'scope-note-writing');
        stage = 'writing-persists';
        assert.equal(await b.evaluate('localStorage.getItem("litryn-workspace-view")'), 'writing');
        stage = 'design-view';
        await click('#view-design');
        await b.wait(() => b.evaluate('document.body.dataset.workspaceView==="design"'));
        await unchanged('Design');
        assert.notEqual(
            await b.evaluate(
                'getComputedStyle(document.querySelector("#publishing-tools")).display',
            ),
            'none',
        );
        assert.equal(
            await visibleStatus(),
            'brief-text: overset',
            'Design shows the overset state',
        );
        assert.equal(await visibleNote(), 'scope-note-design');

        stage = 'zoom';
        await b.evaluate(
            `(()=>{const z=document.querySelector('#zoom');z.value='1.5';z.dispatchEvent(new Event('change',{bubbles:true}));})()`,
        );
        await unchanged('Zoom');
        await b.evaluate(
            `(()=>{const z=document.querySelector('#zoom');z.value='1';z.dispatchEvent(new Event('change',{bubbles:true}));})()`,
        );
        await unchanged('Zoom back');

        stage = 'panels';
        await b.evaluate(`document.querySelector('#publishing-toggle').click()`);
        await unchanged('Properties panel');
        await b.evaluate(`document.querySelector('#publishing-toggle').click()`);
        await b.evaluate(`document.querySelector('#pages-toggle').click()`);
        await unchanged('Pages panel');
        await b.evaluate(`document.querySelector('#pages-toggle').click()`);

        stage = 'generated-source-format';
        await b.evaluate(
            `(()=>{const f=document.querySelector('#generated-source-format');f.value='compact';f.dispatchEvent(new Event('change',{bubbles:true}));})()`,
        );
        await unchanged('Generated source format');
        await b.evaluate(
            `(()=>{const f=document.querySelector('#generated-source-format');f.value='readable';f.dispatchEvent(new Event('change',{bubbles:true}));})()`,
        );
        await unchanged('Generated source format back');
    });
    console.log('PASS starters, Fit, Extend, headless compile and workspace preferences');
} catch (error) {
    console.error('Failed stage: ' + stage);
    throw error;
} finally {
    await app.close?.();
    await fs.rm(directory, { recursive: true, force: true });
}
