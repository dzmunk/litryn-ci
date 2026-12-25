// Shadows and glows in the running editor (LANGUAGE §5). The Shadows and glows example opens
// from the gallery: each effect is a PNG the engine computed, in an outer scope holding the group's
// opacity and blend, before the group's own scope, and its data-image digest is its bytes'. The
// Properties panel shows each part as merged over the defaults; a part typed there is one Undo step
// that writes only that part into the option, and the preview paints new pixels; emptying it
// takes the part back to its default; unticking removes the effect; blur 0 is a hard shadow drawn
// as vector, the content again in its paint. A feather is a mask holding the engine's PNG; its
// length is one field. Text glows from its letters' outlines: its blur set in Layers is new pixels,
// and blur 0 on it is a hard glow, each letter's outline filled again in its paint. Each use of an
// artwork glows in page space, its image in a scope back to its group's coordinates; turning one
// use draws its glow again and leaves the other's. A blurred shadow in CMYK is a mask of its pixels
// over a rectangle of its inks. A figure or object set in shaded text is the group's content: the
// heading's hard shadow copies its dot, a glow covers an object in its text, and an object with an
// effect of its own glows with it, its own shadow among what the glow covers. Effects come from
// whatever a group paints: a group's own mask, a use of an artwork that glows itself and stroked
// text each cast theirs, and a hard shadow copies the use's glow through a mask of it. A mask's
// body glows in the coordinates of the
// group it masks (turning that group in Properties draws the glow again), and an artwork set in text
// casts its shadow where it stands in its line. A stroke whose map skews its pen glows (the
// ribbon's); a swatch writes a named gradient into a glow's paint, filled across its pixels through
// a mask of them, and a hard glow refuses it (problem 3129).
// argv: worker, browser, route (native or wasm).
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    openLayers,
    openSourcePane,
    clickExample,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { caretAtOffset } from './story_fixture.mjs';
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
const example = await fs.readFile('examples/shadows-and-glows.litryn', 'utf8');
const star = crypto
    .createHash('sha256')
    .update(await fs.readFile('examples/resources/star.png'))
    .digest('hex');
