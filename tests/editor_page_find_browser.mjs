// Find and Replace on the page (EDITOR_APP "Find"): with the page holding the keyboard,
// Ctrl+F opens the page's find bar; the matches the text holds are counted and highlighted there
// (not the one in a style's name), Enter and Shift+Enter select them on the page, one in overset
// text in Source, the count saying so, Replace writes the selected one and Replace All every one
// counted, each one Undo step, the bar keeping the keyboard and the caret after the last one, and
// Escape closes the bar, its highlights leaving the page. Add Paginate from the Page menu writes a
// paginate of the page's size after the file's last declaration, one Undo step, leaving out what
// the document's own page size gives it.
// argv: worker, browser, route (native or wasm).
import path from 'node:path';
import fs from 'node:fs/promises';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    withEditorBrowser,
    check,
    openSourcePane,
    sourceTextPoint,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';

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
// "harbour" five times in the source: once a style's name, once the document naming it, and three
// times in the text, the page's three matches. "tide" once, at the end of a story its small frame
// leaves overset.
const source = String.raw`\style(harbour,font-family:"Tinos",font-size:12pt,language:"en-us")
\document(style:harbour,width:5in,height:8in)
\paginate(text,width:5in,height:7in,margin:(top:0.5in,bottom:0.5in)){
The harbour wall stands.

A harbour light. Old Harbour.
}
\page(small,width:3in,height:3in){\frame(f,x:0.5in,y:0.5in,width:2in,height:0.5in)}
\story(s,through:[f]){${'word '.repeat(200)}tide.}
`;
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector, { y: 10 });
        };
        let last = { projection: '', preview: '' };
        const read = async () => {
            const s = await b.evaluate(
                `(async()=>{const r=await fetch('state');if(!r.ok)throw Error(await r.text());return r.json()})()`,
            );
            last = { projection: Buffer.from(s.source, 'base64').toString(), preview: s.preview };
            return last;
        };
        const until = (test, ms) =>
            b.wait(async () => {
                try {
                    return test(await read());
                } catch {
                    return false;
                }
            }, ms);
        const current = () => until((s) => s.preview === 'current');
        stage = 'open';
        const file = path.join(b.downloadDir, 'page-find.litryn');
        await fs.writeFile(file, source);
        await b.evaluate('window.confirm=()=>true');
        await b.files(hook('file.open-input'), [file]);
        await until((s) => s.projection.includes('harbour wall') && s.preview === 'current');
        const original = last.projection;
        const frame = `document.querySelector(${jsHook('preview.frame')})`;
        const pageSelection = () =>
            b.evaluate(`${frame}.contentWindow.litrynPreview?.selectionState().nativeSelection`);
        const bar = `document.querySelector(${jsHook('page-find.panel')})`;
        const count = () =>
            b.evaluate(`${`${bar}.querySelector(${jsHook('search.count')})`}.textContent`);
        const found = () =>
            b.evaluate(
                `${frame}.contentDocument.querySelectorAll('[data-native-edit=found]').length`,
            );
        const counted = (text) =>
            b
                .wait(async () => (await count()) === text)
                .catch(async () => {
                    throw Error(`${stage}: the count reads "${await count()}", not "${text}"`);
                });

        stage = 'Ctrl+F on the page opens the page’s find bar';
        // The caret in the first paragraph on the page: placed in Source, then shown on the page.
        await openSourcePane(b);
        await b.clickAt(sourceTextPoint('wall', 1, true));
        await click(hook('selection.reveal-document'));
        // The document opened with a caret on the page already: the reveal is seen by the
        // keyboard coming to the page from Source.
        await b.wait(
            async () => (await pageSelection()) && b.evaluate(`document.activeElement===${frame}`),
        );
        check(await b.evaluate(`!${bar}`), 'Find has no controls before its first use');
        await b.key('f', ['Control']);
        // Typing immediately must go to Find even on its first use.
        await b.type('harbour');
        await b.wait(() => b.evaluate(`!!${bar}&&!${bar}.hidden`));
        await b.wait(() =>
            b.evaluate(
                `document.activeElement===${`${bar}.querySelector(${jsHook('search.text')})`}`,
            ),
        );
        console.log(`PASS ${stage}`);

        stage = 'the page’s three matches are counted and highlighted, not the style’s name';
        await counted('3 matches');
        await b.wait(async () => (await found()) >= 3);
        console.log(`PASS ${stage}`);

        stage = 'Enter and Shift+Enter select the matches on the page, the field keeping the keys';
        await b.key('Enter');
        await counted('2 of 3'); // After the caret in the first paragraph: "A harbour light".
        check((await pageSelection())?.collapsed === false, 'the match is selected on the page');
        await b.key('Enter');
        await counted('3 of 3');
        await b.key('Enter');
        await counted('1 of 3');
        await b.key('Enter', ['Shift']);
        await counted('3 of 3');
        await b.key('Enter', ['Shift']);
        await counted('2 of 3');
        check(
            await b.evaluate(
                `document.activeElement===${`${bar}.querySelector(${jsHook('search.text')})`}`,
            ),
            'the field keeps the keyboard',
        );
        console.log(`PASS ${stage}`);

        stage = 'Replace writes the selected match and selects the next, one Undo step';
        await b.key('h', ['Control']);
        await b.wait(() =>
            b.evaluate(
                `document.activeElement===${`${bar}.querySelector(${jsHook('search.replacement')})`}`,
            ),
        );
        await b.type('port');
        await click(`${hook('page-find.panel')} ${hook('search.replace')}`);
        await until((s) => s.projection.includes('A port light') && s.preview === 'current');
        await counted('2 of 2'); // "Old Harbour", after the one replaced.
        check(last.projection.includes('\\style(harbour'), 'the style’s name is not replaced');
        await click(hook('edit.undo'));
        await until((s) => s.projection === original && s.preview === 'current');
        console.log(`PASS ${stage}`);

        stage = 'Replace All writes every match counted, one Undo step';
        await counted('3 matches');
        await click(`${hook('page-find.panel')} ${hook('search.replace-all')}`);
        await until(
            (s) =>
                s.projection.includes('The port wall') &&
                s.projection.includes('A port light. Old port.') &&
                s.preview === 'current',
        );
        check(last.projection.includes('\\document(style:harbour,'), 'the name stays');
        await counted('No matches');
        await click(hook('edit.undo'));
        await until((s) => s.projection === original && s.preview === 'current');
        await counted('3 matches');
        console.log(`PASS ${stage}`);

        const holds = (control) =>
            b.wait(() => b.evaluate(`document.activeElement===${bar}.querySelector(${control})`));
        const replaceAll = async (text, press) => {
            await b.key('h', ['Control']);
            await holds(jsHook('search.replacement'));
            await counted('3 matches');
            await b.type(text);
            await press();
        };
        const byClick = () => click(`${hook('page-find.panel')} ${hook('search.replace-all')}`);
        const bySpace = async () => {
            await b.key('Tab');
            await b.key('Tab');
            await holds(jsHook('search.replace-all'));
            await b.key(' ');
        };
        const replacedBy = (text) => {
            const at = original.indexOf('The harbour');
            return original.slice(0, at) + original.slice(at).replaceAll(/harbour/gi, text);
        };
        const closed = async () => {
            await b.wait(() => b.evaluate(`${bar}.hidden`));
            await b.wait(async () => (await found()) === 0);
        };
        const holdsSource = (text) => until((s) => s.projection === text);
        const undone = async (text) => {
            await b.key('z', ['Control']);
            await holdsSource(text);
            await b.key('z', ['Control']);
            await until((s) => s.projection === original && s.preview === 'current');
        };
        for (const [text, count, press] of [
            ['great harbour wall', '3 matches', byClick],
            ['sea', 'No matches', bySpace],
            ['seaside', 'No matches', byClick],
        ]) {
            stage = `Replace All by "${text}": the bar has the keyboard, the next keys the place after`;
            await replaceAll(text, press);
            const replaced = replacedBy(text);
            await until((s) => s.projection === replaced && s.preview === 'current');
            await counted(count);
            await holds(jsHook('search.text'));
            await b.key('Escape');
            await closed();
            await b.type('s');
            await holdsSource(replaced.replace(`Old ${text}.`, `Old ${text}s.`));
            await undone(replaced);
        }
        console.log(
            'PASS Replace All leaves the bar the keyboard and the caret after the last one',
        );

        // Tinos has no such character: the page stays as it was, the source is written.
        stage = 'Replace All by a character the page cannot show leaves the bar the keyboard too';
        const boat = replacedBy('quay \u{1F6A2}');
        await replaceAll('quay \u{1F6A2}', bySpace);
        await holdsSource(boat);
        await holds(jsHook('search.text'));
        await b.key('Escape');
        await b.wait(() => b.evaluate(`${bar}.hidden`));
        await b.key('z', ['Control']);
        await until((s) => s.projection === original && s.preview === 'current');
        console.log(`PASS ${stage}`);

        stage = 'Escape while the matches are replaced closes the bar for good';
        await replaceAll('port', byClick);
        await b.key('Escape');
        await until((s) => s.projection === replacedBy('port') && s.preview === 'current');
        await b.wait(async () => (await pageSelection())?.collapsed);
        await b.type('s');
        await holdsSource(replacedBy('port').replace('Old port.', 'Old ports.'));
        await closed();
        await undone(replacedBy('port'));
        await closed();
        await b.key('f', ['Control']);
        await holds(jsHook('search.text'));
        await counted('3 matches');
        console.log(`PASS ${stage}`);

        stage = 'a match in overset text is counted and selected in Source, the count saying so';
        const field = `${bar}.querySelector(${jsHook('search.text')})`;
        await b.evaluate(`${field}.focus(),${field}.select()`);
        await b.type('tide');
        await counted('1 match');
        await b.key('Enter');
        await counted('1 of 1, in overset text');
        await b.wait(() =>
            b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view,s=v.state.selection.main;return v.state.sliceDoc(s.from,s.to)==='tide'})()`,
            ),
        );
        check(await b.evaluate(`document.activeElement===${field}`), 'the field keeps the keys');
        await b.evaluate(`${field}.select()`);
        await b.type('harbour');
        await counted('3 matches');
        console.log(`PASS ${stage}`);

        stage = 'Escape closes the bar and its highlights leave the page';
        await b.evaluate(`${`${bar}.querySelector(${jsHook('search.text')})`}.focus()`);
        await b.key('Escape');
        await b.wait(() => b.evaluate(`${bar}.hidden`));
        await b.wait(async () => (await found()) === 0);
        console.log(`PASS ${stage}`);

        // The page is 5in by 7in and the document's pages 5in by 8in: the width a new paginate
        // takes already, from the document, is left out, and the height written.
        stage = 'Add Paginate writes a paginate of the page’s size, one Undo step';
        await current();
        await click(hook('menu.page'));
        await click(hook('page-menu.add-paginate'));
        await until(
            (s) =>
                s.projection.startsWith(original.trimEnd()) &&
                /\\paginate\(height: 7in\)\{\n\n\}\n$/.test(s.projection) &&
                s.preview === 'current',
        );
        await click(hook('edit.undo'));
        await until((s) => s.projection === original && s.preview === 'current');
        console.log(`PASS ${stage}`);
    });
} catch (error) {
    console.error(`FAIL at ${stage}`);
    throw error;
} finally {
    await app.close();
}
