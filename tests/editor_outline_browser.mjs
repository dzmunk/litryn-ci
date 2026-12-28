// The Outline reveals real source, a selected reference offers its target, Rename id
// is one exact Undo step, why a paragraph starts where it does is answered from composition,
// and a figure states that it follows text while a placed image states that it stays on its
// page.
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    withEditorBrowser,
    chooseImageFile,
    check,
    openSourcePane,
    clickExample,
    queriesQuiet,
    sourceTextPoint,
    chooseValue,
} from './editor_browser_driver.mjs';
import { caretAtOffset } from './story_fixture.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
const [worker = 'build-ex/litryn_editor_worker', browser = 'google-chrome', shot] =
    process.argv.slice(2);
const png = path.resolve('examples/resources/gradient.png');
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-ex/app',
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS || 'build-ex/inspection',
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
});
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await openSourcePane(b);
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.disabled&&e.getBoundingClientRect().height>0})()`,
                ),
            );
            await b.clickElement(selector, { y: 12 });
        };
        const text = (selector) =>
            b.evaluate(`document.querySelector(${JSON.stringify(selector)})?.textContent??''`);
        const current = () => b.wait(() => app.snapshot().preview === 'current');
        // The question ends Properties' Keeps and breaks, which is opened first when closed.
        const whyHere = async () => {
            await b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('structure.why')}),body=w.parentElement.parentElement,head=body.previousElementSibling;if(head&&body.id&&head.getAttribute('aria-controls')===body.id&&head.getAttribute('aria-expanded')==='false')head.click()})()`,
            );
            await click(hook('structure.why'));
        };
        const outline = (label) =>
            b.evaluate(
                `(()=>{const e=[...document.querySelectorAll(${jsHook('outline.entry')})].find((x)=>x.textContent.includes(${JSON.stringify(label)}));if(!e)return null;e.scrollIntoView({block:'nearest'});const r=e.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2};})()`,
            );
        await b.evaluate('window.confirm=()=>true');
        await click(hook('file.examples'));
        await clickExample(b, 'Technical article');
        await b.wait(() => app.snapshot().projection.includes('\\contents(depth: 2)'));
        await current();
        const original = app.snapshot().projection;

        // The Outline, on the left panel's tab of that name, lists logical headings; a click
        // reveals the owner's real source. Source has the keyboard (the page has it once the
        // document loaded), so the entry is selected there.
        const inSource = sourceTextPoint('\\contents');
        await b.wait(() => b.evaluate(`(${inSource})(false)!==null`));
        await b.clickAt(inSource);
        await click(hook('left.outline'));
        await b.wait(async () => !!(await outline('1.1 Installing')));
        await queriesQuiet(b);
        const entry = await outline('1.1 Installing');
        await b.click(entry.x, entry.y);
        await b.wait(async () =>
            (await text(hook('structure.subject'))).includes('Heading level 2'),
        );
        // Source's selection follows the entry wherever the keyboard is (the page has it once
        // the document loaded).
        const selected = await b.evaluate(
            `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view,m=v.state.selection.main;return v.state.doc.sliceString(m.from,m.to)})()`,
        );
        check(selected.includes('Installing'), `Reveal selected the owner: ${selected}`);
        check(app.snapshot().projection === original, 'Navigation changes no source');

        // Promote and Demote step the heading under the caret by one level (1, the default,
        // unwritten), within 1 to 6: one source edit and one Undo step each.
        const promoted = original.replace(
            '\\heading(install, level: 2){Installing}',
            '\\heading(install){Installing}',
        );
        check(promoted !== original, 'The example has the level 2 heading');
        await click(hook('outline.promote'));
        await b.wait(() => app.snapshot().projection === promoted);
        await current();
        await click(hook('edit.undo'));
        await b.wait(() => app.snapshot().projection === original);
        await current();
        await click(hook('outline.demote'));
        await b.wait(() =>
            app.snapshot().projection.includes('\\heading(install, level: 3){Installing}'),
        );
        await current();
        await click(hook('edit.undo'));
        await b.wait(() => app.snapshot().projection === original);
        await current();

        // Why the paragraph starts there is answered from composition; with nothing moving it
        // says so.
        await whyHere();
        await b.wait(async () => (await text(hook('structure.why-result'))).length > 0);
        const holder = await b.evaluate(
            `document.querySelector(${jsHook('structure.why')}).closest('[data-test-key]').dataset.testKey`,
        );
        check(holder === 'Keeps and breaks', `It stands with what it answers for: ${holder}`);

        // Rename id: declaration and references in one transaction, one Undo step.
        await click(hook('structure.label'));
        await b.key('a', ['Control']);
        await b.type('install-step');
        await click(hook('structure.label-rename'));
        await b.wait(() => app.snapshot().projection.includes('\\heading(install-step,'));
        const renamed = app.snapshot().projection;
        check(!renamed.includes('\\ref(install)'), 'Every reference follows the id');
        check(
            renamed.replaceAll('install-step', 'install') === original,
            'Only the label bytes changed',
        );
        await current();
        // Source's selection, the title of the heading shown, stays on it.
        const title = renamed.indexOf('{Installing}') + 1;
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('properties.text')}).dataset.revision.endsWith(':source:${title}:${title + 'Installing'.length}')`,
            ),
        );
        await click(hook('edit.undo'));
        await b.wait(() => app.snapshot().projection === original);
        await current();

        // Numbering (LANGUAGE §8): a heading offers its level's numbering, written into the
        // `for:` style of that level; the outline relabels every such heading. One Undo step.
        {
            // The Outline is rebuilt when the publication after Undo installs, which may follow
            // the preview's own readiness, and its rebuild may clear the subject and the choice:
            // click the entry as it stands until its form shows and names the heading's level,
            // then choose and apply, again until the style is written.
            await queriesQuiet(b);
            const formShown = () =>
                b.evaluate(
                    `!document.querySelector(${jsHook('structure.numbering-form')}).hidden&&document.querySelector(${jsHook('structure.numbering-of')}).textContent==='Numbering of level 2 headings'`,
                );
            const numbered = () =>
                app
                    .snapshot()
                    .projection.includes('\\style(for: \\heading(level: 2), numbering: roman)');
            const pause = () => new Promise((resolve) => setTimeout(resolve, 100));
            for (let attempt = 0; attempt < 10 && !numbered(); ++attempt) {
                if (!(await formShown())) {
                    const again = await outline('1.1 Installing');
                    if (again) await b.click(again.x, again.y);
                    for (let k = 0; k < 10 && !(await formShown()); ++k) await pause();
                    if (!(await formShown())) continue;
                }
                await b.evaluate(
                    `(()=>{const s=document.querySelector(${jsHook('structure.numbering')});s.value="roman";s.dispatchEvent(new Event("change",{bubbles:true}))})()`,
                );
                if (await formShown()) {
                    await b.reveal(hook('structure.numbering-apply'));
                    await b.clickElement(hook('structure.numbering-apply'), { y: 12 });
                }
                for (let k = 0; k < 10 && !numbered(); ++k) await pause();
            }
            await b.wait(numbered);
            await current();
            await b.wait(async () => !!(await outline('1.i Installing')));
            await click(hook('edit.undo'));
            await b.wait(() => app.snapshot().projection === original);
            await current();
        }

        // A selected reference offers its target and moves there: read-only navigation.
        // The Undo above scrolls the Source to its caret at the editor's next frame: click the
        // link body where it then stands.
        await b.clickAt(sourceTextPoint('how to run', 1));
        // The question is answered for the Source caret: wait until it stands in the link's body.
        await b.wait(() =>
            b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view,at=v.state.doc.toString().indexOf('how to run'),h=v.state.selection.main.head;return at>=0&&h>at&&h<at+10})()`,
            ),
        );
        await b.wait(async () => {
            await whyHere();
            return (await text(hook('structure.subject'))).includes('Link to');
        });
        await click(hook('structure.goto'));
        await b.wait(async () => (await text(hook('structure.subject'))).includes('Using'));
        check(app.snapshot().projection === original, 'Go to target changes no source');

        // A figure names its story; an image placed on a designed page names that page. The
        // article's own pages hold only its text: add a designed page after them.
        // The new page takes the document's A4, so it writes no size: count pages.
        const pageCount = (source) => (source.match(/\\page(?![\w-])/g) || []).length;
        const before = pageCount(app.snapshot().projection);
        await click(hook('properties.toggle'));
        await click(hook('pages.add'));
        await b.wait(() => pageCount(app.snapshot().projection) > before);
        await current();
        await click(`${hook('pages.list')} li:last-child ${hook('pages.select')}`);
        await current();
        await b.files(hook('image.place-file'), [png]);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('tool.image')}).getAttribute("aria-pressed")==="true"`,
            ),
        );
        // The drag lands on the canvas's drawing surface, which a designed page has once the
        // canvas holds the graph naming the new page: wait for it on the last page. The page, A4,
        // is taller and wider than the preview: its top left corner is brought into view for the
        // drag.
        await b.wait(() =>
            b.evaluate(
                `(()=>{const all=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page');return !!all[all.length-1]?.querySelector('[data-publishing-draw="image"]')})()`,
            ),
        );
        const page = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),all=f.contentDocument.querySelectorAll('svg.page'),s=all[all.length-1];s.scrollIntoView({block:'start',inline:'start'});const at=(x,y)=>{const p=s.createSVGPoint();p.x=x;p.y=y;const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y};};return[at(25.5/25.4,25.5/25.4),at(76.5/25.4,51/25.4)];})()`,
        );
        await b.drag(page[0], page[1]);
        await b.wait(() => app.snapshot().projection.includes('\\image('));
        await current();
        await click(hook('tool.select'));
        const placed = app.snapshot().projection;
        check(
            placed.includes('x: 25.5mm, y: 25.5mm, width: 51mm'),
            'The placed picture uses the page rulers',
        );
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-object] rect')`,
            ),
        );
        await queriesQuiet(b);
        // The placed image has no id: the canvas names it `#N`, its node in this revision. Text
        // and figures added below are no page tree nodes, so N stays.
        const imageId = await b.evaluate(
            `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-object^="#"][aria-label^="Image"]').dataset.publishingObject`,
        );
        const object = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),g=f.contentDocument.querySelector('[data-publishing-object="${imageId}"] rect');g.scrollIntoView({block:'center',inline:'center'});const r=g.getBoundingClientRect(),o=f.getBoundingClientRect();return{x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2};})()`,
        );
        await b.click(object.x, object.y);
        await b.wait(async () => (await text(hook('image.placement'))).includes('Placed on page'));

        // Text before a figure moves it with its caption, and the designed page with the image
        // stays after the article's pages; deleting the image empties that page; Undo restores
        // exact source and both.
        const pages = () =>
            b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page')].map((p)=>[...p.querySelectorAll('svg[data-image]')].map((i)=>i.getAttribute('data-image').split(' ')[3]))`,
            );
        // The placed picture starts 25.5mm across. The figure starts at the text margin.
        const art = String(Math.round((25.5 * 4294967296) / 25.4));
        const last = (at) => at[at.length - 1];
        await click('.cm-content');
        // The image's page body now follows the text, so find the paginate's own end.
        {
            let end = placed.indexOf('{', placed.indexOf('\\paginate(article'));
            for (let depth = 0; ; end++) {
                if (placed[end] === '{') depth++;
                else if (placed[end] === '}' && --depth === 0) break;
            }
            while (placed[end - 1] === '\n') end--;
            await caretAtOffset(b, end);
        }
        await b.key('Enter');
        await b.key('Enter');
        await b.wait(() => app.snapshot().projection.length === placed.length + 2);
        await current();
        await chooseImageFile(b, () => click(hook('insert.figure')), png);
        await b.wait(() => app.snapshot().projection.includes('\\figure{'));
        await current();
        const withFigure = app.snapshot().projection;
        await b.wait(async () => !!(await outline('Figure')));
        const figure = await outline('Figure');
        await b.click(figure.x, figure.y);
        await b.wait(async () =>
            (await text(hook('structure.placement'))).includes('Follows text in story article'),
        );
        check(
            await b.evaluate(`!document.querySelector(${jsHook('structure.figure-form')}).hidden`),
            'A selected figure offers its fields',
        );
        const figurePage = (at) => at.findIndex((p) => p.some((x) => x !== art));
        await queriesQuiet(b);
        const initial = await pages();
        check(last(initial).includes(art), 'The artwork starts on its page');
        const firstFigure = figurePage(initial);
        check(firstFigure >= 0, 'The figure is painted');
        // The Figure's reveal scrolls the Source at the editor's next frame: click the line where
        // it then stands.
        await b.clickAt(sourceTextPoint('Start with', 1));
        await b.key('Home');
        await b.type('Aa\n\n'.repeat(70));
        await b.wait(() => app.snapshot().projection.length === withFigure.length + 280);
        await current();
        await b.wait(async () => figurePage(await pages()) > firstFigure);
        // Later pages, including the final designed page, can still be pending.
        await queriesQuiet(b);
        check(last(await pages()).includes(art), 'The artwork stayed on its designed page');
        // At most one Undo step a typed key: Firefox types each key on its own, 280 of them.
        const typed = 'Aa\n\n'.length * 70;
        for (let i = 0; i <= typed && app.snapshot().projection !== withFigure; ++i) {
            // One Undo at a time: a second click before the first commits would overshoot.
            const cursor = app.snapshot().cursor;
            await click(hook('edit.undo'));
            await b.wait(() => app.snapshot().cursor === cursor - 1);
            await current();
        }
        check(app.snapshot().projection === withFigure, 'Undo restored the exact source');
        await b.wait(async () => figurePage(await pages()) === firstFigure);
        await click(hook('tool.select'));
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-object] rect')`,
            ),
        );
        await queriesQuiet(b);
        const restored = await b.evaluate(
            `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),g=f.contentDocument.querySelector('[data-publishing-object="${imageId}"] rect');g.scrollIntoView({block:'center',inline:'center'});const r=g.getBoundingClientRect(),o=f.getBoundingClientRect();return{x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2};})()`,
        );
        await b.click(restored.x, restored.y);
        await click(hook('object.delete'));
        // The figure's picture names the same file and stays.
        const images = (text) => text.split('\\image(').length - 1;
        await b.wait(() => images(app.snapshot().projection) === images(withFigure) - 1);
        await current();
        await queriesQuiet(b);
        await b.wait(async () => !(await pages()).flat().includes(art));
        await click(hook('edit.undo'));
        await b.wait(() => app.snapshot().projection === withFigure);
        await current();
        await b.wait(async () => last(await pages()).includes(art));
        // Ref beside an Outline entry (LANGUAGE §3: an id serves only references): Callouts'
        // heading has none, so it gets one from its title and the reference stands at the Source
        // caret, in one Undo step.
        {
            await click(hook('file.examples'));
            await clickExample(b, 'Callouts');
            await b.wait(() => app.snapshot().projection.includes('\\heading{Harbour notes}'));
            await current();
            const callouts = app.snapshot().projection;
            await b.wait(async () => !!(await outline('Harbour notes')));
            await b.clickAt(sourceTextPoint('The harbour wakes', 4));
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view,at=v.state.doc.toString().indexOf('The harbour wakes'),h=v.state.selection.main.head;return at>=0&&h>at&&h<at+17&&v.state.selection.main.empty})()`,
                ),
            );
            // The heading's row menu, opened where the row stands, leaves the caret in the text.
            const menu = await b.evaluate(
                `(()=>{const e=[...document.querySelectorAll(${jsHook('outline.entry')})].find((x)=>x.textContent.includes('Harbour notes'));if(!e)return false;e.scrollIntoView({block:'nearest'});const r=e.getBoundingClientRect();e.dispatchEvent(new MouseEvent('contextmenu',{bubbles:true,cancelable:true,clientX:r.x+r.width/2,clientY:r.y+r.height/2}));return true;})()`,
            );
            check(menu, 'The id-less heading has a row menu');
            await click(hook('outline.reference'));
            await b.wait(() =>
                app.snapshot().projection.includes('\\heading(harbour-notes){Harbour notes}'),
            );
            const referenced = app.snapshot().projection;
            check(
                referenced.split('\\ref(harbour-notes)').length === 2 &&
                    referenced.length ===
                        callouts.length + '(harbour-notes)'.length + '\\ref(harbour-notes)'.length,
                'Only the id and one reference were written',
            );
            await current();
            await click(hook('edit.undo'));
            await b.wait(() => app.snapshot().projection === callouts);
            await current();
            // Insert › Reference… lists the same targets with what a reference to each may show:
            // the heading's title here, its id written on demand, in one Undo step.
            await b.clickAt(sourceTextPoint('The harbour wakes', 4));
            await b.reveal(hook('menu.reference'));
            await click(hook('menu.reference'));
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const d=document.querySelector(${jsHook('reference.dialog')});return !!d&&d.open&&document.activeElement===d.querySelector('input')})()`,
                ),
            );
            await b.type('harbour');
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const r=[...document.querySelectorAll(${jsHook('reference.target')})];return r.length===1&&r[0].textContent.includes('Harbour notes')&&r[0].getAttribute('aria-selected')==='true'})()`,
                ),
            );
            const shows = hook('reference.shows') + ' .kit-dropdown__trigger';
            check(
                (await b.evaluate(
                    `document.querySelector(${JSON.stringify(shows)}).choices.map((o)=>o.value).join(' ')`,
                )) === 'label number title label-title page',
                'A titled heading may show its label, number, title, both, or page',
            );
            await chooseValue(b, shows, 'title');
            await click(hook('reference.insert'));
            await b.wait(() =>
                app.snapshot().projection.includes('\\ref(harbour-notes, show: title)'),
            );
            check(
                app.snapshot().projection.includes('\\heading(harbour-notes){Harbour notes}'),
                'The reference wrote the heading’s id',
            );
            await current();
            await click(hook('edit.undo'));
            await b.wait(() => app.snapshot().projection === callouts);
            await current();
            // A reference may name a paginate or its story (LANGUAGE §12): with the caret in it,
            // the Outline names what it refers to from the publishing graph the editor read.
            await b.clickAt(sourceTextPoint('The harbour wakes', 4));
            await click(hook('menu.reference'));
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const d=document.querySelector(${jsHook('reference.dialog')});return !!d&&d.open&&document.activeElement===d.querySelector('input')})()`,
                ),
            );
            await b.type('article');
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const r=[...document.querySelectorAll(${jsHook('reference.target')})];return r.length===1&&r[0].textContent.includes('article')&&r[0].getAttribute('aria-selected')==='true'})()`,
                ),
            );
            await click(hook('reference.insert'));
            await b.wait(() => app.snapshot().projection.includes('\\ref(article'));
            await current();
            // A story's reference shows its page; it stands before the text the caret was at.
            const written = 'ref(article, show: page)';
            check(app.snapshot().projection.includes(written), 'The reference names the story');
            await b.clickAt(sourceTextPoint('harbour wakes', 0));
            await b.key('ArrowLeft');
            await b.key('ArrowLeft');
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view,at=v.state.doc.toString().indexOf(${JSON.stringify(written)}),h=v.state.selection.main.head;return at>=0&&h>at&&h<at+${written.length}})()`,
                ),
            );
            await b.wait(async () => {
                await whyHere();
                return (await text(hook('structure.subject'))).includes(
                    'Reference to text flow article',
                );
            });
            await click(hook('edit.undo'));
            await b.wait(() => app.snapshot().projection === callouts);
            await current();
        }
        // A figure keeps its place in the Outline before its picture is supplied. The only
        // painted figure here is the third one. Its click must still select its own entry.
        await click(hook('file.examples'));
        await clickExample(b, 'Figure drafts');
        await b.wait(() => app.snapshot().projection.includes('\\figure(route){}'));
        await current();
        await click(hook('left.outline'));
        await click(`${hook('outline.entry')}[data-test-key="figures"] .kit-tree__disclosure`);
        await b.wait(async () => !!(await outline('Figure 1 · No picture')));
        check(
            await outline('Figure 2 · The east bank at low tide. · No picture'),
            'A caption stays in its Outline entry while the picture is missing',
        );
        const paper = () =>
            b.evaluate(
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),boxes=f.contentDocument.querySelectorAll('[data-figure]');if(boxes.length!==1)return null;const p=boxes[0];p.scrollIntoView({block:'center'});const r=p.getBoundingClientRect(),a=f.getBoundingClientRect();return {x:a.left+r.left+r.width/2,y:a.top+r.top+r.height/2}})()`,
            );
        await b.wait(paper);
        const box = await paper();
        await b.click(box.x, box.y);
        await b.wait(async () =>
            (await text(hook('structure.subject'))).includes('Water level at the jetty'),
        );
        // With no image file yet, Figure acquires one and puts it with its caption, one Undo.
        const drafts = app.snapshot().projection;
        await openSourcePane(b);
        await b.clickAt(sourceTextPoint('We marked', 2));
        await chooseImageFile(b, () => click(hook('insert.figure')), png);
        const picture =
            'images/27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019.png';
        await b.wait(() =>
            app
                .snapshot()
                .projection.includes(
                    `\\figure{\n  \\group(width: 3in, height: 2in, fit: contain, alt: ""){\\image("${picture}")}\n  \\caption{Caption}\n}`,
                ),
        );
        await current();
        await b.wait(async () => !!(await outline('Figure 1 Caption')));
        const made = app.snapshot().projection;
        for (const [item, expected] of [
            [hook('edit.undo'), drafts],
            [hook('edit.redo'), made],
            [hook('edit.undo'), drafts],
        ]) {
            await click(item);
            await b.wait(() => app.snapshot().projection === expected);
            await current();
        }
        check(!b.errors.length, JSON.stringify(b.errors));
        if (shot) await b.screenshot(shot);
        console.log(JSON.stringify({ browser: b.version, outlineNavigation: true }));
    });
} finally {
    await app.close();
}
