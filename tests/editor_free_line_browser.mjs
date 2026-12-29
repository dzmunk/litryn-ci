// A free line in text dragged with Select so that it runs straight across, or up from its start,
// is written as LANGUAGE asks (3310: written alone a line in text runs right of and below its
// start), held in a group sized to it, instead of being refused (EDITOR_APP "Objects in text"):
// one source edit, one Undo step, the line's look kept. A line drawn level or up and right with
// Draw line is written the same way, as drawn, with the line in one edit that one Undo takes away,
// and stays on the page until the page painting it comes.
// argv: worker, browser.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { chooseValue, queriesQuiet, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';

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
const line = '\\line(anchor: free, x: 10mm, y: 2mm, to: (x: 1in, y: 0.5in), stroke: (width: 2pt))';
const example = `\n\\paginate(text, margin: 1in){The harbour wall ${line} runs along the quay.}\n`;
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
        const ready = () =>
            b.wait(async () => {
                try {
                    return await b.evaluate(
                        `(async()=>{const s=await(await fetch('state')).json(),p=${frame}?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                    );
                } catch {
                    return false;
                }
            });
        const until = async (expected) => {
            try {
                await b.wait(async () => {
                    const now = await source();
                    return typeof expected === 'string' ? now === expected : expected.test(now);
                });
            } catch (error) {
                const said = await b.evaluate(
                    `document.querySelector(${jsHook('status.notice')}).textContent`,
                );
                throw Error(
                    `${error.message}: expected ${expected}, have ${JSON.stringify(await source())}; said ${JSON.stringify(said)}`,
                );
            }
            await ready();
        };

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector(${jsHook('file.open-input')})`,
                );
            } catch {
                return false;
            }
        });
        const file = path.join(process.env.TMPDIR ?? '/tmp', 'free-line.litryn');
        await fs.writeFile(file, example);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await until(example);
        await b.clickElement(hook('view.workspace-design'));
        await b.clickElement(hook('tool.select'));
        // At 100%, where a point is more than a pixel and half an inch a whole number of them: a
        // browser's pointer may stand on whole pixels alone. A document opens fitted to its pane.
        const fullSize = async () => {
            await chooseValue(b, hook('view.zoom'), '1');
            await ready();
        };
        await fullSize();

        stage = 'the line’s end dragged up level with its start writes it in a group';
        // The end's grip, where a point on screen reaches it (`shown` false: where it stands), and
        // the page's inch on screen. It shows once a click on the line, half way along it, chooses
        // it.
        const grip = (shown = true) =>
            b.evaluate(
                `(()=>{const f=${frame},d=f.contentDocument,o=f.getBoundingClientRect(),g=d.querySelector('[data-publishing-free^="text "] [data-grip="se"]');if(!g)return null;const r=g.getBoundingClientRect(),x=r.x+r.width/2,y=r.y+r.height/2;return !${shown}||g.contains(d.elementFromPoint(x,y))?{x:o.x+x,y:o.y+y,inch:d.querySelector('svg.page').getScreenCTM().a}:null})()`,
            );
        let end = null;
        await b.wait(async () => !!(end = await grip(false)));
        await queriesQuiet(b);
        await b.click(end.x - end.inch / 2, end.y - end.inch / 4);
        await b.wait(async () => !!(end = await grip()));
        await queriesQuiet(b);
        await b.dragBy(end, 0, -0.5 * end.inch);
        // Its start stays 2mm down, half its 2pt stroke below the group's top.
        await until(
            /\\group\(anchor: free, x: 10mm, y: 1\.647mm, width: 1in, height: 0\.028in\)\{\\line\(stroke: \(width: 2pt\), x: 0in, y: 0\.014in, to: \(x: 1in, y: 0in\)\)\} runs/,
        );

        stage = 'Undo takes the group away in one step';
        await b.clickElement(hook('menu-bar.undo'));
        await until(example);

        stage = 'a line drawn level in text is written held in a group, as drawn';
        // A point on the page, in inches from its corner, on screen.
        const at = (x, y) =>
            b.evaluate(
                `(()=>{const f=${frame},s=f.contentDocument.querySelector('svg.page'),p=s.createSVGPoint();p.x=${x};p.y=${y};const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y}})()`,
            );
        await b.clickElement(hook('tool.line'));
        await queriesQuiet(b);
        // Aim at ruler marks relative to the column. The margin is one inch.
        const inText = (x, y) => at(1 + x / 25.4, 1 + y / 25.4);
        await b.drag(await inText(76, 51), await inText(127, 51));
        await until(
            /\\group\(anchor: free, x: [^,]+, y: [^,]+, width: 51mm, height: 1mm\)\{\\line\(x: 0mm, y: 0\.5mm, to: \(x: 51mm, y: 0mm\)\)\}/,
        );

        stage = 'one Undo takes the line drawn away, its group with it';
        await b.clickElement(hook('menu-bar.undo'));
        await until(example);

        stage = 'a line drawn up and right runs up and right';
        await b.clickElement(hook('tool.line'));
        await queriesQuiet(b);
        await b.drag(await inText(76, 127), await inText(101.5, 101.5));
        await until(/\\line\(x: 0mm, y: 25\.5mm, to: \(x: 25\.5mm, y: -25\.5mm\)\)\}/);

        stage = 'on a designed page a line drawn up and right, or level, runs as drawn';
        const page = '\n\\page(width: 8.5in, height: 11in){}\n';
        const pageFile = path.join(process.env.TMPDIR ?? '/tmp', 'page-line.litryn');
        await fs.writeFile(pageFile, page);
        await b.files(hook('file.open-input'), [pageFile]);
        await until(page);
        await fullSize();
        for (const [from, to] of [
            [
                [51, 152.5],
                [101.5, 127],
            ],
            [
                [51, 203],
                [101.5, 203],
            ],
        ]) {
            const before = await source();
            await b.clickElement(hook('tool.line'));
            await queriesQuiet(b);
            // While it is drawn, the page shows the line itself, from where the drag began.
            const onPage = (x, y) => at(x / 25.4, y / 25.4);
            const [a, z] = [await onPage(...from), await onPage(...to)];
            await b.hold(a);
            await b.holdMove({ x: (a.x + z.x) / 2, y: (a.y + z.y) / 2 });
            await b.holdMove(z);
            const ghost = await b.evaluate(
                `(()=>{const g=${frame}.contentDocument.querySelector('[data-publishing-draw] line');return g&&['x1','y1','x2','y2'].map(n=>+g.getAttribute(n))})()`,
            );
            // The preview tracks the pointer, in inches. Firefox sends integer screen
            // pixels. Each end must be on the chosen half-millimetre ruler step.
            assert.deepEqual(
                ghost.map((inches) => Math.round(inches * 50.8) / 2),
                [...from, ...to],
                'the line drawn so far',
            );
            // Every frame from the release until the page that paints the line replaces this
            // one, the line drawn stays on it: it never blinks out.
            await b.evaluate(
                `(()=>{const f=${frame},p=f.contentWindow.litrynPreview.identity.publication;window.litrynGaps=0;const tick=()=>{const d=f.contentDocument;if(f.contentWindow.litrynPreview?.identity?.publication!==p)return;if(!d.querySelector('[data-publishing-draw] line[x2],[data-publishing-afterimage][x2]'))window.litrynGaps++;requestAnimationFrame(tick)};requestAnimationFrame(tick)})()`,
            );
            await b.release(z);
            await until({ test: (now) => now !== before });
            assert.equal(await b.evaluate('window.litrynGaps'), 0, 'frames without the line');
        }
        assert.equal(
            await source(),
            page.replace(
                '{}',
                '{\n  \\line(\n    x: 51mm, y: 152.5mm, to: (x: 50.5mm, y: -25.5mm)\n  )\n  \\line(\n    x: 51mm, y: 203mm, to: (x: 50.5mm, y: 0mm)\n  )\n}',
            ),
        );
        assert(!b.errors.length, JSON.stringify(b.errors));
        console.log('PASS a free line dragged level is held in a group');
    });
} catch (error) {
    throw Error(`${stage}: ${error.message}`, { cause: error });
} finally {
    await app.close();
}
