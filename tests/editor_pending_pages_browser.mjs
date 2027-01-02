// Opening a long document makes exact only the pages in view; every later page is pending and,
// with no earlier paint to show, blank: an empty page of its paper's size (PUBLISHING "Pending
// pages"). A move that reaches a blank page waits until that page is exact, asked for alone while
// the completion of every page is held, then lands as it does in the document made whole:
// - Ctrl+End, which puts the caret at the story's end on the last page;
// - Shift+Ctrl+Home after it, which keeps the selection's other end there;
// - Select All, which asks for its far end's page;
// - Show on Page from Source, at the story's last paragraph;
// - Page Down, pressed from the first page past the exact pages, and twice more at once;
// - Right onto the end of the last exact page's last line, whose paragraph goes on;
// - a click on a blank page, which waits on that page, and text typed at once after it.
// A word a double click chose, and a paragraph a triple click chose, still extend by that unit at a
// Shift+click once the pages left pending have completed in between.
// Ctrl+End, Select All and Show on Page ask for no whole completion: the pages between stay
// pending. Another document opened from the last page opens at its own first page, where Ctrl+A in
// a note takes the note's text once a few renders show that it ends there.
// Each publication's capture is checked against a whole cold one in the worker
// (LITRYN_PUBLICATION_REUSE=verify), and every page shown is compared with the native artifact.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { decodeRun } from './native_svg_oracle.mjs';
import { launchEditor } from '../tools/editor.mjs';
import {
    NEAR,
    withEditorBrowser,
    check,
    pause,
    openSourcePane,
    awaitShownPage,
    sourceTextPoint,
} from './editor_browser_driver.mjs';
import { documentSource, paragraph } from './editor_prose_fixtures.mjs';
import { paragraphStart } from './story_fixture.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const [worker, browser = 'google-chrome'] = process.argv.slice(2);
process.env.LITRYN_PUBLICATION_REUSE = 'verify';
// Six lines a paragraph, so that the first page ends in the middle of one, at a hyphen: no space
// stands between that line's end and the next page's start.
const hyphened = paragraph.replaceAll(' ', '-');
// Twenty-nine pages, a dozen of them in the Pages list: a view of the last leaves page MIDDLE far.
const LAST = 259;
const MIDDLE = 15;
const source = documentSource(
    Array.from({ length: LAST + 1 }, (_, i) => `Paragraph ${i}. ${hyphened} ${paragraph}`).join(
        '\n\n',
    ),
);
const storyStart = paragraphStart(source, 0);
let storyEnd = source.lastIndexOf('\n}');
while (source[storyEnd - 1] === '\n') storyEnd--;
const dir = temporaryDirectory('litryn-pending-');
const file = path.join(dir, 'long.litryn');
await fs.writeFile(file, source);
const other = path.join(dir, 'other.litryn');
const note = '\\footnote{Its note.}';
const otherSource = source.replace('Paragraph 0.', `Another first paragraph.${note}`);
await fs.writeFile(other, otherSource);

// The native artifact's draws per page and the outlines they use (OUTPUT "Glyph runs").
function artifactPaint(html) {
    const article = html.slice(html.indexOf('<article id="document"'), html.indexOf('</article>'));
    const pages = article
        .split('<section data-page=')
        .slice(1)
        .map((section) => {
            const draws = [];
            for (const run of section.matchAll(/<g data-lines="[^"]*" data-glyphs="[^"]*"\/>/g))
                for (const fields of decodeRun(run[0]))
                    draws.push([
                        'g' + ((BigInt(fields[1]) << 32n) + BigInt(fields[2])).toString(),
                        ...fields,
                    ]);
            return draws;
        });
    const outlines = Object.fromEntries(
        [...article.matchAll(/<path id="([^"]*)" d="([^"]*)"\/>/g)].map((m) => [m[1], m[2]]),
    );
    return { pages, outlines };
}
const frame = jsHook('preview.frame');
const installedPaint = `(()=>{const w=document.querySelector(${frame}).contentWindow,i=w.litrynPreviewInstallation,p=w.litrynPreview.publication,pages=[...w.document.querySelectorAll('svg.page')].map((s,pi)=>{const out=[];for(let k=0;;k++){const a=i.diagnostic(p,pi,k);if(!a)break;out.push([a.outline,...a.fields]);}return out;});const names=[...new Set(pages.flat().map(d=>d[0]))];return{pages,outlines:Object.fromEntries(names.map(n=>[n,i.outline(p,n)]))};})()`;

