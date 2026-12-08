// A list item, link body and caption are authored text: real typing lands in their
// source, one exact Undo restores it, and generated markers and numbers stay output. Text before
// and after a block inside its paragraph is typed into in place, and the caret crosses the block.
// A listing's shared indentation is not shown: indenting it in Source leaves the page unchanged.
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    withEditorBrowser,
    check,
    chooseSplit,
    clickExample,
    sourceTextPoint,
} from './editor_browser_driver.mjs';
const [worker = 'build-native-edit/litryn_editor_worker', browser = 'google-chrome', shot] =
    process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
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
                b.evaluate(`!document.querySelector(${JSON.stringify(selector)}).disabled`),
            );
            await b.clickElement(selector, { y: 12 });
        };
        await b.evaluate('window.confirm=()=>true');
        await click('[data-command=examples]');
        await clickExample(b, 'Technical article');
        await b.wait(() => app.snapshot().projection.includes('\\list(kind: numbered)'));
        await b.wait(() => app.snapshot().preview === 'current');
        const original = app.snapshot().projection;
        // With `end`, the caret goes after the word. A reveal or Undo scrolls the Source at the
        // editor's next frame: click the word where it then stands.
        const place = (word, end = false) =>
            b.clickAt(sourceTextPoint(word, end ? word.length - 1 : 0, end));
        for (const [word, opener] of [
            ['Unpack', '\\item{'],
            ['how to run', '\\link(usage){'],
            ['nested point', '\\item{'],
        ]) {
            await place(word);
            await click('[data-command=reveal-document]');
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector('#native-frame').contentWindow.litrynPreview?.observe?.().caret?.usable!==false`,
                ),
            );
            await b.type('Z');
            await b.wait(() => app.snapshot().projection.length === original.length + 1);
            const edited = app.snapshot().projection;
            const at = edited.indexOf('Z', edited.indexOf(opener));
            check(at >= 0, `Typing ${word} edits its own authored text`);
            check(
                edited.slice(0, at) + edited.slice(at + 1) === original,
                'Exactly one byte changed and unrelated bytes survive',
            );
            await b.wait(() => app.snapshot().preview === 'current');
            await click('[data-command=undo]');
            await b.wait(() => app.snapshot().projection === original);
            await b.wait(() => app.snapshot().preview === 'current');
        }
        // A list and a listing inside one paragraph (LANGUAGE_12 §12): the text before and after
        // each is typed into in place, and the caret crosses the block into the list's text.
        // The document selection the reveal resolved, once it has (the notice says so).
        const settle = async () => {
            await b.wait(() =>
                b.evaluate(
                    `!/^Resolving/.test(document.getElementById('notice').textContent)&&!!document.querySelector('#native-frame').contentWindow.litrynPreview.observe().nativeSelection`,
                ),
            );
            const notice = await b.evaluate(`document.getElementById('notice').textContent`);
            check(!/No unique exact mapping/.test(notice), notice);
        };
        for (const [word, opener] of [
            ['report as', 'the tool writes its\nreport as'],
            ['in that order', 'the problems found,}}\nin that order'],
            ['after which', 'report.litryn}\nafter which'],
        ]) {
            await place(word, true);
            await b.clickElement('[data-command=reveal-document]');
            await settle();
            await b.type('Z');
            await b.wait(() => app.snapshot().projection.length === original.length + 1);
            const edited = app.snapshot().projection;
            const at = edited.indexOf('Z', edited.indexOf(opener));
            check(
                at === edited.indexOf(opener) + opener.length,
                `Typing at ${word} lands there: ${JSON.stringify(edited.slice(edited.indexOf('Z') - 30, edited.indexOf('Z') + 10))}`,
            );
            check(edited.slice(0, at) + edited.slice(at + 1) === original, 'One byte changed');
            await b.wait(() => app.snapshot().preview === 'current');
            await click('[data-command=undo]');
            await b.wait(() => app.snapshot().projection === original);
            await b.wait(() => app.snapshot().preview === 'current');
        }
        await place('in that order', true);
        await b.clickElement('[data-command=reveal-document]');
        await settle();
        for (let k = 0; k <= 'in that order'.length; ++k) await b.key('ArrowLeft');
        await b.type('Z');
        await b.wait(() => app.snapshot().projection.length === original.length + 1);
        {
            const edited = app.snapshot().projection;
            const at = edited.indexOf('Z', edited.indexOf('the problems'));
            check(
                at > 0 && at < edited.indexOf('}}\nin that order'),
                'Left from the text after the list crosses into its last item',
            );
            await b.wait(() => app.snapshot().preview === 'current');
            await click('[data-command=undo]');
            await b.wait(() => app.snapshot().projection === original);
        }
        // An indented listing (LANGUAGE_12 §12, "Verbatim"): the indentation its lines share is
        // not shown, so Tab over its lines in Source moves every one right and leaves the page as
        // it was; Undo.
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector('#native-frame')?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector('#document-pane').getAttribute('aria-busy')==='false';})()`,
                ),
            );
        const paint = () =>
            b.evaluate(
                `[...document.querySelector('#native-frame').contentDocument.querySelectorAll('[data-lines]')].map((e)=>e.dataset.lines+':'+e.innerHTML).join('|')`,
            );
        await click('[data-command=examples]');
        await clickExample(b, 'Code and literal text');
        await b.wait(() => app.snapshot().projection.includes('  \\verbatim{'));
        await ready();
        const listing = app.snapshot().projection;
        const painted = await paint();
        check(painted.length > 0, 'The listing is painted');
        await b.clickAt(sourceTextPoint('-- This line is data', 0));
        for (let k = 0; k < 5; ++k) await b.key('ArrowDown', ['Shift']);
        await b.key('Tab');
        await b.wait(() => app.snapshot().projection !== listing);
        const indented = app.snapshot().projection;
        check(
            indented.includes('\n      -- This line is data') &&
                indented.includes('\n      end\n    }'),
            `Tab indents the listing's lines: ${JSON.stringify(indented.slice(indented.indexOf('verbatim'), indented.indexOf('verbatim') + 160))}`,
        );
        await ready();
        check((await paint()) === painted, 'Indenting the listing leaves the page as it was');
        await click('[data-command=undo]');
        await b.wait(() => app.snapshot().projection === listing);
        await ready();
        check((await paint()) === painted, 'Undo restores the listing');
        if (shot) await b.screenshot(shot);
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                nativeListLinkEditing: true,
                blockInParagraph: true,
                indentedListing: true,
            }),
        );
    });
} finally {
    await app.close();
}