const directory = temporaryDirectory('litryn-effects-');
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const ready = (attempts) =>
            b.wait(
                () =>
                    b.evaluate(
                        `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview,d=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'&&d.revision===s.revision&&d.queue.pendingCommands===0&&['busy','querying','wantedRender','scheduled','installing','preparing'].every(k=>d.queue[k]===false)})()`,
                    ),
                attempts,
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
        const groupReady = () =>
            b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('properties.title')}).textContent==='Group' && document.querySelector(${jsHook('group.opacity')})?.closest(${jsHook('properties.body')})!=null && !document.querySelector(${jsHook('group.opacity')}).closest('[hidden]')`,
                ),
            );
        const fill = async (selector, value) => {
            await click(selector);
            await b.key('a', ['Control']);
            if (value) await b.type(value);
            else await b.key('Delete');
            await b.key('Tab');
        };
        // A colour input and a check box change as the browser's own pickers change them.
        const choose = (selector, value) =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(e.type==='checkbox')e.checked=${JSON.stringify(value)};else e.value=${JSON.stringify(value)};e.dispatchEvent(new Event('change',{bubbles:true}))})()`,
            );
        const until = async (expected) => {
            try {
                await b.wait(async () => (await source()) === expected);
            } catch (error) {
                throw Error(
                    `${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await source())}`,
                );
            }
            await ready();
        };
        const undo = async (expected) => {
            const before = (await state()).cursor;
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).cursor !== before);
            await until(expected);
        };
        // The effects' images on the page: each one's data-image tuple and its PNG's bytes; a
        // feather's is in a mask, a shadow's or glow's in the group's outer scope (one drawn in page
        // space through a scope of its own back to the group's coordinates).
        // The star's own PNG is an image of the page, not an effect: placed by a <use> of its
        // file's definition, it is left out, and by its digest besides.
        const effects = async (masked = false) =>
            (
                await b.evaluate(
                    `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg[data-image]')].filter(e=>e.querySelector(':scope > image')?.getAttribute('href').startsWith('data:image/png;base64,')&&!!e.closest('mask')===${masked}).map(e=>({tuple:e.getAttribute('data-image'),png:e.querySelector('image').getAttribute('href').slice(22),outer:(p=>p.getAttribute('data-scope')==='1'&&p.lastElementChild.tagName==='g')(e.parentElement.childElementCount===1&&e.parentElement.hasAttribute('transform')?e.parentElement.parentElement:e.parentElement)}))`,
                )
            ).filter((e) => e.tuple.split(' ')[2] !== star);
        // The Layers row of the backmost group whose badges include `name` (rows list front first),
        // or of the frontmost.
        const groupWith = (name, front = false) =>
            b.evaluate(
                `(()=>{let k=null;for(const e of document.querySelectorAll(${jsHook('layers.list', ' li')}))if([...e.querySelectorAll(${jsHook('layers.badge')})].some(s=>s.textContent===${JSON.stringify(name)})){k=e.dataset.layer;if(${front})break}return k})()`,
            );
        const pick = async (name, front = false) => {
            await b.wait(async () => !!(await groupWith(name, front)));
            const key = await groupWith(name, front);
            await click(
                `${hook('layers.list')} [data-layer=${JSON.stringify(key)}] ${hook('layers.select')}`,
            );
            await groupReady();
        };
        const value = (selector) =>
            b.evaluate(`document.querySelector(${JSON.stringify(selector)}).value`);

        await b.viewport(1500, 1100);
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

        stage = 'the Shadows and glows example opens with its effects';
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('examples.dialog')}).open`));
        await clickExample(b, 'Shadows and glows');
        await b.wait(async () => (await source()) === example);
        await ready();
        const now = await state();
        assert.equal(now.renderStatus, 0, now.diagnostic);

        stage = "each effect is the engine's PNG, in the group's outer scope, named by its digest";
        const first = await effects();
        assert.equal(
            first.length,
            9,
            "four blurred shadows (the star's from its PNG's alpha, the chip's set in the notes) and five glows (the word's from its letters, one for each use of the spark); the tag's hard shadow has none",
        );
        const feathers = await effects(true);
        assert.equal(
            feathers.length,
            3,
            "a feather's mask, the skewed ribbon's gradient glow and the leaf's mask holding its glow",
        );
        // A gradient through a mask: a rectangle filled by an SVG gradient.
        const graded = () =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('g[mask] > path[data-graphic][fill^="url(#litryn-gradient-"]').length`,
            );
        assert.equal(await graded(), 1, "the ribbon's glow, a gradient spanning its pixels");
        for (const e of first) {
            const bytes = Buffer.from(e.png, 'base64');
            assert.equal(bytes.subarray(1, 4).toString(), 'PNG');
            const digest = crypto.createHash('sha256').update(bytes).digest('hex');
            assert.equal(e.tuple.split(' ')[2], digest);
            assert(e.outer, 'before the group, in its outer scope');
        }

        stage = 'Properties shows the shadow as merged over the defaults';
        await b.evaluate(`document.querySelector(${jsHook('pages.panel')}).hidden=false`);
        await openLayers(b);
        await click(`${hook('pages.list')} button`);
        await pick('shadow');
        assert.equal(
            await b.evaluate(`document.querySelector(${jsHook('group.shadow-on')}).checked`),
            true,
        );
        // The card's, behind the photograph's: `shadow: black`, every part its default.
        assert.equal(await value(hook('group.shadow-blur')), '1');
        assert.equal(await value(hook('group.shadow-x')), '1');
        assert.equal(await value(hook('group.shadow-y')), '1');
        assert.equal(await value(hook('group.shadow-opacity')), '75');
        assert.equal(await value(hook('group.shadow-paint')), '#000000');

        stage = 'a part typed in the form is one Undo step that writes that part alone';
        await fill(hook('group.shadow-blur'), '3');
        await until(example.replace('shadow: black', 'shadow: (paint: black, blur: 3mm)'));
        const softer = await effects();
        assert.notEqual(softer[0].png, first[0].png, 'new pixels for the softer shadow');
        assert.equal(await value(hook('group.shadow-blur')), '3');

        stage = 'blur 0 is a hard shadow, drawn as vector with no pixels';
        await fill(hook('group.shadow-blur'), '0');
        const hard = example.replace('shadow: black', 'shadow: (paint: black, blur: 0mm)');
        await until(hard);
        assert.equal((await effects()).length, 8, 'no pixels for a hard shadow');
        // The tag's hard shadow is its CMYK paint's preview: (c 60%, m 50%, y 30%, k 80%).
        assert.equal(
            await b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('path[data-graphic]')].filter(e=>e.getAttribute('data-graphic').endsWith(' 20 26 36')).length`,
            ),
            1,
            "the tag's shadow in its ink's preview",
        );
        assert.equal(
            await b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('g[data-scope][opacity="0.750000000"] path[data-graphic]')].filter(e=>e.getAttribute('data-graphic').endsWith(' 0 0 0')).length`,
            ),
            3,
            "the card's three shapes again, in the shadow's paint at its opacity",
        );
        await fill(hook('group.shadow-blur'), '');
        await until(example);
        assert.equal((await effects())[0].png, first[0].png, 'the default shadow again, exactly');
        await undo(hard);
        await undo(example.replace('shadow: black', 'shadow: (paint: black, blur: 3mm)'));
        await undo(example);

        stage = 'the glow: a colour changes its paint alone; unticking removes it';
        await pick('glow');
        assert.equal(
            await b.evaluate(`document.querySelector(${jsHook('group.glow-on')}).checked`),
            true,
        );
        assert.equal(await value(hook('group.glow-paint')), '#ffc83c');
        assert.equal(await value(hook('group.glow-blur')), '3');
        assert.equal(await value(hook('group.glow-opacity')), '90');
        await choose(hook('group.glow-paint'), '#ff0000');
        const red = example.replace(
            'glow: (paint: (r: 255, g: 200, b: 60),',
            'glow: (paint: (r: 255, g: 0, b: 0),',
        );
        await until(red);
        await choose(hook('group.glow-on'), false);
        // The badge's glow goes; the arrow's, the word's, the spark's and the leaf mask's stay.
        await b.wait(async () => (await source()).split('glow:').length === 6);
        await ready();
        assert.equal((await effects()).length, 8, 'the glow is gone from the page');
        await undo(red);
        await undo(example);

        stage = "a swatch writes a named gradient, filled across a blurred glow's pixels";
        await pick('glow');
        assert.equal(
            await b.evaluate(
                `[...document.querySelector(${jsHook('group.glow-swatch')}).options].map(o=>o.value).includes('dusk')`,
            ),
            true,
        );
        await choose(hook('group.glow-swatch'), 'dusk');
        const dusky = example.replace(
            'glow: (paint: (r: 255, g: 200, b: 60),',
            'glow: (paint: dusk,',
        );
        await until(dusky);
        assert.equal((await state()).renderStatus, 0);
        assert.equal((await effects()).length, 8, "the badge's glow is now a mask of its pixels");
        assert.equal((await effects(true)).length, 4);
        assert.equal(await graded(), 2, "the badge's glow filled by the gradient too");
        // A hard glow has no pixels for a gradient to span: written in Source, problem 3129.
        const hardDusk = dusky.replace(
            'glow: (paint: dusk, blur: 3mm,',
            'glow: (paint: dusk, blur: 0mm,',
        );
        const typedAt = (await state()).cursor;
        await openSourcePane(b);
        await caretAtOffset(
            b,
            dusky.indexOf('paint: dusk, blur: 3mm') + 'paint: dusk, blur: 3'.length,
        );
        await b.key('Backspace');
        await b.type('0');
        await b.wait(async () => (await source()) === hardDusk);
        await b.wait(async () =>
            (await state()).problems?.some(
                (problem) =>
                    problem.code === 3129 &&
                    problem.from === hardDusk.indexOf('paint: dusk, blur: 0mm') + 7,
            ),
        );
        // Back through each typed step, then the swatch.
        while ((await state()).cursor > typedAt) {
            const was = (await state()).cursor;
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).cursor < was);
        }
        await until(dusky);
        await undo(example);

        stage = 'the feather: a length in millimetres, one Undo step; empty removes it';
        await pick('feather');
        assert.equal(await value(hook('group.feather')), '4');
        await fill(hook('group.feather'), '6');
        const softer6 = example.replace('feather: 4mm', 'feather: 6mm');
        await until(softer6);
        assert.notEqual((await effects(true))[0].png, feathers[0].png, 'a new mask');
        await fill(hook('group.feather'), '');
        await until(
            example.replace(
                '\\group(x: 0.6in, y: 2.75in, feather: 4mm)',
                '\\group(x: 0.6in, y: 2.75in)',
            ),
        );
        assert.equal(
            (await effects(true)).length,
            2,
            "no feather's mask; the ribbon's and the leaf's stay",
        );
        await undo(softer6);
        await undo(example);

        stage = 'a blurred shadow in CMYK prints its inks through a mask of its pixels';
        // The tag's group: the shadowed group whose shadow has no blur and moves 3/2 mm (the
        // heading's, in front, moves 0.6 mm).
        const shadowed = await b.evaluate(
            `[...document.querySelectorAll(${jsHook('layers.list', ' li')})].filter(e=>[...e.querySelectorAll(${jsHook('layers.badge')})].some(s=>s.textContent==='shadow')).map(e=>e.dataset.layer)`,
        );
        let tag = null;
        for (const key of shadowed) {
            await click(
                `${hook('layers.list')} [data-layer=${JSON.stringify(key)}] ${hook('layers.select')}`,
            );
            await groupReady();
            if (
                (await value(hook('group.shadow-blur'))) === '0' &&
                (await value(hook('group.shadow-x'))) === '3/2'
            ) {
                tag = key;
                break;
            }
        }
        assert(tag, "the tag's group in Layers");
        await fill(hook('group.shadow-blur'), '1');
        // The record written whole, as Properties writes a part.
        const inked = example.replace(
            'offset: (x: 1.5mm, y: 1.5mm),\n         blur: 0mm, opacity: 100%)',
            'offset: (x: 1.5mm, y: 1.5mm), blur: 1mm, opacity: 100%)',
        );
        await until(inked);
        // Its pixels now a mask (beside the feather's), over a rectangle of the inks' preview.
        assert.equal(
            (await effects(true)).length,
            4,
            "the feather's mask, the inked shadow's, the ribbon's and the leaf's",
        );
        assert.equal(
            await b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('g[mask] > path[data-graphic]')].filter(e=>e.getAttribute('data-graphic').endsWith(' 20 26 36')).length`,
            ),
            1,
            'one rectangle in the CMYK preview, through the mask',
        );
        await undo(example);

        stage = "text glows from its letters' outlines; blur 0 copies them as filled outlines";
        const neon = 'glow: (paint: (r: 255, g: 80, b: 170), blur: 2mm, opacity: 100%)';
        await pick('glow', true);
        assert.equal(await value(hook('group.glow-paint')), '#ff50aa');
        assert.equal(await value(hook('group.glow-blur')), '2');
        // Its PNG, after the arrow's: the word's letters as the engine drew them, the same bytes on
        // the native and the Wasm route (the provider's floats read alike), as the CLI writes them.
        assert.equal(
            first[4].tuple.split(' ')[2],
            '5fb87e769956584e8fbaf4a96ebdbac3e5659ca07cac9ef68e0166ec235301cd',
        );
        await fill(hook('group.glow-blur'), '1');
        const tighter = example.replace(neon, neon.replace('blur: 2mm', 'blur: 1mm'));
        await until(tighter);
        const tight = await effects();
        assert.equal(tight.length, 9);
        assert.notEqual(tight[4].png, first[4].png, "new pixels for the word's tighter glow");
        assert.equal(tight[3].png, first[3].png, "the arrow's glow untouched");
        await fill(hook('group.glow-blur'), '0');
        const flat = example.replace(neon, neon.replace('blur: 2mm', 'blur: 0mm'));
        await until(flat);
        assert.equal((await state()).renderStatus, 0);
        assert.equal((await effects()).length, 8, "no pixels for the word's hard glow");
        // The four letters of "Glow" again, each one filled outline and its stroke in the glow's
        // paint.
        assert.equal(
            await b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('path[data-graphic]')].filter(e=>e.getAttribute('data-graphic').endsWith(' 255 80 170')).length`,
            ),
            8,
            "the word's stroked letters copied in its glow's paint",
        );
        await undo(tighter);
        await undo(example);
        assert.equal((await effects())[4].png, first[4].png, "the word's glow again, exactly");
        // Typing in the word draws its glow again for the new letter, and only its glow.
        await openSourcePane(b);
        await caretAtOffset(b, example.indexOf('{Glow}') + 5);
        await b.type('s');
        const glows = example.replace('{Glow}', '{Glows}');
        await until(glows);
        const typed = await effects();
        assert.notEqual(typed[4].png, first[4].png, "the word's glow follows its new letter");
        assert.equal(typed[3].png, first[3].png, "the arrow's glow untouched");
        await undo(example);
        assert.equal((await effects())[4].png, first[4].png);

        stage = "an artwork's uses each glow in page space; turning one draws its glow again alone";
        assert.notEqual(first[5].png, first[6].png, 'the plain and the turned spark, each its own');
        // The turned use's image stands in page space, in a scope back to its group's coordinates.
        assert.equal(
            await b.evaluate(
                `(()=>{const i=[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg[data-image]')].find(e=>e.getAttribute('data-image').split(' ')[2]===${JSON.stringify(first[6].tuple.split(' ')[2])});return i.parentElement.getAttribute('transform')?.startsWith('matrix(')&&i.parentElement.childElementCount===1})()`,
            ),
            true,
        );
        // The turned spark's own group: a transform and nothing else.
        const turned = await b.evaluate(
            `(()=>{let k=null;for(const e of document.querySelectorAll(${jsHook('layers.list', ' li')}))if([...e.querySelectorAll(${jsHook('layers.badge')})].map(s=>s.textContent).join()==='transform'){k=e.dataset.layer;break}return k})()`,
        );
        assert(turned, 'the turned spark in Layers');
        await click(
            `${hook('layers.list')} [data-layer=${JSON.stringify(turned)}] ${hook('layers.select')}`,
        );
        await groupReady();
        assert.equal(await value(hook('group.rotation')), '30');
        await fill(hook('group.rotation'), '45');
        const turned45 = example.replace(
            'rotation: 30deg, scale: 120%',
            'rotation: 45deg, scale: 120%',
        );
        await until(turned45);
        const regrown = await effects();
        assert.notEqual(regrown[6].png, first[6].png, "new pixels for the turned spark's glow");
        assert.equal(regrown[5].png, first[5].png, "the plain spark's glow untouched");
        await undo(example);
        assert.equal((await effects())[6].png, first[6].png);

        stage =
            "a mask's body glows in the masked group's coordinates; an artwork in text casts its shadow where it stands";
        // The leaf's glow stands inside its mask, in a scope of its own back to the mask's
        // coordinates; the chip's shadow, set in the notes' text, in a scope back to its line's.
        const wrapped = (digest) =>
            b.evaluate(
                `(()=>{const i=[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg[data-image]')].find(e=>e.getAttribute('data-image').split(' ')[2]===${JSON.stringify(digest)});return !!i&&i.parentElement.getAttribute('transform')?.startsWith('matrix(')&&i.parentElement.childElementCount===1})()`,
            );
        assert.equal(await wrapped(feathers[2].tuple.split(' ')[2]), true, "the leaf mask's glow");
        assert.equal(await wrapped(first[8].tuple.split(' ')[2]), true, "the chip's shadow");
        await pick('mask');
        assert.equal(await value(hook('group.rotation')), '-6');
        await fill(hook('group.rotation'), '20');
        const leaf20 = example.replace(
            'rotation: -6deg, mask: halo',
            'rotation: 20deg, mask: halo',
        );
        await until(leaf20);
        const remasked = await effects(true);
        assert.notEqual(remasked[2].png, feathers[2].png, "new pixels for the leaf mask's glow");
        assert.equal(remasked[0].png, feathers[0].png, "the feather's mask untouched");
        assert.equal(remasked[1].png, feathers[1].png, "the ribbon's glow untouched");
        assert.equal((await effects())[8].png, first[8].png, "the chip's shadow untouched");
        await undo(example);
        assert.equal((await effects(true))[2].png, feathers[2].png);

        stage = "the heading's hard shadow copies its letters and the dot set in its text";
        assert.equal(
            await b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('path[data-graphic]')].filter(e=>e.getAttribute('data-graphic').endsWith(' 190 200 225')).length`,
            ),
            25,
            "the heading's 24 letters and its dot, in the shadow's paint",
        );

        stage = 'an object in glowing text glows with it, one with an effect of its own too';
        const objected = [
            '\\artwork(dot){\\rectangle(x: 0in, y: 0in, width: 4mm, height: 4mm, fill: black)}',
            '\\story(s, through: [f]){Words \\group(width: 4mm, height: 4mm){\\dot} after.}',
            '\\page(p, width: 6in, height: 9in){',
            '  \\group(glow: black){\\frame(f, x: 1in, y: 1in, width: 4in, height: 1in)}',
            '}',
            '',
        ].join('\n');
        await b.files(hook('file.open-input'), [
            await (async () => {
                const at = path.join(directory, 'objected.litryn');
                await fs.writeFile(at, objected);
                return at;
            })(),
        ]);
        await b.wait(async () => (await source()) === objected);
        await ready();
        assert.equal((await state()).renderStatus, 0);
        assert.equal((await effects()).length, 1, 'one glow, over the words and the dot');
        // The dot's records are the group's: inside its outer scope, after the glow's image.
        assert.equal(
            await b.evaluate(
                `(()=>{const i=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('svg[data-image]');return !!i.parentElement.querySelector('path[data-graphic]')})()`,
            ),
            true,
        );
        const nested = objected.replace(
            '{\\rectangle(x: 0in, y: 0in, width: 4mm, height: 4mm, fill: black)}',
            '{\\group(shadow: black){\\rectangle(x: 0in, y: 0in, width: 4mm, height: 4mm, fill: black)}}',
        );
        await b.files(hook('file.open-input'), [
            await (async () => {
                const at = path.join(directory, 'nested.litryn');
                await fs.writeFile(at, nested);
                return at;
            })(),
        ]);
        await b.wait(async () => (await source()) === nested);
        await ready();
        assert.equal((await state()).renderStatus, 0);
        assert.equal(
            (await effects()).length,
            2,
            "the glow, and the object's own shadow inside it",
        );

        stage = 'effects from a mask, a use that glows and stroked text';
        const sources = [
            '\\artwork(m){\\ellipse(x: 0in, y: 0in, width: 1in, height: 0.5in, fill: black)}',
            '\\artwork(sq){\\group(glow: (paint: (r: 0, g: 160, b: 250), blur: 1mm)){\\rectangle(x: 0in, y: 0in, width: 0.5in, height: 0.5in, fill: black)}}',
            '\\story(s, through: [f]){\\format(text-stroke: (paint: black, width: 1pt)){Stroked}}',
            '\\page(p, width: 6in, height: 9in){',
            '  \\group(x: 1in, y: 1in, shadow: black, mask: m){\\rectangle(x: 0in, y: 0in, width: 1in, height: 0.5in, fill: black)}',
            '  \\group(x: 3in, y: 1in, shadow: black){\\sq}',
            '  \\group(x: 1in, y: 5in, glow: (paint: black, blur: 1mm)){\\frame(f, x: 0in, y: 0in, width: 4in, height: 1in)}',
            '}',
            '',
        ].join('\n');
        await b.files(hook('file.open-input'), [
            await (async () => {
                const at = path.join(directory, 'sources.litryn');
                await fs.writeFile(at, sources);
                return at;
            })(),
        ]);
        await b.wait(async () => (await source()) === sources);
        await ready();
        assert.equal((await state()).renderStatus, 0);
        // The masked group's shadow, the use's shadow and its own glow, the text's glow: four
        // images, none in a mask.
        assert.equal((await effects()).length, 4);
        assert.equal((await effects(true)).length, 0);
        // Under a hard shadow, the use's glow is copied through a mask of its pixels.
        await openSourcePane(b);
        await caretAtOffset(b, sources.indexOf('shadow: black){\\sq}') + 'shadow: '.length);
        for (let k = 0; k < 'black'.length; ++k) await b.key('Delete');
        await b.type('(blur: 0mm)');
        const hardUse = sources.replace('shadow: black){\\sq}', 'shadow: (blur: 0mm)){\\sq}');
        await until(hardUse);
        assert.equal((await state()).renderStatus, 0);
        assert.equal((await effects()).length, 3, 'no pixels of its own for the hard shadow');
        assert.equal((await effects(true)).length, 1, "the use's glow copied inside a mask");

        stage = "no count of pixels: a card as large as the page, and the raster's side";
        // A tight shadow under a card as large as the page: 4.2 million pixels at 300 per inch,
        // past the 4 million an effect once had, composes; 230 inches across is problem 3133.
        const large = [
            '\\story(s, through: [f]){A card as large as the page.}',
            '\\page(p, width: 6in, height: 8in){',
            '  \\group(x: 0.1in, y: 0.1in, shadow: (blur: 0.3mm)){\\rectangle(x: 0in, y: 0in, width: 5.8in, height: 7.8in, fill: (r: 250, g: 246, b: 236))}',
            '  \\frame(f, x: 0.5in, y: 0.5in, width: 4in, height: 1in)',
            '}',
            '',
        ].join('\n');
        // The same card's shadow at a 2mm blur, 50 pixels an inch: installed and drawn.
        const coarse = large.replace('blur: 0.3mm', 'blur: 2mm');
        await b.files(hook('file.open-input'), [
            await (async () => {
                const at = path.join(directory, 'coarse.litryn');
                await fs.writeFile(at, coarse);
                return at;
            })(),
        ]);
        await b.wait(async () => (await source()) === coarse);
        await ready();
        assert.equal((await effects()).length, 1, 'the coarse shadow is drawn');
        await b.files(hook('file.open-input'), [
            await (async () => {
                const at = path.join(directory, 'large.litryn');
                await fs.writeFile(at, large);
                return at;
            })(),
        ]);
        await b.wait(async () => (await source()) === large);
        // 4.2 million pixels computed (and verified) in the worker and a 22 MB page to install:
        // bounded work, so up to a minute.
        await ready(2400);
        assert.equal((await state()).renderStatus, 0);
        assert.equal((await effects()).length, 1, 'the page-size shadow is drawn');
        await openSourcePane(b);
        await caretAtOffset(b, large.indexOf('width: 5.8in') + 'width: '.length);
        await b.type('22');
        const wide = large.replace('width: 5.8in', 'width: 225.8in');
        await b.wait(async () => (await source()) === wide);
        await b.wait(async () =>
            (await state()).problems?.some(
                (problem) =>
                    problem.code === 3133 && problem.from === wide.indexOf('shadow: (blur: 0.3mm)'),
            ),
        );
        assert.deepEqual(b.errors, []);
        console.log(
            "PASS shadows and glows: the example's effects are the engine's PNGs in the outer " +
                'scope; Properties writes one part at a time in one Undo step, empty restores the ' +
                'default, blur 0 draws a hard shadow as vector, and unticking removes the effect; a ' +
                'feather is its own mask, set and ' +
                "removed from Layers; text glows from its letters' outlines, copies them at blur 0, " +
                'an object in it glows with it, one with its own effect too; a mask, a use that ' +
                'glows and stroked text cast effects, a hard one copying the glow in a mask; a ' +
                'shadow under a page-size card composes and 225 inches across is 3133; ' +
                "the heading's hard shadow copies its letters and its dot; a mask's body glows where " +
                'the mask stands and an artwork set in text casts its shadow where it stands; each use of an artwork glows ' +
                'in page space and turning one draws its glow again alone; a blurred CMYK shadow is a ' +
                'mask over its inks; a skewed stroke glows; a swatch writes a gradient that spans a ' +
                'blurred glow, refused by a hard one',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close?.();
    await fs.rm(directory, { recursive: true, force: true });
}