const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map(
        (f) => `dependencies/fonts/tinos/Tinos-${f}.ttf`,
    ),
});
const modifier = process.platform === 'darwin' ? 'Meta' : 'Control';
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await awaitShownPage(b);
        await openSourcePane(b);
        await b.evaluate('window.confirm=()=>true');
        // No caret's place is kept: the document opened again begins at its first page too.
        await b.evaluate('Storage.prototype.setItem=()=>{}');
        // The lease the page already uses for its own requests, for `selection`.
        await b.evaluate(
            `(()=>{const original=window.fetch;window.fetch=async(...a)=>{try{const body=a[1]?.body&&typeof a[1].body==='string'?JSON.parse(a[1].body):null;if(body?.writer&&body?.page)window.__owner={writer:body.writer,page:body.page};}catch{}return original(...a)};})()`,
        );
        // Every wait here can be for pages, whose answer is checked against a full cold publication:
        // on a busy machine several of them take longer than an ordinary wait.
        const shown = (predicate) => b.wait(predicate, 1200);
        // How many renders asked to complete every page, and the pages others asked for.
        await b.evaluate(
            `(()=>{window.__whole=0;window.__asks=[];const original=window.fetch;window.fetch=async(...a)=>{try{if(String(a[0])==='render'){const {complete,ask}=JSON.parse(a[1].body);if(complete!==undefined)window.__whole++;if(ask)window.__asks.push(ask);}}catch{}return original(...a)};})()`,
        );
        const wholeCompletions = () => b.evaluate('window.__whole');
        // A move requested a destination without whole completion since `from`, the last
        // page exact and the pages between still pending.
        const askedAlone = async (from, label) => {
            const now = await sections();
            check(
                (await wholeCompletions()) === from &&
                    now.marked.length > 0 &&
                    !now.marked.includes(now.focusPage),
                `${label} leaves intervening pages pending: ` +
                    JSON.stringify([from, await wholeCompletions(), now]),
            );
        };
        // The publication of this revision is shown and at rest; `completed`, with no page near the
        // view left pending. In verify mode each is checked against a full cold publication.
        const ready = async (completed = true) => {
            const { document, revision } = app.snapshot();
            await shown(async () => {
                const state = app.snapshot();
                check(
                    state.document === document && state.revision === revision,
                    'the document and revision stay fixed while completing pages',
                );
                return b.evaluate(
                    `(()=>{const p=document.querySelector(${frame})?.contentWindow?.litrynPreview;return !!p?.isActive()&&p.identity.revision===${JSON.stringify(revision)}&&p.identity.publication===${JSON.stringify(state.artifact?.publication)}&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'&&(${!completed}||!p.pendingNear(${NEAR}));})()`,
                );
            });
        };
        // The page's sections: how many, which are pending, which are blank (no glyph run).
        const sections = () =>
            b.evaluate(
                `(()=>{const w=document.querySelector(${frame}).contentWindow,s=[...w.document.querySelectorAll('#document > section[data-page]')];return {pending:!!w.litrynPreview.pendingPages(),pages:s.length,marked:s.flatMap((x,i)=>x.hasAttribute('data-pending')?[i]:[]),blank:s.flatMap((x,i)=>{const g=x.querySelector('svg.page');return g&&g.getAttribute('width')&&!g.querySelector('[data-glyphs]')?[i]:[]}),focusPage:w.litrynPreview.selectionState().focusPage};})()`,
            );
        // The source place of the page's selection, its fixed end first.
        const selection = () =>
            b.evaluate(
                `(async()=>{const p=document.querySelector(${frame})?.contentWindow?.litrynPreview,target=p?.commandSelection(p.publication);if(!target||!window.__owner)return [-1,-1];const r=await fetch('reveal',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({...window.__owner,document:target[0],revision:p.identity.revision,kind:'format',visual:true,component:false,target,from:0,to:0,wrapper:0,state:0})});const at=r.ok?(await r.json()).postSelection:null;if(!at)return [-1,-1];return BigInt(target[8])>BigInt(target[9])?[at.to,at.from]:[at.from,at.to];})()`,
            );
        // The selection once a key has moved it from `was`. None can be read while a publication
        // is being shown, which is no move.
        const movedFrom = async (was) => {
            let now;
            await shown(async () => {
                now = await selection();
                return now[0] >= 0 && JSON.stringify(now) !== JSON.stringify(was);
            });
            return now;
        };
        // The selection once it can be read, no publication being shown.
        const settled = async () => {
            let now;
            await shown(async () => (now = await selection())[0] >= 0);
            return now;
        };
        // The screen point of each inked glyph of page `page`, scrolled into view, in reading
        // order: by line, then along it.
        const glyphs = (page) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${frame}),w=f.contentWindow,svg=w.document.querySelectorAll('svg.page')[${page}];svg.scrollIntoView({block:'start'});const c=w.litrynPreviewInstallation.glyphs(w.litrynPreview.publication).filter(g=>g.page===${page}&&g.ink).map(g=>({x:(g.ink[0]+g.ink[2])/2,y:(g.ink[1]+g.ink[3])/2,line:Math.round(g.matrix[5]*100)})).sort((a,b)=>a.line-b.line||a.x-b.x);const m=svg.getScreenCTM(),r=f.getBoundingClientRect();return c.map(p=>{const q=new w.DOMPoint(p.x,p.y).matrixTransform(m);return{x:r.x+q.x,y:r.y+q.y,line:p.line}})})()`,
            );
        // A point on page `page`, scrolled into view.
        const pageAt = (page, fx, fy) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${frame}),s=f.contentDocument.querySelectorAll('svg.page')[${page}];s.scrollIntoView({block:'start'});const r=f.getBoundingClientRect(),q=s.getBoundingClientRect();return {x:r.left+q.left+q.width*${fx},y:r.top+q.top+q.height*${fy}};})()`,
            );
        // Each caret the page places: its page, and whether that page was pending as it did.
        const recordPlacing = () =>
            b.evaluate(
                `(()=>{const h=window.litrynEditorFrame,s=h.selection;window.__placed=[];window.__selection=s;h.selection=(w)=>{const f=w.litrynPreview?.selectionState().focusPage,x=w.document.querySelectorAll('#document > section[data-page]')[f];window.__placed.push([f,!!x?.hasAttribute('data-pending')]);return s(w);};})()`,
            );
        const placed = () =>
            b.evaluate(
                '(()=>{const p=window.__placed;window.litrynEditorFrame.selection=window.__selection;delete window.__placed;delete window.__selection;return p;})()',
            );
        // Whether a caret was placed on page `first` or a later one while its page was pending.
        const early = (log, first) => log.some(([page, pending]) => pending && page >= first);
        // Each exact page equals the native artifact of its publication.
        const paintMatches = async () => {
            const url = new URL(app.snapshot().artifact.url, app.url).href;
            const expected = artifactPaint(await (await fetch(url)).text());
            const actual = await b.evaluate(installedPaint);
            const { marked } = await sections();
            const exact = (pages) => pages.map((page, i) => (marked.includes(i) ? null : page));
            assert.deepEqual(exact(actual.pages), exact(expected.pages));
            const used = new Set(
                exact(expected.pages)
                    .flat()
                    .flatMap((d) => (d ? [d[0]] : [])),
            );
            assert.deepEqual(
                Object.fromEntries([...used].map((n) => [n, actual.outlines[n]])),
                Object.fromEntries([...used].map((n) => [n, expected.outlines[n]])),
            );
        };
        // Opens the document with the completion of its pages held: its pages past those in
        // view stay pending and blank.
        const openHeld = async (path = file, text = source) => {
            const before = app.snapshot();
            await b.evaluate('window.litrynCompletionHeld=true');
            await b.files(hook('file.open-input'), [path]);
            await shown(
                () =>
                    app.snapshot().projection === text &&
                    (app.snapshot().document !== before.document ||
                        app.snapshot().revision !== before.revision),
            );
            if (!app.snapshot().authorized) await b.clickElement(hook('scripts.trust'));
            await shown(() => app.snapshot().authorized);
            await ready(false);
            const opened = await sections();
            check(
                opened.pending &&
                    opened.pages >= 6 &&
                    opened.blank.length > 0 &&
                    opened.blank.at(-1) === opened.pages - 1 &&
                    opened.blank.every((p) => opened.marked.includes(p)) &&
                    !opened.marked.includes(0),
                'Open makes the pages in view exact and leaves the last ones pending and blank: ' +
                    JSON.stringify(opened),
            );
            return opened;
        };

        // Once quiet the pages near the view are exact; those far from it stay pending until the
        // view comes near them, and keep their paint once it has gone.
        {
            const far = (await openHeld()).pages - 1;
            await b.evaluate('delete window.litrynCompletionHeld');
            await ready();
            const near = await sections();
            check(
                near.marked[0] > NEAR && near.marked.at(-1) === far && near.blank.includes(far),
                'A quiet session leaves the pages far from the view pending: ' +
                    JSON.stringify(near),
            );
            for (const page of [MIDDLE, far]) {
                await pageAt(page, 0.5, 0.1);
                await shown(async () => !(await sections()).marked.includes(page));
                await ready();
                await paintMatches();
            }
            const end = await sections();
            check(
                end.marked.includes(MIDDLE) &&
                    !end.blank.includes(MIDDLE) &&
                    !end.marked.includes(far - NEAR),
                'A view brought elsewhere has the pages near it completed, and lets those it left ' +
                    'go with their paint: ' +
                    JSON.stringify(end),
            );
        }

        // A caret placed while pages elsewhere are asked for stands on, its page kept with them.
        {
            const far = (await openHeld()).pages - 1;
            await b.evaluate('delete window.litrynCompletionHeld');
            await ready();
            await pageAt(far, 0.5, 0.1);
            await shown(async () => !(await sections()).marked.includes(far));
            await ready();
            await b.evaluate(`(() => {
                const send = window.fetch;
                window.fetch = async (...args) => {
                    if (String(args[0]) === 'render') {
                        window.fetch = send;
                        await new Promise(resolve => { window.__sendCompletion = resolve; });
                    }
                    return send(...args);
                };
            })()`);
            await pageAt(MIDDLE, 0.5, 0.1);
            await shown(() => b.evaluate('!!window.__sendCompletion'));
            const page = far - 1;
            const at = await pageAt(page, 0.3, 0.15);
            await b.click(at.x, at.y);
            await shown(async () => (await sections()).focusPage === page);
            const placedAt = await selection();
            const { publication } = app.snapshot().artifact;
            await b.evaluate('(window.__sendCompletion(),delete window.__sendCompletion)');
            await shown(() => app.snapshot().artifact.publication !== publication);
            await ready();
            const now = await sections();
            check(
                now.focusPage === page && !now.marked.includes(page),
                'A caret placed while pages elsewhere are made keeps its page: ' +
                    JSON.stringify(now),
            );
            assert.deepEqual(await selection(), placedAt, 'the caret stands where it was placed');
        }

        // A drag that comes onto a page left pending waits for it and goes on from there.
        {
            await openHeld();
            const from = await pageAt(0, 0.3, 0.15);
            await b.hold(from);
            await shown(async () => (await sections()).focusPage === 0);
            const { marked } = await sections();
            const to = await pageAt(marked[0], 0.5, 0.3);
            await b.holdMove(to);
            await shown(async () => (await sections()).focusPage === marked[0]);
            const reached = await selection();
            const below = { x: to.x, y: to.y + 60 };
            await b.holdMove(below);
            const further = await movedFrom(reached);
            check(
                further[0] === reached[0] && further[1] > reached[1],
                'The drag goes on from the page it waited for: ' +
                    JSON.stringify([reached, further]),
            );
            await b.release(below);
            await b.move(to.x, to.y + 120);
            await pause(200);
            assert.deepEqual(await selection(), further, 'the button up ends the drag');
            await b.evaluate('delete window.litrynCompletionHeld');
            await ready();
        }

        // Ctrl+End, then Shift+Ctrl+Home.
        let opened = await openHeld();
        {
            const start = await pageAt(0, 0.3, 0.15);
            await b.click(start.x, start.y);
            await shown(async () => (await sections()).focusPage === 0);
            await recordPlacing();
            const whole = await wholeCompletions();
            await b.key('End', [modifier]);
            await shown(async () => (await sections()).focusPage === opened.pages - 1);
            const log = await placed();
            check(
                log.length > 0 && !early(log, 0),
                'Ctrl+End places its caret only once its page is exact: ' + JSON.stringify(log),
            );
            await askedAlone(whole, 'Ctrl+End');
            await b.evaluate('delete window.litrynCompletionHeld');
            await ready();
            await shown(async () => (await selection())[1] === storyEnd);
            check(
                JSON.stringify(await selection()) === JSON.stringify([storyEnd, storyEnd]),
                'Ctrl+End puts the caret at the story end',
            );
            await paintMatches();
            await b.key('Home', [modifier, 'Shift']);
            await shown(async () => (await sections()).focusPage === 0);
            await shown(async () => (await selection())[1] === storyStart);
            check(
                JSON.stringify(await selection()) === JSON.stringify([storyEnd, storyStart]),
                'Shift+Ctrl+Home keeps the end Ctrl+End reached: ' +
                    JSON.stringify(await selection()),
            );
        }

        // Select All asks for its far end's page alone.
        opened = await openHeld();
        {
            const start = await pageAt(0, 0.3, 0.15);
            await b.click(start.x, start.y);
            await shown(async () => (await sections()).focusPage === 0);
            const whole = await wholeCompletions();
            const scrolled = () =>
                b.evaluate(`document.querySelector(${frame}).contentWindow.scrollY`);
            const view = await scrolled();
            await b.key('a', [modifier]);
            await shown(async () => (await sections()).focusPage === opened.pages - 1);
            await pause(100);
            assert.equal(await scrolled(), view, 'Select All leaves the view where it is');
            const all = (await selection()).sort((x, y) => x - y);
            check(
                JSON.stringify(all) === JSON.stringify([storyStart, storyEnd]),
                'Select All selects the story: ' + JSON.stringify(all),
            );
            await askedAlone(whole, 'Select All');
            await b.evaluate('delete window.litrynCompletionHeld');
            await ready();
        }

        // A word a double click chose, and a paragraph a triple click chose, are kept with the
        // caret through the publication of the same revision that completes the pages left
        // pending: a Shift+click after it extends by that unit, as typing over it shows
        // (EDITOR_APP "Selection by unit").
        for (const [count, chosen] of [
            [2, 'Paragraph 0. Typography'],
            [3, `Paragraph 0. ${hyphened} ${paragraph}\n\nParagraph 1. ${hyphened} ${paragraph}`],
        ]) {
            opened = await openHeld();
            // "Paragraph"(0-8) "0."(9-10) "Typography"(11-20), on the first line.
            let g = await glyphs(0);
            await b.clicks(g[2].x, g[2].y, { count });
            await shown(async () => (await selection())[0] === storyStart);
            await b.evaluate('delete window.litrynCompletionHeld');
            await ready();
            g = await glyphs(0);
            const lines = [...new Set(g.map((p) => p.line))];
            // A letter of "Typography", or the start of paragraph 1's second line.
            const far = count === 2 ? g[14] : g.find((p) => p.line === lines[7]);
            await b.clicks(far.x, far.y, { modifiers: ['Shift'] });
            const before = app.snapshot().projection;
            await b.type('#');
            await shown(() => app.snapshot().projection !== before);
            check(
                app.snapshot().projection === source.replace(chosen, '#'),
                `a Shift+click after the completion extends the ${count === 2 ? 'word' : 'paragraph'} by its unit: ` +
                    JSON.stringify(app.snapshot().projection.slice(0, 120)),
            );
        }

        // Show on Page from Source at the story's last paragraph also paints the landing view.
        opened = await openHeld();
        {
            const at = source.indexOf(`Paragraph ${LAST}.`) + 4;
            await b.evaluate(
                "(()=>{const s=document.querySelector('.cm-scroller');s.scrollTop=s.scrollHeight;})()",
            );
            await shown(() =>
                b.evaluate(`(${sourceTextPoint(`Paragraph ${LAST}.`, 4)})(false)!==null`),
            );
            await b.clickAt(sourceTextPoint(`Paragraph ${LAST}.`, 4));
            const whole = await wholeCompletions();
            await b.clickElement(hook('selection.reveal-document'));
            await shown(async () => JSON.stringify(await selection()) === JSON.stringify([at, at]));
            await askedAlone(whole, 'Show on Page');
            const missing = await b.evaluate(
                `(()=>{const w=document.querySelector(${frame}).contentWindow;
                return [...w.document.querySelectorAll('section[data-pending] svg.page')].some(svg=>{
                    const r=svg.getBoundingClientRect();
                    return r.bottom>0 && r.top<w.innerHeight;
                });})()`,
            );
            assert.equal(missing, false, 'Show on Page leaves the view ready for typing');
            await b.evaluate('delete window.litrynCompletionHeld');
            await ready();
        }

        // Page Down from the first page on in the document made whole, then the same presses with
        // the pages past the first ones pending: until one goes past those, then two at once, the
        // second made while the first waits for its page. All land where they do on whole pages.
        const goDown = async (last) => {
            const start = await pageAt(0, 0.3, 0.15);
            await b.click(start.x, start.y);
            await shown(async () => (await sections()).focusPage === 0);
            const at = [await selection()];
            do {
                await b.key('PageDown');
                at.push(await movedFrom(at.at(-1)));
            } while (!(await last(at)));
            return at;
        };
        const whole = await goDown((at) => at.length === 8);
        opened = await openHeld();
        {
            const exact = opened.marked[0];
            await recordPlacing();
            const at = await goDown(async () => (await sections()).focusPage >= exact);
            const place = whole[at.length + 1];
            check(place, 'Page Down goes past the exact pages: ' + JSON.stringify([at, whole]));
            await b.key('PageDown');
            await b.key('PageDown');
            let landed = at.at(-1);
            while (JSON.stringify(landed) !== JSON.stringify(place)) {
                const next = await movedFrom(landed);
                check(
                    whole.some((stop) => JSON.stringify(stop) === JSON.stringify(next)),
                    'Page Down lands where it does with every page exact: ' +
                        JSON.stringify([at, next, whole]),
                );
                landed = next;
            }
            const log = await placed();
            check(
                log.at(-1)[0] >= exact && !early(log, exact),
                'Page Down onto a pending page places its caret only once its page is exact: ' +
                    JSON.stringify(log),
            );
            check(
                JSON.stringify(at) === JSON.stringify(whole.slice(0, at.length)),
                'Page Down lands where it does with every page exact: ' +
                    JSON.stringify([at, whole]),
            );
            await b.evaluate('delete window.litrynCompletionHeld');
            await ready();
            assert.deepEqual(await selection(), place, 'the pages left over move no caret');
            await paintMatches();
        }

        // Right onto the end of the last exact page's last line, the paragraph going on: the place
        // is the next page's first, so the key waits for that page as it does in the whole document.
        // A click in the page's foot puts the caret on that line.
        const lastLine = (page) =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${frame}),s=f.contentDocument.querySelectorAll('svg.page')[${page}];s.scrollIntoView({block:'end'});const r=f.getBoundingClientRect(),q=s.getBoundingClientRect();return {x:r.left+q.left+q.width*0.3,y:r.top+q.bottom-q.height*0.06};})()`,
            );
        const ontoLineEnd = async (page) => {
            const at = await lastLine(page);
            await b.click(at.x, at.y);
            await shown(async () => (await sections()).focusPage === page);
            for (const key of ['End', 'ArrowLeft', 'ArrowRight']) {
                const was = await selection();
                await b.key(key);
                await movedFrom(was);
            }
            return [(await sections()).focusPage, await selection()];
        };
        opened = await openHeld();
        {
            const page = opened.marked[0] - 1;
            await recordPlacing();
            await ontoLineEnd(page);
            await b.evaluate('delete window.litrynCompletionHeld');
            await ready();
            const log = await placed();
            check(
                log.at(-1)[1] === false,
                'Right onto a pending page waits: ' + JSON.stringify(log),
            );
            const held = [(await sections()).focusPage, await selection()];
            const whole = await ontoLineEnd(page);
            check(
                whole[0] === page + 1,
                'the last line goes on to the next page: ' + JSON.stringify([page, held, whole]),
            );
            check(
                JSON.stringify(held) === JSON.stringify(whole),
                'Right stands at the next page as with every page exact: ' +
                    JSON.stringify([held, whole]),
            );
        }

        // Ctrl+Delete at the last exact page's last word, its text going on to a pending page,
        // takes what it takes with every page exact.
        opened = await openHeld();
        {
            const page = opened.marked[0] - 1;
            const deleteLastWord = async () => {
                const at = await lastLine(page);
                await b.click(at.x, at.y);
                await shown(async () => (await sections()).focusPage === page);
                for (const [key, held] of [
                    ['End', []],
                    ['ArrowLeft', [modifier]],
                ]) {
                    const was = await selection();
                    await b.key(key, held);
                    await movedFrom(was);
                }
                const [place] = await selection();
                await b.key('Delete', [modifier]);
                await shown(() => app.snapshot().projection !== source);
                const left = app.snapshot().projection;
                await ready(false);
                await b.key('z', [modifier]);
                await shown(() => app.snapshot().projection === source);
                return [place, left];
            };
            const held = await deleteLastWord();
            await b.evaluate('delete window.litrynCompletionHeld');
            await ready();
            const whole = await deleteLastWord();
            await ready();
            const taken = ([place, left]) =>
                JSON.stringify([
                    place,
                    source.slice(place, place + source.length - left.length),
                    left ===
                        source.slice(0, place) + source.slice(place + source.length - left.length),
                ]);
            check(
                held[1] === whole[1] && JSON.parse(taken(held))[2],
                'Ctrl+Delete before a pending page takes the word it takes with every page exact: ' +
                    taken(held) +
                    taken(whole),
            );
        }

        // A click on a blank page waits there, then lands where it does on the page drawn.
        opened = await openHeld();
        {
            const last = opened.pages - 1;
            const at = await pageAt(last, 0.5, 0.1);
            const before = await selection();
            // Hold the page's ask before it reaches the worker. Otherwise a request for the
            // original selection can arrive after its publication has already changed.
            await b.evaluate(`(() => {
                const send = window.fetch;
                window.fetch = async (...args) => {
                    const body = String(args[0]) === 'render' ? JSON.parse(args[1].body) : null;
                    if (body && (body.complete === 0 || body.ask)) {
                        window.fetch = send;
                        await new Promise(resolve => { window.__sendCompletion = resolve; });
                    }
                    return send(...args);
                };
            })()`);
            await recordPlacing();
            await b.click(at.x, at.y);
            await shown(() =>
                b.evaluate(
                    `!!window.__sendCompletion && document.querySelector(${frame}).contentDocument.documentElement.getAttribute('aria-busy')==='true'`,
                ),
            );
            check(
                JSON.stringify(await selection()) === JSON.stringify(before),
                'A press on a blank page places no caret',
            );
            // The press lands once its own page is exact, the pages between still pending.
            await b.evaluate('(window.__sendCompletion(),delete window.__sendCompletion)');
            await shown(async () => (await sections()).focusPage === last);
            const presses = await placed();
            check(
                !early(presses, last),
                'The waiting press places no caret before its page is exact',
            );
            await b.evaluate('delete window.litrynCompletionHeld');
            await ready();
            const clicked = await settled();
            await paintMatches();
            const again = await pageAt(last, 0.5, 0.1);
            const away = await pageAt(0, 0.3, 0.15);
            await b.click(away.x, away.y);
            await shown(async () => (await sections()).focusPage === 0);
            await pageAt(last, 0.5, 0.1);
            await b.click(again.x, again.y);
            await shown(async () => (await sections()).focusPage === last);
            // The pages near the first, asked for as it was shown, may come only now.
            const landed = await settled();
            check(
                JSON.stringify(landed) === JSON.stringify(clicked),
                'A click that waited on a blank page lands where it does on the page drawn: ' +
                    JSON.stringify([clicked, landed]),
            );
            // The same click with text typed at once: the text follows the press to that page.
            opened = await openHeld();
            const typedAt = await pageAt(last, 0.5, 0.1);
            await b.click(typedAt.x, typedAt.y);
            await b.type('Qz');
            await shown(() => app.snapshot().projection.length === source.length + 2);
            assert.equal(
                app.snapshot().projection,
                source.slice(0, clicked[0]) + 'Qz' + source.slice(clicked[0]),
                'Text typed after a press on a blank page lands where the press puts the caret',
            );
            await ready(false);
            await shown(async () => (await sections()).focusPage === last);
            // Another document opened meanwhile opens at its own first page, the caret there.
            await openHeld(other, otherSource);
            await shown(async () => (await sections()).focusPage === 0);
            check(
                await b.evaluate(`document.querySelector(${frame}).contentWindow.scrollY===0`),
                'Another document opens at its top',
            );
            // Ctrl+A in the note at its first page's foot, every page past it pending.
            const foot = (await glyphs(0)).at(-2);
            const middle = await b.evaluate(
                `(()=>{const w=document.querySelector(${frame}).contentWindow,was=w.scrollY;w.scrollBy(0,${foot.y}-w.innerHeight/2);return was-w.scrollY;})()`,
            );
            await b.click(foot.x, foot.y + middle);
            await shown(async () => (await selection())[0] > otherSource.indexOf(note));
            await b.evaluate('void(window.__asks.length=0)');
            await b.key('a', [modifier]);
            const inNote = otherSource.indexOf('Its note.');
            await shown(async () => {
                const [from, to] = (await selection()).sort((x, y) => x - y);
                return from === inNote && to === inNote + 'Its note.'.length;
            });
            const asks = await b.evaluate('window.__asks');
            check(
                asks.length > 1 && asks.length < 2 + Math.ceil(Math.log2(opened.pages)),
                `Ctrl+A in a note asks on in growing steps: ${JSON.stringify(asks)}`,
            );
        }
        console.log(
            'PASS pending and blank pages after Open: those near the view completed, a drag onto one, Ctrl+End, Shift+Ctrl+Home, Select All and Show on Page asking for their page alone, Page Down, Right onto the next page, a click and typing after one, Select All in a note',
        );
    });
} finally {
    await app.close();
}
