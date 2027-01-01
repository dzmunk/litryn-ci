import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    clickExample,
    closeEditStyle,
    closeSourcePane,
    openEditStyle,
    openSourcePane,
    setStyleField,
    styleReady,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
import { fieldControl, hook, hookKey, jsHook } from './editor_hooks.mjs';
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
// Hyphenation is on by default (LANGUAGE §6): the base style turns it off, so the Body style's
// paragraph alone hyphenates, and the automatic breaks counted are its.
const source = String.raw`\style(basic,font-family:"Tinos",font-size:12pt,language:"en-us",align:justify,hyphenate:false)
\document(style:basic)
\paginate(text,width:2.5in,margin:(top:0in,bottom:0in)){
\block(Body){Some hyphenation and ordinary words make a paragraph.}

Another paragraph.

\list{\item{Listed item}}

\figure{\group(width:0.5in,height:0.25in){\dot}\caption{Pictured}}

\block(align:end){\table(stroke:none){\row{Tabled | Celled}}}
}
\style(Body,hyphenate:true,stroke:(top:black),box-width:0.5in,inset:(top:2pt))
\artwork(dot){\rectangle(x:0in,y:0in,width:0.5in,height:0.25in,fill:(r:1,g:2,b:3))}
\style(Lead,caps:small)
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
                        `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
                    );
                } catch {
                    return false;
                }
            });
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        // Examples opens the document and then authorizes it. Wait for both operations
        // before reading its publication, even if the previous document was trusted.
        const openExample = async (name) => {
            const previous = (await state()).document;
            await click(hook('file.examples'));
            await clickExample(b, name);
            await b.wait(async () => {
                const s = await state();
                return s.document !== previous && s.authorized;
            });
            await ready();
        };
        // Properties for text shows the caret's paragraph as read now: its reading (the text's
        // data-revision) names the page's selection, and its fields are writable. The last reading
        // stands while the next is read, so a field's enabled state alone does not say which.
        const shown = `(()=>{const p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview,t=p?.commandSelection(p.publication),e=document.querySelector(${jsHook('properties.text')});return !!t&&!!e&&e.dataset.revision.endsWith(':'+t.join(':'))&&!document.querySelector(${JSON.stringify(fieldControl('paragraph.alignment'))}).disabled})()`;
        // A person chooses once the control is enabled: Properties for text's fields are disabled
        // until the caret's paragraph has been read and no input is pending.
        const choose = async (selector, v) => {
            await b.wait(() =>
                b.evaluate(
                    `!document.querySelector(${JSON.stringify(selector)})?.matches(':disabled')`,
                ),
            );
            await b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.value=${JSON.stringify(String(v))};e.dispatchEvent(new Event('change',{bubbles:true}));})()`,
            );
        };
        // An alignment's icon, clicked once enabled likewise.
        const align = async (v) => {
            const icon = `${hook('paragraph.alignment')} [data-value="${v}"]`;
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${JSON.stringify(icon)})?.disabled`),
            );
            await click(icon);
        };
        // A section's Enabled switch, pressed once enabled likewise.
        const flip = async (selector) => {
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${JSON.stringify(selector)})?.disabled`),
            );
            await click(selector);
        };
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `!!document.querySelector(".cm-content")&&!!document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await ready();
        const file = path.join(b.downloadDir, 'paragraph-controls.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await b.wait(async () => (await state()).document === '2');
        // The script-free fixture may already be authorized. Otherwise wait for the
        // new document's Trust control before using it.
        await b.wait(
            async () =>
                (await state()).authorized !==
                (await b.evaluate(`!document.querySelector(${jsHook('scripts.trust')}).hidden`)),
        );
        if (!(await state()).authorized) await click(hook('scripts.trust'));
        await b.wait(async () => (await state()).authorized);
        await ready();
        const first = async () => {
            const p = await b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),v=new DataView(w.litrynFlatPacket(d.native).buffer),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,p=136+n(64)*64+(n(128)?n(72)*56:0)+n(96)*104+n(104)*8,page=n(p+8),svg=w.document.querySelectorAll('svg.page')[page],pt=new w.DOMPoint(q(p+48)+(q(p+64)-q(p+48))*.05,(q(p+56)+q(p+72))/2).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+pt.x,y:r.y+pt.y};})()`,
            );
            await b.click(p.x, p.y);
            await b.wait(async () => b.evaluate(shown));
        };
        // Where a field's value comes from: its provenance mark's words.
        const origin = (field) =>
            b.evaluate(
                `document.querySelector(${JSON.stringify(hookKey('properties.origin', field))}).dataset.tooltip`,
            );
        // Reset: the provenance mark's menu.
        const reset = async (field) => {
            await click(hookKey('properties.origin', field));
            await click(hook('properties.reset'));
        };
        stage = 'caret-query';
        await first();
        assert.match(
            await b.evaluate(`document.querySelector(${jsHook('properties.summary')}).textContent`),
            /Body/,
        );
        assert.equal(await origin('hyphenate'), 'From the style Body');
        stage = 'the mark of a value opens the style that gives it';
        await click(hookKey('properties.origin', 'hyphenate'));
        await click(hook('properties.edit-style'));
        await styleReady(b, 'Body');
        await closeEditStyle(b);
        assert.equal((await state()).projection, source, 'which changes nothing');
        await first();
        stage = 'relative leading at the page caret';
        await click(hook('menu.type'));
        await click(hook('type.one-half'));
        const spaced = source.replace('\\block(Body', '\\block(Body, leading: 1.8em');
        await b.wait(async () => (await state()).projection === spaced);
        await ready();
        await b.wait(() => b.evaluate(shown));
        assert.equal(await origin('leading'), 'Written on this paragraph');
        await click(hook('edit.undo'));
        await b.wait(async () => (await state()).projection === source);
        await ready();
        await first();
        stage = 'paragraph box';
        const paint = (value) =>
            b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${jsHook('paragraph.box')});return e&&!e.disabled&&e.getAttribute('aria-checked')===${JSON.stringify(String(value))}})()`,
                ),
            );
        // The style paints only the top rule. Turning off writes both overrides.
        // The inset and the style keep their bytes. Each switch is one Undo.
        await paint(true);
        const noPaint = source.replace('\\block(Body', '\\block(Body, stroke: none, fill: none');
        await flip(hook('paragraph.box'));
        await b.wait(async () => (await state()).projection === noPaint);
        await ready();
        await paint(false);
        await flip(hook('paragraph.box'));
        await b.wait(
            async () =>
                (await state()).projection === noPaint.replace('stroke: none', 'stroke: black'),
        );
        await ready();
        await paint(true);
        for (const original of [noPaint, source]) {
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).projection === original);
            await ready();
        }
        await first();
        await paint(true);
        stage = 'local-off';
        const before = await state();
        assert(before.usage.automaticBreaks > 0);
        await flip(hook('paragraph.hyphenation'));
        await b.wait(async () => (await state()).revision !== before.revision);
        await ready();
        assert.equal(
            (await state()).projection,
            source.replace('\\block(Body', '\\block(Body, hyphenate: false'),
        );
        await b.wait(async () => b.evaluate(shown));
        assert.equal(await origin('hyphenate'), 'Written on this paragraph');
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
        await reset('hyphenate');
        await b.wait(async () => (await state()).revision !== off.revision);
        await ready();
        assert((await state()).projection.includes('\\block(Body){')); // the reset option leaves with its comma
        await b.wait(async () => b.evaluate(shown));
        assert.equal(await origin('hyphenate'), 'From the style Body');
        assert.equal((await state()).usage.automaticBreaks, before.usage.automaticBreaks);
        // Direction (LANGUAGE §6): the paragraph set right to left writes its block's option
        // and paints another page, its rule (box-width: 0.5in) at its start edge, now the right
        // one; Reset removes it.
        stage = 'direction';
        const rule = () =>
            b.evaluate(
                `(()=>{const s=document.querySelector(${jsHook('preview.frame')}).contentWindow.document.querySelector('svg.page'),p=[...s.querySelectorAll('path[stroke]')].filter(e=>e.getAttribute('fill')==='none');return p.length?Math.min(...p.map(e=>e.getBBox().x)):null})()`,
            );
        const start = await rule();
        assert.notEqual(start, null);
        assert.equal(await origin('direction'), "Default: the engine's default");
        const ltr = await state();
        await choose(fieldControl('paragraph.direction'), 2);
        await b.wait(async () => (await state()).revision !== ltr.revision);
        await ready();
        assert.equal(
            (await state()).projection,
            source.replace('\\block(Body', '\\block(Body, direction: rtl'),
        );
        await b.wait(async () => b.evaluate(shown));
        assert.equal(await origin('direction'), 'Written on this paragraph');
        assert((await rule()) > start);
        const rtl = await state();
        await reset('direction');
        await b.wait(async () => (await state()).revision !== rtl.revision);
        await ready();
        assert.equal((await state()).projection, source);
        assert.equal(await rule(), start);
        // So does choosing From its text.
        await choose(fieldControl('paragraph.direction'), 2);
        await b.wait(async () => (await state()).projection.includes('direction: rtl'));
        await ready();
        await b.wait(async () => b.evaluate(shown));
        await choose(fieldControl('paragraph.direction'), 0);
        await b.wait(async () => (await state()).projection === source);
        await ready();
        // Alignment: Justify all lines (`full-justify`, LANGUAGE §6) writes the block's option;
        // Reset removes it.
        stage = 'alignment';
        const justified = await state();
        await align(5);
        await b.wait(async () => (await state()).revision !== justified.revision);
        await ready();
        assert.equal(
            (await state()).projection,
            source.replace('\\block(Body', '\\block(Body, align: full-justify'),
        );
        await b.wait(async () => b.evaluate(shown));
        const beforeEnd = await state();
        await align(6);
        await b.wait(async () => (await state()).revision !== beforeEnd.revision);
        await ready();
        assert.equal(
            (await state()).projection,
            source.replace('\\block(Body', '\\block(Body, align: end-justify'),
        );
        await b.wait(async () => b.evaluate(shown));
        for (const [value, name] of [
            [7, 'outside'],
            [8, 'inside'],
        ]) {
            const previous = await state();
            await align(value);
            await b.wait(async () => (await state()).revision !== previous.revision);
            await ready();
            assert.equal(
                (await state()).projection,
                source.replace('\\block(Body', '\\block(Body, align: ' + name),
            );
            await b.wait(async () => b.evaluate(shown));
        }
        const full = await state();
        await reset('align');
        await b.wait(async () => (await state()).revision !== full.revision);
        await ready();
        assert.equal((await state()).projection, source);
        // A composition field of the caret's paragraph (LANGUAGE §6): its block takes the
        // option, and Reset removes it; Undo below goes back through both.
        stage = 'local-composition';
        const penalty = `${hookKey('paragraph.value', 'scoring.auto-hyphen-penalty')} input`;
        const unwritten = await state();
        await b.reveal(penalty);
        await b.evaluate(
            `(()=>{const e=document.querySelector(${JSON.stringify(penalty)});e.focus();e.value='70'})()`,
        );
        await b.key('Enter');
        await b.wait(async () => (await state()).revision !== unwritten.revision);
        await ready();
        assert(
            (await state()).projection.includes(
                '\\block(Body, scoring: (auto-hyphen-penalty: 70)){',
            ),
        );
        await b.wait(async () =>
            b.evaluate(`!document.querySelector(${JSON.stringify(penalty)}).disabled`),
        );
        assert.equal(await origin('scoring.auto-hyphen-penalty'), 'Written on this paragraph');
        const penalised = await state();
        await reset('scoring.auto-hyphen-penalty');
        await b.wait(async () => (await state()).revision !== penalised.revision);
        await ready();
        // The record's last part goes with its record.
        assert.equal((await state()).projection, source);
        // Character, Keeps and breaks and Paragraph box (LANGUAGE §6): a size, a keep and a
        // fill written on the caret's paragraph, each one Undo step; the style's box width shows
        // where it comes from.
        stage = 'own-fields';
        const own = (name, tag = 'input') => `${hookKey('paragraph.field', name)} ${tag}`;
        assert.equal(await origin('box-width'), 'From the style Body');
        assert.equal(
            await b.evaluate(`document.querySelector(${JSON.stringify(own('box-width'))}).value`),
            '0.5in',
        );
        const type = async (name, value) => {
            const from = await state();
            await b.reveal(own(name));
            await b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(own(name))});e.focus();e.value=${JSON.stringify(value)}})()`,
            );
            await b.key('Enter');
            // Not written: what the field and the panel showed says why.
            await b
                .wait(async () => (await state()).revision !== from.revision)
                .catch(async (error) => {
                    const seen = await b.evaluate(
                        `(()=>{const e=document.querySelector(${JSON.stringify(own(name))});return JSON.stringify({disabled:e?.disabled,focused:document.activeElement===e,value:e?.value,errors:[...document.querySelectorAll(${jsHook('paragraph.error')})].map((x)=>x.textContent).join('|'),notice:document.querySelector(${jsHook('status.notice')})?.textContent})})()`,
                    );
                    throw Error(`${name} typed ${value} was not written: ${seen}`, {
                        cause: error,
                    });
                });
            await ready();
            await b.wait(async () => b.evaluate(shown));
        };
        // Counts take arithmetic and steps. Each change writes just this paragraph.
        stage = 'paragraph-count';
        await type('orphans', '1+2');
        assert.equal(
            (await state()).projection,
            source.replace('\\block(Body', '\\block(Body, orphans: 3'),
        );
        await b.key('ArrowUp');
        await b.wait(
            async () =>
                (await state()).projection ===
                source.replace('\\block(Body', '\\block(Body, orphans: 4'),
        );
        await ready();
        for (const before of [source.replace('\\block(Body', '\\block(Body, orphans: 3'), source]) {
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).projection === before);
            await ready();
        }
        await first();
        stage = 'own-lengths';
        // A length is written in the unit typed (in points it would be 14.4pt).
        await type('font-size', '0.2in');
        assert.equal(
            (await state()).projection,
            source.replace('\\block(Body', '\\block(Body, font-size: 0.2in'),
        );
        assert.equal(await origin('font-size'), 'Written on this paragraph');
        const sized = await state();
        await choose(own('keep-together', '.kit-dropdown__trigger'), 'true');
        await b.wait(async () => (await state()).revision !== sized.revision);
        await ready();
        await b.wait(async () => b.evaluate(shown));
        // A fill naming no colour is refused, the notice naming it and what a fill takes.
        const kept = await state();
        await b.reveal(own('fill'));
        await b.evaluate(
            `(()=>{const e=document.querySelector(${JSON.stringify(own('fill'))});e.focus();e.value='linen'})()`,
        );
        await b.key('Enter');
        const refusal = `[...document.querySelectorAll(${jsHook('paragraph.error')})].map((e)=>e.textContent).join('')`;
        await b.wait(async () => /Fill linen: .*names no colour/i.test(await b.evaluate(refusal)));
        assert.match(await b.evaluate(refusal), /black, white, paper, registration, red/);
        assert.equal((await state()).revision, kept.revision);
        await type('fill', 'white');
        assert.equal(
            (await state()).projection,
            source.replace(
                '\\block(Body',
                '\\block(Body, font-size: 0.2in, keep-together: true, fill: white',
            ),
        );
        assert.equal(await origin('fill'), 'Written on this paragraph');
        // A rule below and its width: the paragraph's own stroke, one Undo step each.
        await type('rule-bottom', 'black');
        await type('rule-bottom-width', '2pt');
        // Body draws the rule above: the paragraph's stroke writes the rule below alone, which
        // merges with Body's, the list's own spacing followed.
        assert.equal(
            (await state()).projection,
            source.replace(
                '\\block(Body',
                '\\block(Body, stroke: (bottom: (paint: black, width: 2pt)), font-size: 0.2in, keep-together: true, fill: white',
            ),
        );
        assert.equal(
            await b.evaluate(
                `document.querySelector(${JSON.stringify(own('rule-bottom-width'))}).value`,
            ),
            '2',
        );
        assert.equal(await origin('rule-bottom'), 'Written on this paragraph');
        // Reset on the width leaves the rule its paint and its line's own width.
        const wide = await state();
        await reset('rule-bottom-width');
        await b.wait(async () => (await state()).revision !== wide.revision);
        await ready();
        assert((await state()).projection.includes('\\block(Body, stroke: (bottom: black),'));
        for (let i = 0; i < 6; i++) {
            const old = (await state()).revision;
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).revision !== old);
            await ready();
        }
        assert.equal((await state()).projection, source);
        // The inset by side (LANGUAGE §6): Top shows Body's side, as Body's; Left, typed, is the
        // paragraph's own side, written alone, which merges with Body's; one Undo step.
        stage = 'inset-sides';
        const visible = (name) =>
            b.evaluate(
                `!document.querySelector(${JSON.stringify(hookKey('paragraph.field', name))}).hidden`,
            );
        assert(await visible('inset'));
        assert(!(await visible('inset-top')));
        await choose(hook('paragraph.inset-side'), 'inset-top');
        assert(await visible('inset-top'));
        assert(!(await visible('inset')));
        assert.equal(
            await b.evaluate(`document.querySelector(${JSON.stringify(own('inset-top'))}).value`),
            '2',
        );
        assert.equal(await origin('inset-top'), 'From the style Body');
        await choose(hook('paragraph.inset-side'), 'inset-left');
        assert.equal(await origin('inset-left'), "Default: the document's or the engine's");
        await type('inset-left', '1+2');
        assert.equal(
            (await state()).projection,
            source.replace('\\block(Body', '\\block(Body, inset: (left: 3pt)'),
        );
        assert.equal(await origin('inset-left'), 'Written on this paragraph');
        assert.equal(await origin('inset-top'), 'From the style Body');
        const sided = (await state()).revision;
        await click(hook('edit.undo'));
        await b.wait(async () => (await state()).revision !== sided);
        await ready();
        assert.equal((await state()).projection, source);
        await choose(hook('paragraph.inset-side'), 'inset');
        // The first line's style, chosen among the named styles: one the line cannot take (Body,
        // which sets the paragraph's box) is refused, Lead is written on the paragraph.
        // Undo left the caret where its last change was: it is placed in this paragraph.
        await first();
        const plain = await state();
        await b.reveal(own('first-line-style', '.kit-dropdown__trigger'));
        await b.evaluate(
            `document.querySelector(${JSON.stringify(own('first-line-style', '.kit-dropdown__trigger'))}).focus()`,
        );
        await choose(own('first-line-style', '.kit-dropdown__trigger'), 'Body');
        const paragraphRefusal = `[...document.querySelectorAll(${jsHook('paragraph.error')})].map((e)=>e.textContent).join('')`;
        await b.wait(async () =>
            /First line style Body: .*first line's style sets/.test(
                await b.evaluate(paragraphRefusal),
            ),
        );
        assert.equal((await state()).revision, plain.revision);
        // A refused field leaves the page without its caret: it is placed again.
        await first();
        await choose(own('first-line-style', '.kit-dropdown__trigger'), 'Lead');
        await b.wait(async () => (await state()).revision !== plain.revision);
        await ready();
        assert.equal(
            (await state()).projection,
            source.replace('\\block(Body', '\\block(Body, first-line-style: Lead'),
        );
        // The paragraph is read again after the change lands.
        await b.wait(
            async () => (await origin('first-line-style')) === 'Written on this paragraph',
        );
        {
            const old = (await state()).revision;
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).revision !== old);
            await ready();
        }
        assert.equal((await state()).projection, source);
        stage = 'advanced';
        // Edit Style sets a shared style's composition, the style chosen first.
        await openEditStyle(b, 'Body');
        const prior = await state();
        await setStyleField(b, 'scoring.auto-hyphen-penalty', '40');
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
        assert((await state()).projection.includes('auto-hyphen-penalty:40'));
        stage = 'preset';
        // Type › New Style from Preset… declares the style, then Edit Style shows it.
        await closeEditStyle(b);
        await click(hook('menu.type'));
        await click(hook('menu.style-new'));
        await b.wait(() =>
            b.evaluate(`document.querySelector(${jsHook('new-style.dialog')})?.open===true`),
        );
        await b.evaluate(
            `(()=>{const e=document.querySelector(${JSON.stringify(fieldControl('new-style.name'))});e.value="BookBody";e.dispatchEvent(new Event('input',{bubbles:true}))})()`,
        );
        const a = await state();
        await click(hook('new-style.create'));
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
        await styleReady(b, 'BookBody');
        if (process.env.LITRYN_AUTHORING_SCREENSHOTS)
            await b.screenshot(
                path.join(
                    process.env.LITRYN_AUTHORING_SCREENSHOTS,
                    `${route}-${browser}-styles.png`,
                ),
            );
        stage = 'undo';
        await closeEditStyle(b);
        for (let i = 0; i < 4; i++) {
            const old = (await state()).revision;
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).revision !== old);
            await ready();
        }
        assert.equal((await state()).projection, source);
        // A list item's, a caption's and a table cell's own composition and paragraph style
        // (LANGUAGE §6 step 1): the controls write the element's own options. The table's row
        // is the page's last line of text, the caption the line before it, the item's last line
        // the one above the picture (the widest gap between lines, the picture having no glyphs);
        // the click takes that line's last glyph, past the item's marker and the caption's label
        // ("Figure 1.", which takes no caret), and in the row the second cell's. It is made once
        // that place stands still (`clickAt`): a window just resized is laid out again at the
        // page's next frame, where the menu bar's title leaves its own row and the page rises by
        // that row, so a place read sooner lies on the picture below the item's line.
        const clickLine = async (line) => {
            await b.clickAt(
                `()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,ins=w.litrynPreviewInstallation,p=w.litrynPreview;if(!ins||!p)return null;const g=ins.glyphs(p.publication).filter(g=>g.page===0&&g.ink),ys=[...new Set(g.map(g=>Math.round(g.matrix[5]*100)))].sort((a,b)=>a-b);let k=ys.length-(${JSON.stringify(line)}==='caption'?2:1);if(${JSON.stringify(line)}==='item'){let gap=-1;for(let i=0;i+1<ys.length;i++)if(ys[i+1]-ys[i]>gap){gap=ys[i+1]-ys[i];k=i;}}const l=g.filter(g=>Math.round(g.matrix[5]*100)===ys[k]).sort((a,b)=>b.ink[0]-a.ink[0])[0],svg=w.document.querySelectorAll('svg.page')[0];if(!l||!svg)return null;const q=svg.createSVGPoint();q.x=(l.ink[0]+l.ink[2])/2;q.y=(l.ink[1]+l.ink[3])/2;const s=q.matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+s.x,y:r.y+s.y,within:f}}`,
            );
            await b.wait(async () => b.evaluate(shown));
        };
        // A change made in the controls shows its paragraph again once it lands (`caret`); after
        // Undo the controls show wherever the restored caret stands, so the check waits for none.
        const changed = async (from, expected, caret = true) => {
            await b.wait(async () => (await state()).revision !== from.revision);
            await ready();
            assert.equal((await state()).projection, expected);
            if (caret) await b.wait(async () => b.evaluate(shown));
        };
        stage = 'item';
        await b.viewport(1440, 1000);
        await clickLine('item');
        let was = await state();
        await align(2);
        await changed(was, source.replace('\\item{Listed', '\\item(align: center){Listed'));
        assert.equal(await origin('align'), 'Written on this paragraph');
        was = await state();
        await reset('align');
        await changed(was, source);
        was = await state();
        await choose(fieldControl('style-bar.paragraph'), 'Body');
        await changed(was, source.replace('\\item{Listed', '\\item(style: Body){Listed'));
        assert.equal(await origin('hyphenate'), 'From the style Body');
        // None removes the style the item names itself; Undo gives it back. Each Undo keeps the
        // caret where it stood at its step (EDITING "Undo and Redo"), so Properties still shows
        // the item.
        was = await state();
        await choose(fieldControl('style-bar.paragraph'), '');
        await changed(was, source);
        was = await state();
        await click(hook('edit.undo'));
        await changed(was, source.replace('\\item{Listed', '\\item(style: Body){Listed'));
        was = await state();
        await click(hook('edit.undo'));
        await changed(was, source);
        // The list round the item: List writes its marker on the \list, and its mark's Reset
        // removes it, one Undo step each; a bulleted list shows no Numbering.
        stage = 'list';
        await clickLine('item');
        const listField = (name) => `${hookKey('paragraph.list-field', name)} input`;
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('paragraph.list')}).hidden`),
        );
        assert.ok(
            await b.evaluate(
                `document.querySelector(${JSON.stringify(hookKey('paragraph.list-field', 'numbering'))}).hidden`,
            ),
        );
        was = await state();
        await b.reveal(listField('marker'));
        await b.evaluate(
            `(()=>{const e=document.querySelector(${JSON.stringify(listField('marker'))});e.focus();e.value='–'})()`,
        );
        await b.key('Enter');
        await changed(was, source.replace('\\list{', '\\list(marker: "–"){'));
        assert.equal(await origin('list.marker'), 'Written on this list');
        // Undo and Redo of the list's option keep the caret in the item, so Properties keeps
        // showing its list rather than the page.
        was = await state();
        await click(hook('edit.undo'));
        await changed(was, source);
        assert.ok(await b.evaluate(`!document.querySelector(${jsHook('paragraph.list')}).hidden`));
        was = await state();
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('menu-bar.redo')}).disabled`),
        );
        await click(hook('edit.redo'));
        await changed(was, source.replace('\\list{', '\\list(marker: "–"){'));
        assert.equal(await origin('list.marker'), 'Written on this list');
        was = await state();
        await reset('list.marker');
        await changed(was, source);
        stage = 'caption';
        await clickLine('caption');
        was = await state();
        // The caption takes its style's hyphenation off: the switch turns it on here.
        await flip(hook('paragraph.hyphenation'));
        await changed(was, source.replace('\\caption{', '\\caption(hyphenate: true){'));
        assert.equal(await origin('hyphenate'), 'Written on this paragraph');
        was = await state();
        await reset('hyphenate');
        await changed(was, source);
        // The figure round the caption: Numbering numbers every figure, written into a new `for:`
        // style, and starts this one, written on it; each mark's Reset removes what it wrote.
        stage = 'figure-numbering';
        const countedField = (name) => `${hookKey('paragraph.numbering-field', name)} input`;
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('paragraph.numbering')}).hidden`),
        );
        assert.match(
            await b.evaluate(
                `document.querySelector(${jsHook('paragraph.numbering-of')}).textContent`,
            ),
            /numbering of figures$/,
        );
        assert.ok(
            await b.evaluate(
                `document.querySelector(${JSON.stringify(hookKey('paragraph.numbering-field', 'mark-style'))}).hidden`,
            ),
            'a mark style is a note’s',
        );
        const typeInto = async (selector, text) => {
            await b.reveal(selector);
            await b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.focus();e.value=${JSON.stringify(text)}})()`,
            );
            await b.key('Enter');
        };
        was = await state();
        await typeInto(countedField('numbering'), 'roman');
        await changed(was, `${source}\\style(for: \\figure, numbering: roman)\n`);
        assert.equal(await origin('counted.numbering'), 'Written on the style for figures');
        was = await state();
        await reset('counted.numbering');
        await changed(was, source);
        // Label style styles every figure's label alone, written into the kind's `for:` style.
        was = await state();
        await typeInto(countedField('label-style'), 'Lead');
        await changed(was, `${source}\\style(for: \\figure, label-style: Lead)\n`);
        assert.equal(await origin('counted.label-style'), 'Written on the style for figures');
        was = await state();
        await reset('counted.label-style');
        await changed(was, source);
        was = await state();
        await typeInto(countedField('start'), '3');
        await changed(was, source.replace('\\figure{', '\\figure(start: 3){'));
        assert.equal(await origin('counted.start'), 'Written on this one');
        was = await state();
        await click(hook('edit.undo'));
        await changed(was, source, false);
        // Its Style names one of the document's styles; one that sets nothing a figure takes (its
        // counter and its wrap) is refused, saying so, and nothing changes.
        const countedStyle = `${hookKey('paragraph.numbering-field', 'style')} .kit-dropdown__trigger`;
        const numberingRefusal = `document.querySelector(${jsHook('paragraph.numbering-error')}).textContent`;
        await clickLine('caption');
        was = await state();
        await choose(countedStyle, 'Body');
        await b.wait(async () =>
            /sets nothing this element takes/.test(await b.evaluate(numberingRefusal)),
        );
        assert.equal((await state()).revision, was.revision);
        // A bare cell is written as the one \cell holding its text; a Reset leaves that \cell,
        // and Undo the bare cell.
        stage = 'cell';
        await clickLine('cell');
        // A table inherits as a heading does (LANGUAGE §6 step 4): its cell's alignment is the
        // enclosing block's until the cell sets its own.
        assert.equal(await origin('align'), 'From an enclosing block');
        was = await state();
        await align(2);
        const celled = source.replace('| Celled}', '| \\cell(align: center){Celled}}');
        await changed(was, celled);
        assert.equal(await origin('align'), 'Written on this paragraph');
        was = await state();
        await reset('align');
        await changed(was, source.replace('| Celled}', '| \\cell{Celled}}'));
        for (const expected of [celled, source]) {
            was = await state();
            await click(hook('edit.undo'));
            await changed(was, expected, false);
        }
        // The table's Style, written on the \table; None removes it.
        await clickLine('cell');
        was = await state();
        await choose(countedStyle, 'Body');
        await changed(was, source.replace('\\table(stroke:none', '\\table(stroke:none,style:Body'));
        assert.equal(await origin('counted.style'), 'Written on this one');
        was = await state();
        await choose(countedStyle, '');
        await changed(was, source);
        // The Source caret in a paragraph's text: Properties reads the paragraph it maps to on the
        // page and writes it, one Undo step.
        stage = 'source-caret';
        await openSourcePane(b);
        const sourceCaret = async (offset) => {
            const p = await b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({effects:v.constructor.scrollIntoView(${offset},{y:'center'})});const k=v.coordsAtPos(${offset});if(!k)throw Error('Source position not shown');return{x:k.left+0.5,y:(k.top+k.bottom)/2}})()`,
            );
            await b.click(p.x, p.y);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const s=document.querySelector('.cm-content').cmTile.root.view.state.selection.main;return s.empty&&s.head===${offset}})()`,
                ),
            );
        };
        // What Properties reads at the document's revision, and whether its fields can be written,
        // named on a timeout.
        const inSource = async (offset) => {
            const at = await state();
            await b
                .wait(() =>
                    b.evaluate(
                        `(()=>{const e=document.querySelector(${jsHook('properties.text')});return !!e&&e.dataset.revision.startsWith('${at.document}:${at.revision}:')&&e.dataset.revision.endsWith(':source:${offset}:${offset}')&&!document.querySelector(${JSON.stringify(fieldControl('paragraph.alignment'))}).disabled})()`,
                    ),
                )
                .catch(async (error) => {
                    const shown = await b.evaluate(
                        `(()=>{const e=document.querySelector(${jsHook('properties.text')});return JSON.stringify({read:e?.dataset.revision,disabled:document.querySelector(${JSON.stringify(fieldControl('paragraph.alignment'))})?.disabled,active:document.activeElement?.outerHTML.slice(0,120),notice:document.querySelector(${jsHook('status.notice')})?.textContent})})()`,
                    );
                    throw Error(
                        `${error.message}: Properties at ${offset} of ${at.revision}: ${shown}`,
                    );
                });
        };
        const body = source.indexOf('hyphenation and') + 4;
        await sourceCaret(body);
        await inSource(body);
        assert.equal(await origin('hyphenate'), 'From the style Body');
        was = await state();
        await flip(hook('paragraph.hyphenation'));
        await b.wait(async () => (await state()).revision !== was.revision);
        await ready();
        assert.equal(
            (await state()).projection,
            source.replace('\\block(Body', '\\block(Body, hyphenate: false'),
        );
        was = await state();
        await click(hook('edit.undo'));
        await changed(was, source, false);
        await closeSourcePane(b);
        // A field reading a shared value (the Shared values example): its link names the value,
        // and committing it asks; Change for All Readers writes the value's definition, one Undo
        // step.
        stage = 'shared-value';
        await openExample('Shared values');
        const shared = (await state()).projection;
        await openSourcePane(b);
        const lead = shared.indexOf('Two columns from') + 4;
        await sourceCaret(lead);
        await inSource(lead);
        const linkOf = JSON.stringify(hookKey('properties.link', 'space-after'));
        await b.wait(() => b.evaluate(`!document.querySelector(${linkOf}).hidden`));
        assert.equal(
            await b.evaluate(`document.querySelector(${linkOf}).dataset.tooltip`),
            'Reads the shared value gutter',
        );
        was = await state();
        await b.reveal(own('space-after'));
        await b.evaluate(
            `(()=>{const e=document.querySelector(${JSON.stringify(own('space-after'))});e.focus();e.value='0.125in'})()`,
        );
        await b.key('Enter');
        await click(hook('properties.link-all'));
        await b.wait(async () => (await state()).revision !== was.revision);
        await ready();
        assert.equal(
            (await state()).projection,
            shared.replace('\\let(gutter: 0.25in)', '\\let(gutter: 0.125in)'),
        );
        // Source's caret stands in its paragraph, one character on: read again as changed. Undo
        // takes it to the definition, in no paragraph's text, and Properties leaves the paragraph.
        await inSource(lead + 1);
        was = await state();
        await click(hook('edit.undo'));
        await changed(was, shared, false);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('properties.text')}).dataset.revision===''&&document.querySelector(${JSON.stringify(fieldControl('paragraph.alignment'))}).disabled`,
            ),
        );
        // A field written as an expression shows the value it gives; its glyph's Replace with
        // Fixed Value writes that value in the expression's place, one Undo step.
        stage = 'fixed-value';
        await sourceCaret(lead);
        await inSource(lead);
        const sizeLink = JSON.stringify(hookKey('properties.link', 'font-size'));
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${JSON.stringify(own('font-size'))})?.value==='16.5'&&!document.querySelector(${sizeLink}).hidden`,
            ),
        );
        was = await state();
        await click(hookKey('properties.link', 'font-size'));
        await click(hook('properties.link-replace'));
        await b.wait(async () => (await state()).revision !== was.revision);
        await ready();
        assert.equal(
            (await state()).projection,
            shared.replace('font-size: body-size * 3 / 2', 'font-size: 16.5pt'),
        );
        was = await state();
        await click(hook('edit.undo'));
        await changed(was, shared, false);
        // A field typed as an expression reading a shared value binds it: the paragraph's own
        // scope writes the expression, one Undo step, and its link mark then names the value. One
        // giving another kind (a colour where a length belongs) is refused, nothing written.
        stage = 'bind-value';
        const column = shared.indexOf('The column width') + 4;
        await sourceCaret(column);
        await inSource(column);
        const spaceLink = JSON.stringify(hookKey('properties.link', 'space-after'));
        await b.wait(() => b.evaluate(`document.querySelector(${spaceLink}).hidden`));
        was = await state();
        await b.reveal(own('space-after'));
        await b.evaluate(
            `(()=>{const e=document.querySelector(${JSON.stringify(own('space-after'))});e.focus();e.value='gutter * 2'})()`,
        );
        await b.key('Enter');
        await b.wait(async () => (await state()).revision !== was.revision);
        await ready();
        const boundSource = (await state()).projection;
        assert.equal(
            boundSource,
            shared
                .replace(
                    '\nThe column width',
                    '\n\\block(space-after: gutter * 2){The column width',
                )
                .replace('to decide it.\n}', 'to decide it.}\n}'),
        );
        const bound = boundSource.indexOf('The column width') + 4;
        await sourceCaret(bound);
        await inSource(bound);
        await b.wait(() =>
            b.evaluate(
                `!document.querySelector(${spaceLink}).hidden&&document.querySelector(${spaceLink}).dataset.tooltip==='Reads the shared value gutter'`,
            ),
        );
        was = await state();
        await click(hook('edit.undo'));
        await changed(was, shared, false);
        await sourceCaret(column);
        await inSource(column);
        await b.reveal(own('space-after'));
        await b.evaluate(
            `(()=>{const e=document.querySelector(${JSON.stringify(own('space-after'))});e.focus();e.value='edition'})()`,
        );
        await b.key('Enter');
        const bindRefusal = `[...document.querySelectorAll(${jsHook('paragraph.error')})].map((e)=>e.textContent).join('')`;
        await b.wait(async () => (await b.evaluate(bindRefusal)) !== '');
        assert.match(await b.evaluate(bindRefusal), /^space-after as edition: .*another kind/);
        assert.equal((await state()).projection, shared, 'a string where a length belongs');
        await closeSourcePane(b);
        stage = 'bundled-typography';
        await openExample('Paragraph typography');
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
                itemAndCaption: true,
                cell: true,
                list: true,
                sharedValue: true,
                fixedValue: true,
            }),
        );
    });
} catch (e) {
    console.error({ stage, route, observed });
    throw e;
} finally {
    await app.close();
}
