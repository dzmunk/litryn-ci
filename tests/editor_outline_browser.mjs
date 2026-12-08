// The Outline reveals real source, a selected reference offers its target, Rename id
// is one exact Undo step, Why here? explains from composition, and a figure states that
// it follows text while a placed image states that it stays on its page.
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    withEditorBrowser,
    check,
    chooseSplit,
    clickExample,
    queriesQuiet,
    sourceTextPoint,
} from './editor_browser_driver.mjs';
import { caretAtOffset } from './story_fixture.mjs';
const [worker = 'build-ex/litryn_editor_worker', browser = 'google-chrome', shot] =
    process.argv.slice(2);
const png = path.resolve('examples/resources/gradient.png');
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-ex/app',
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS || 'build-ex/inspection',
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`tests/fonts/tinos/Tinos-${f}.ttf`),
    ),
});
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await chooseSplit(b);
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
        const outline = (label) =>
            b.evaluate(
                `(()=>{const e=[...document.querySelectorAll('#outline-list button')].find((x)=>x.textContent.includes(${JSON.stringify(label)}));if(!e)return null;e.scrollIntoView({block:'nearest'});const r=e.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2};})()`,
            );
        await b.evaluate('window.confirm=()=>true');
        await click('[data-command=examples]');
        await clickExample(b, 'Technical article');
        await b.wait(() => app.snapshot().projection.includes('\\contents(depth:2)'));
        await current();
        const original = app.snapshot().projection;

        // The Outline lists logical headings; a click reveals the owner's real source.
        await b.wait(async () => !!(await outline('1.1 Installing')));
        const entry = await outline('1.1 Installing');
        await b.click(entry.x, entry.y);
        await b.wait(async () => (await text('#semantic-subject')).includes('Heading level 2'));
        const selected = await b.evaluate(
            `(()=>{const s=getSelection();return s?s.toString():''})()`,
        );
        check(selected.includes('Installing'), `Reveal selected the owner: ${selected}`);
        check(app.snapshot().projection === original, 'Navigation changes no source');

        // Why here? answers from composition; with nothing moving it says so.
        await click('#semantic-why');
        await b.wait(async () => (await text('#semantic-why-result')).length > 0);

        // Rename id: declaration and references in one transaction, one Undo step.
        await click('#semantic-label');
        await b.key('a', ['Control']);
        await b.type('install-step');
        await click('#semantic-label-rename');
        await b.wait(() => app.snapshot().projection.includes('\\heading(install-step,'));
        const renamed = app.snapshot().projection;
        check(!renamed.includes('\\ref(install)'), 'Every reference follows the id');
        check(
            renamed.replaceAll('install-step', 'install') === original,
            'Only the label bytes changed',
        );
        await current();
        await click('[data-command=undo]');
        await b.wait(() => app.snapshot().projection === original);
        await current();

        // Numbering (LANGUAGE_12 §8): a heading offers its level's numbering, written into the
        // `for:` style of that level; the outline relabels every such heading. One Undo step.
        {
            // The Outline is rebuilt when the publication after Undo installs, which may follow
            // the preview's own readiness: click the entry as it stands until its form shows.
            const formShown = () =>
                b.evaluate(`!document.querySelector('#semantic-numbering-form').hidden`);
            for (let attempt = 0; attempt < 10 && !(await formShown()); ++attempt) {
                const again = await outline('1.1 Installing');
                if (again) await b.click(again.x, again.y);
                for (let k = 0; k < 10 && !(await formShown()); ++k)
                    await new Promise((resolve) => setTimeout(resolve, 100));
            }
            await b.wait(formShown);
            check(
                (await text('#semantic-numbering-of')) === 'Numbering of level 2 headings',
                'The heading names its level',
            );
            await b.evaluate(
                '(()=>{const s=document.querySelector("#semantic-numbering");s.value="roman";s.dispatchEvent(new Event("change",{bubbles:true}))})()',
            );
            await click('#semantic-numbering-apply');
            await b.wait(() =>
                app
                    .snapshot()
                    .projection.includes('\\style(for: \\heading(level: 2), numbering: roman)'),
            );
            await current();
            await b.wait(async () => !!(await outline('1.i Installing')));
            await click('[data-command=undo]');
            await b.wait(() => app.snapshot().projection === original);
            await current();
        }

        // A selected reference offers its target and moves there: read-only navigation.
        // The Undo above scrolls the Source to its caret at the editor's next frame: click the
        // link body where it then stands.
        await b.clickAt(sourceTextPoint('how to run', 1));
        // Why here? answers for the Source caret: wait until it stands in the link's body.
        await b.wait(() =>
            b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view,at=v.state.doc.toString().indexOf('how to run'),h=v.state.selection.main.head;return at>=0&&h>at&&h<at+10})()`,
            ),
        );
        await b.wait(async () => {
            await click('#semantic-why');
            return (await text('#semantic-subject')).includes('Link to');
        });
        await click('#semantic-goto');
        await b.wait(async () => (await text('#semantic-subject')).includes('Using'));
        check(app.snapshot().projection === original, 'Go to target changes no source');

        // A figure names its story; an image placed on a designed page names that page. The
        // article's own pages hold only its text: add a designed page after them.
        await click('#publishing-toggle');
        await click('#pages-add');
        await b.wait(() => app.snapshot().projection.includes('\\page(width:'));
        await current();
        await click('#page-list li:last-child button');
        await current();
        await b.files('#place-image-file', [png]);
        await b.wait(() =>
            b.evaluate(
                'document.querySelector("#tool-image").getAttribute("aria-pressed")==="true"',
            ),
        );
        // The drag lands on the canvas's drawing surface, which a designed page has once the
        // canvas holds the graph naming the new page: wait for it on the last page.
        await b.wait(() =>
            b.evaluate(
                `(()=>{const all=document.querySelector('#native-frame').contentDocument.querySelectorAll('svg.page');return !!all[all.length-1]?.querySelector('[data-publishing-draw="image"]')})()`,
            ),
        );
        const page = await b.evaluate(
            `(()=>{const f=document.querySelector('#native-frame'),all=f.contentDocument.querySelectorAll('svg.page'),s=all[all.length-1];s.scrollIntoView({block:'center'});const at=(x,y)=>{const p=s.createSVGPoint();p.x=x;p.y=y;const q=p.matrixTransform(s.getScreenCTM()),r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y};};return[at(1,1),at(3,2)];})()`,
        );
        await b.drag(page[0], page[1]);
        await b.wait(() => app.snapshot().projection.includes('\\image('));
        await current();
        await click('#publishing-frame-tool');
        const placed = app.snapshot().projection;
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector('#native-frame').contentDocument.querySelector('[data-publishing-object] rect')`,
            ),
        );
        await queriesQuiet(b);
        // The placed image has no id: the canvas names it `#N`, its node in this revision. Text
        // and figures added below are no page tree nodes, so N stays.
        const imageId = await b.evaluate(
            `document.querySelector('#native-frame').contentDocument.querySelector('[data-publishing-object^="#"][aria-label^="Image"]').dataset.publishingObject`,
        );
        const object = await b.evaluate(
            `(()=>{const f=document.querySelector('#native-frame'),g=f.contentDocument.querySelector('[data-publishing-object="${imageId}"] rect');g.scrollIntoView({block:'center',inline:'center'});const r=g.getBoundingClientRect(),o=f.getBoundingClientRect();return{x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2};})()`,
        );
        await b.click(object.x, object.y);
        await b.wait(async () => (await text('#image-placement')).includes('Placed on page'));

        // Text before a figure moves it with its caption, and the designed page with the image
        // stays after the article's pages; deleting the image empties that page; Undo restores
        // exact source and both.
        const pages = () =>
            b.evaluate(
                `[...document.querySelector('#native-frame').contentDocument.querySelectorAll('svg.page')].map((p)=>[...p.querySelectorAll('svg[data-image]')].map((i)=>i.getAttribute('data-image').split(' ')[3]))`,
            );
        const art = '4294967296';
        const last = (at) => at[at.length - 1];
        await b.evaluate(`window.prompt=()=>'fig-a'`);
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
        await click('[data-command=figure]');
        await b.wait(() => app.snapshot().projection.includes('\\figure('));
        await current();
        const withFigure = app.snapshot().projection;
        await b.wait(async () => !!(await outline('Figure')));
        const figure = await outline('Figure');
        await b.click(figure.x, figure.y);
        await b.wait(async () =>
            (await text('#semantic-placement')).includes('Follows text in story article'),
        );
        check(
            await b.evaluate(`!document.querySelector('#semantic-figure-form').hidden`),
            'A selected figure offers its fields',
        );
        const figurePage = (at) => at.findIndex((p) => p.some((x) => x !== art));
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
        check(last(await pages()).includes(art), 'The artwork stayed on its designed page');
        // At most one Undo step a typed key: Firefox types each key on its own, 280 of them.
        const typed = 'Aa\n\n'.length * 70;
        for (let i = 0; i <= typed && app.snapshot().projection !== withFigure; ++i) {
            // One Undo at a time: a second click before the first commits would overshoot.
            const cursor = app.snapshot().cursor;
            await click('[data-command=undo]');
            await b.wait(() => app.snapshot().cursor === cursor - 1);
            await current();
        }
        check(app.snapshot().projection === withFigure, 'Undo restored the exact source');
        await b.wait(async () => figurePage(await pages()) === firstFigure);
        await click('#publishing-frame-tool');
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector('#native-frame').contentDocument.querySelector('[data-publishing-object] rect')`,
            ),
        );
        await queriesQuiet(b);
        const restored = await b.evaluate(
            `(()=>{const f=document.querySelector('#native-frame'),g=f.contentDocument.querySelector('[data-publishing-object="${imageId}"] rect');g.scrollIntoView({block:'center',inline:'center'});const r=g.getBoundingClientRect(),o=f.getBoundingClientRect();return{x:o.x+r.x+r.width/2,y:o.y+r.y+r.height/2};})()`,
        );
        await b.click(restored.x, restored.y);
        await click('#object-delete');
        // The figure's picture names the same file and stays.
        const images = (text) => text.split('\\image(').length - 1;
        await b.wait(() => images(app.snapshot().projection) === images(withFigure) - 1);
        await current();
        await b.wait(async () => !(await pages()).flat().includes(art));
        await click('[data-command=undo]');
        await b.wait(() => app.snapshot().projection === withFigure);
        await current();
        await b.wait(async () => last(await pages()).includes(art));
        // Ref beside an Outline entry (LANGUAGE_12 §3: an id serves only references): Callouts'
        // heading has none, so it gets one from its title and the reference stands at the Source
        // caret, in one Undo step.
        {
            await click('[data-command=examples]');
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
            const ref = await b.evaluate(
                `(()=>{const li=[...document.querySelectorAll('#outline-list li')].find((x)=>x.textContent.includes('Harbour notes')),e=li?.querySelector('.outline-ref');if(!e)return null;e.scrollIntoView({block:'nearest'});const r=e.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2};})()`,
            );
            check(!!ref, 'The id-less heading offers Ref');
            await b.click(ref.x, ref.y);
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
            await click('[data-command=undo]');
            await b.wait(() => app.snapshot().projection === callouts);
            await current();
        }
        check(!b.errors.length, JSON.stringify(b.errors));
        if (shot) await b.screenshot(shot);
        console.log(JSON.stringify({ browser: b.version, outlineNavigation: true }));
    });
} finally {
    await app.close();
}
