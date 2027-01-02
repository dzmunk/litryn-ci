// Lines between objects on a page (EDITOR_GUIDE "Flow charts"). The Line tool dragged from
// one rectangle to another writes `\line(from: …, to: …)`, naming an object that has no name; over a
// backdrop it writes a plain line. What an end would go to is outlined before it is let go. The
// line chosen has a handle on each end: dragged onto one of the eight points of an object it goes
// there, off it to a place; its route, its first turn and its label's place are written by
// Properties and by dragging them. Each is one Undo step. A tied line is not dragged as a whole: it
// says so.
//
//   node tests/editor_tied_lines_browser.mjs <worker> <browser> [native|wasm]
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    awaitEditorLoaded,
    awaitPublication,
    chooseValue,
    queriesQuiet,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { fieldControl, hook, jsHook, jsRefusal } from './editor_hooks.mjs';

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
const opened = String.raw`\page(size: a5){
  \rectangle(x: 10mm, y: 10mm, width: 120mm, height: 120mm, stroke: none)
  \rectangle(check, x: 20mm, y: 20mm, width: 30mm, height: 20mm)
  \rectangle(x: 80mm, y: 60mm, width: 30mm, height: 20mm)
}
`;
const labelled = String.raw`\page(size: a5){
  \rectangle(check, x: 20mm, y: 20mm, width: 30mm, height: 20mm)
  \rectangle(done, x: 90mm, y: 20mm, width: 30mm, height: 20mm)
  \line(from: check, to: done){Yes}
}
`;
const inMillimetres = (n) => n / 25.4;
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const state = () => b.evaluate("(async()=> (await fetch('state')).json())()");
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const said = () => b.evaluate(jsRefusal);
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.matches(':disabled')&&e.getBoundingClientRect().height>0;})()`,
                ),
            );
            await b.clickElement(selector);
        };
        /** Point (x, y) of the page, in millimetres, on the screen. */
        const point = (x, y) =>
            b.evaluate(
                `(()=>{const f=${frame},s=f.contentDocument.querySelector('svg.page'),p=s.createSVGPoint();p.x=${inMillimetres(x)};p.y=${inMillimetres(y)};const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+q.x,y:r.y+q.y};})()`,
            );
        const drag = async (from, to) => {
            await queriesQuiet(b);
            await b.drag(await point(...from), await point(...to));
        };
        /** The middle of the chosen line's part, in the page's millimetres. */
        const part = async (name) => {
            const read = `(()=>{const d=${frame}.contentDocument,g=d.querySelector('[data-publishing-object][aria-pressed="true"]')?.querySelector('[data-publishing-line-part="${name}"]');if(!g)return null;const r=g.getBoundingClientRect(),s=d.querySelector('svg.page'),p=s.createSVGPoint();p.x=r.x+r.width/2;p.y=r.y+r.height/2;const q=p.matrixTransform(s.getScreenCTM().inverse());return[q.x,q.y]})()`;
            let at = null;
            await b.wait(async () => (at = await b.evaluate(read)) !== null);
            return at.map((units) => units / inMillimetres(1));
        };
        /** The line's command, once the source has changed from \`before\` and its page is shown. */
        const line = async (before) => {
            await b
                .wait(async () => (await source()) !== before)
                .catch(async (error) => {
                    console.error(JSON.stringify({ source: await source(), said: await said() }));
                    throw error;
                });
            await awaitPublication(b);
            await queriesQuiet(b);
            assert.equal(await said(), '', `${stage}: nothing refused`);
            const text = await source(),
                from = text.indexOf('\\line(');
            let [end, depth] = [from + 5, 0];
            do depth += { '(': 1, ')': -1 }[text[end++]] ?? 0;
            while (depth && end < text.length);
            const body = /^\{[^}]*\}/.exec(text.slice(end))?.[0] ?? '';
            return text.slice(from, end).replace(/\s+/g, ' ').replace('( ', '(') + body;
        };
        const undo = async () => {
            const before = await source();
            await click(hook('edit.undo'));
            await b.wait(async () => (await source()) !== before);
            await awaitPublication(b);
        };
        const field = async (control, value) => {
            const before = await source();
            await click(control);
            await b.evaluate(`document.activeElement.value=${JSON.stringify(value)}`);
            await b.key('Enter');
            return line(before);
        };

        await b.viewport(1440, 1100);
        await b.navigate(app.url);
        await awaitEditorLoaded(b);
        await b.evaluate('window.confirm=()=>true');
        const open = async (name, text) => {
            const file = path.join(b.downloadDir, `${name}.litryn`);
            await fs.writeFile(file, text);
            await b.files(hook('file.open-input'), [file]);
            await b.wait(async () => (await source()) === text);
            await awaitPublication(b);
        };
        await open('lines', opened);

        stage = 'a line over the backdrop is a plain line';
        await click(hook('tool.line'));
        await b.wait(() =>
            b.evaluate(`!!${frame}.contentDocument.querySelector('[data-publishing-draw]')`),
        );
        await drag([20, 100], [60, 110]);
        assert.doesNotMatch(await line(opened), /from|to: [a-z]/);
        await undo();
        assert.equal(await source(), opened);

        stage = 'a line from one rectangle to another';
        await click(hook('tool.line'));
        await b.wait(() =>
            b.evaluate(`!!${frame}.contentDocument.querySelector('[data-publishing-draw]')`),
        );
        await drag([35, 33], [93, 72]);
        assert.equal(await line(opened), '\\line(from: check, to: rectangle-1)');
        const tied = await source();
        assert.match(tied, /\\rectangle\(rectangle-1, x: 80mm/);

        stage = 'its route with right angles';
        await click(hook('tool.select'));
        await chooseValue(b, fieldControl('line.route'), 'elbow');
        assert.equal(await line(tied), '\\line(from: check, to: rectangle-1, route: elbow)');

        stage = 'its end on a point of the rectangle';
        let before = await source();
        await drag(await part('to'), [95, 80]);
        assert.equal(
            await line(before),
            '\\line(from: check, to: rectangle-1.bottom, route: elbow)',
        );
        await undo();
        assert.equal(await source(), before, `${stage}: one step`);

        stage = 'its end at a place';
        await drag(await part('to'), [60, 110]);
        assert.match(
            await line(before),
            /^\\line\(from: check, to: \(x: [\d.]+mm, y: [\d.]+mm\), route: elbow\)$/,
        );
        await undo();

        stage = 'its first turn';
        before = await source();
        const turn = await part('turn');
        await drag(turn, [turn[0], turn[1] - 4]);
        const turned = Number(/turn-at: ([\d.]+)mm/.exec(await line(before))?.[1]);
        assert(Math.abs(turned - 6) < 1, `${stage}: ${turned}`);
        await undo();

        stage = 'a tied line is not dragged whole';
        before = await source();
        await drag([72.5, 50], [72.5, 60]);
        await b.wait(async () => (await said()) !== '');
        assert.match(await said(), /goes to check/);
        assert.equal(await source(), before);

        stage = 'Properties sets its corner';
        assert.match(await field(fieldControl('line.corner'), '2mm'), /corner: 2mm/);

        stage = 'its label along it';
        await open('labelled', labelled);
        await click(hook('tool.select'));
        const middle = await b.evaluate(
            `(()=>{const r=${frame}.contentDocument.querySelector('[data-publishing-line-part="label"]').getBBox();return[(r.x+r.width/2)*25.4,(r.y+r.height/2)*25.4]})()`,
        );
        await drag(middle, [60, middle[1] + 4]);
        assert.equal(await line(labelled), '\\line(from: check, to: done, label-at: 25%){Yes}');
        await undo();
        assert.equal(await source(), labelled);

        stage = 'a label typed on a line that has none';
        const bare = labelled.replace('{Yes}', '');
        await open('bare', bare);
        await click(hook('tool.select'));
        await b.click(...Object.values(await point(60, 30)));
        await part('from');
        await click(hook('line.add-label'));
        assert.equal(await line(bare), '\\line(from: check, to: done){}');
        // Escape on the new pages before their objects are read: the line is chosen as they are.
        await b.evaluate(
            `(()=>{const asked=window.fetch,held=new Promise((done)=>window.readObjects=()=>{window.fetch=asked;done();});window.fetch=async(...args)=>{if(String(args[0])==='publishing-state')await held;return asked(...args);};})()`,
        );
        await b.type('No');
        await b.wait(async () => (await source()).includes('{No}'));
        await awaitPublication(b);

        stage = 'and taken out again';
        before = await source();
        await b.key('Escape');
        await b.evaluate('window.readObjects()');
        await part('from');
        await click(hook('line.remove-label'));
        assert.equal(await line(before), '\\line(from: check, to: done)');

        stage = 'Escape while the last letter is on its way';
        await open('letters', bare);
        await click(hook('tool.select'));
        await b.click(...Object.values(await point(60, 30)));
        await part('from');
        await click(hook('line.add-label'));
        await line(bare);
        // The first letter's answer waits, so the second is still to be sent.
        await b.evaluate(
            `(()=>{const asked=window.fetch,held=new Promise((done)=>window.answerLetter=()=>{window.fetch=asked;done();});window.letterSent=false;window.fetch=async(...args)=>{const answer=await asked(...args);if(String(args[0])==='command'){window.letterSent=true;await held;}return answer;};})()`,
        );
        await b.type('N');
        await b.wait(() => b.evaluate('window.letterSent'));
        await b.type('o');
        await b.key('Escape');
        await b.evaluate('window.answerLetter()');
        await part('from');
        assert(
            (await source()).includes('{No}'),
            'the letters typed before Escape are in the text',
        );
        assert.equal(await said(), '');

        stage = 'the sizes of a box in the example';
        const chart = await fs.readFile(
            new URL('../examples/flow-chart.litryn', import.meta.url),
            'utf8',
        );
        await open('chart', chart);
        await click(hook('tool.select'));
        // The chart, its row, then the box: each double click goes one group further in.
        const pilot = Object.values(await point(28, 84.5));
        const chosen = () =>
            b.evaluate(
                `${frame}.contentDocument.querySelector('[data-publishing-object][aria-pressed="true"]')?.dataset.publishingObject ?? ''`,
            );
        await b.click(...pilot);
        await b.wait(chosen);
        for (let into = 0; into < 2; into++) {
            const was = await chosen();
            await queriesQuiet(b);
            await b.clicks(...pilot, { count: 2 });
            await b.wait(async () => ![was, ''].includes(await chosen()));
        }
        assert.equal(await chosen(), 'pilot');
        await b.wait(async () => (await source()) === chart);
        await chooseValue(b, fieldControl('frame.auto-size'), 'none');
        await b.wait(async () => (await source()) !== chart);
        assert.match(
            await source(),
            /\\frame\(pilot, width: [\d.]+mm, height: [\d.]+mm, style: step\)/,
        );
        await awaitPublication(b);
        // The size written holds the text.
        const problems = `document.querySelector(${jsHook('problems.toggle')}).textContent`;
        assert.doesNotMatch(await b.evaluate(problems), /\d+ problem/);
        await chooseValue(b, fieldControl('frame.auto-size'), 'both');
        await b.wait(async () => (await source()) === chart);
        await awaitPublication(b);

        stage = 'a line across the example';
        await b.click(...Object.values(await point(28, 90)));
        await part('to');
        assert.equal(await said(), '', `${stage}: a press alone moves nothing`);
        await drag(await part('to'), [70, 81]);
        await b.wait(async () => (await source()) !== chart);
        assert.match(await source(), /from: pilot, to: roads/);
        await awaitPublication(b);
        await undo();
        assert.equal(await source(), chart);
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
console.log(
    `PASS lines between objects: drawn, tied, turned and freed by dragging, each one step (${browser}, ${route})`,
);
