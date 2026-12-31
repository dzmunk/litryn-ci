// A list item, link body and caption are authored text: real typing lands in their
// source, one exact Undo restores it, and generated markers and numbers stay output. Backspace in
// a link deletes a letter, and deleting all of its text deletes the link. Text before
// and after a block inside its paragraph is typed into in place, and the caret crosses the block.
// A listing's shared indentation is not shown: indenting it in Source leaves the page unchanged.
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    withEditorBrowser,
    check,
    openSourcePane,
    clickExample,
    clickSourceCaret,
    sourceTextPoint,
} from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
const [worker = 'build-native-edit/litryn_editor_worker', browser = 'google-chrome', shot] =
    process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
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
                b.evaluate(`!document.querySelector(${JSON.stringify(selector)}).disabled`),
            );
            await b.clickElement(selector, { y: 12 });
        };
        await b.evaluate('window.confirm=()=>true');
        await click(hook('file.examples'));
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
            await click(hook('selection.reveal-document'));
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe?.().caret?.usable!==false`,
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
            await click(hook('edit.undo'));
            await b.wait(() => app.snapshot().projection === original);
            await b.wait(() => app.snapshot().preview === 'current');
        }
        // A link's text is deleted as a wrapper's (EDITING "Inside fixed
        // formatting"): Backspace inside it deletes one letter; all of its text selected (in
        // Source, revealed in the document) and deleted deletes the link with its target and one of
        // the two spaces round it. Each is one exact Undo step.
        {
            const caretUsable = () =>
                b.wait(() =>
                    b.evaluate(
                        `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe?.().caret?.usable!==false`,
                    ),
                );
            const deleted = [
                ['\\link(usage){how to run it}', '\\link(usage){how to run i}', 0],
                ['read \\link(usage){how to run it} or', 'read or', 'how to run it'.length],
            ];
            for (const [before, after, selected] of deleted) {
                // The selection made in Source, then revealed in the document.
                await place('how to run it', true);
                for (let k = 0; k < selected; ++k) await b.key('ArrowLeft', ['Shift']);
                await click(hook('selection.reveal-document'));
                await caretUsable();
                if (selected) {
                    await b.wait(() =>
                        b.evaluate(
                            `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection?.collapsed===false`,
                        ),
                    );
                }
                await b.key(selected ? 'Delete' : 'Backspace');
                const expected = original.replace(before, after);
                check(expected !== original, `The link stage finds ${before}`);
                await b.wait(() => app.snapshot().projection !== original);
                check(
                    app.snapshot().projection === expected,
                    `Deleting in the link writes ${after}: ${JSON.stringify(app.snapshot().projection.slice(app.snapshot().projection.indexOf('then read'), app.snapshot().projection.indexOf('then read') + 60))}`,
                );
                await b.wait(() => app.snapshot().preview === 'current');
                await click(hook('edit.undo'));
                await b.wait(() => app.snapshot().projection === original);
                await b.wait(() => app.snapshot().preview === 'current');
            }
        }
        // A list and a listing inside one paragraph (LANGUAGE §12): the text before and after
        // each is typed into in place, and the caret crosses the block into the list's text.
        // The document selection the reveal resolved, once it has: the page takes the keyboard
        // from Source with its selection.
        const settle = async () => {
            await b.wait(() =>
                b.evaluate(
                    `document.activeElement===document.querySelector(${jsHook('preview.frame')})&&!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.observe().nativeSelection`,
                ),
            );
            const notice = await b.evaluate(
                `document.querySelector(${jsHook('status.notice')}).textContent`,
            );
            check(!/no place on the page/.test(notice), notice);
        };
        for (const [word, opener] of [
            ['report as', 'the tool writes its\nreport as'],
            ['in that order', 'the problems found,}}\nin that order'],
            ['after which', 'report.litryn}\nafter which'],
        ]) {
            await place(word, true);
            await b.clickElement(hook('selection.reveal-document'));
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
            await click(hook('edit.undo'));
            await b.wait(() => app.snapshot().projection === original);
            await b.wait(() => app.snapshot().preview === 'current');
        }
        await place('in that order', true);
        await b.clickElement(hook('selection.reveal-document'));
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
            await click(hook('edit.undo'));
            await b.wait(() => app.snapshot().projection === original);
        }
        // An indented listing (LANGUAGE §12, "Verbatim"): the indentation its lines share is
        // not shown, so Tab over its lines in Source moves every one right and leaves the page as
        // it was; Undo.
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false';})()`,
                ),
            );
        // The listing's paint, without the page's caret, which Undo leaves at the restored text,
        // and what the canvas draws over it.
        const paint = () =>
            b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('section[data-page]')].map((e)=>{const c=e.cloneNode(true);c.querySelectorAll('[data-native-edit],[data-canvas]').forEach((n)=>n.remove());return e.dataset.page+':'+c.innerHTML}).join('|')`,
            );
        await click(hook('file.examples'));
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
        await click(hook('edit.undo'));
        await b.wait(() => app.snapshot().projection === listing);
        await ready();
        check((await paint()) === painted, 'Undo restores the listing');
        // EDITOR_GUIDE's paste from the listing into the next paragraph. Select the
        // exact range in Source and reveal it, then submit at the frame boundary,
        // with no access to the operating system clipboard.
        const through = 'd\n  }\n\nA level-one ';
        await b.clickAt(sourceTextPoint('    end', 5, true));
        for (const _ of through) await b.key('ArrowRight', ['Shift']);
        await click(hook('selection.reveal-document'));
        await settle();
        const pasted = await b.evaluate(
            `(async()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,p=w.litrynPreview,target=p.commandSelection(p.publication);return target&&target[8]!==target[9]&&await window.litrynEditorFrame.submit(w,target,0,'}\\u2029my ',false)})()`,
        );
        check(pasted?.committed, `Paste at the page selection: ${JSON.stringify(pasted)}`);
        const joined = (at) =>
            listing
                .replace('  \\verbatim{', '  \\verbatim[=[')
                .replace(
                    `    en${through}group can hold double brackets: \\verb[=[t[i[j]]]=].`,
                    `    en}\n    my ${at}group can hold double brackets: t[i[j]].\n  ]=]`,
                );
        await b.wait(() => app.snapshot().projection !== listing);
        check(
            app.snapshot().projection === joined(''),
            `The last line joins the listing: ${JSON.stringify(app.snapshot().projection)}`,
        );
        await ready();
        await b.type('Z');
        await b.wait(() => app.snapshot().projection === joined('Z'));
        await ready();
        await click(hook('edit.undo'));
        await b.wait(() => app.snapshot().projection === joined(''));
        await ready();
        await click(hook('edit.undo'));
        await b.wait(() => app.snapshot().projection === listing);
        await ready();
        check((await paint()) === painted, 'One Undo restores the listing and the paragraph');
        // Type through both kinds of delimiter. Each change keeps the caret in the payload.
        await clickSourceCaret(b, listing, 'tool --help', 4);
        await click(hook('selection.reveal-document'));
        await settle();
        const inline = (code) => listing.replace('\\verb{tool --help}', code);
        await b.type('{');
        await b.wait(() => app.snapshot().projection === inline('\\verb[[tool{ --help]]'));
        await ready();
        await b.type(']]');
        await b.wait(() => app.snapshot().projection === inline('\\verb[=[tool{]] --help]=]'));
        await ready();
        for (let count = 0; count < 3 && app.snapshot().projection !== listing; count++) {
            const before = app.snapshot().projection;
            await click(hook('edit.undo'));
            await b.wait(() => app.snapshot().projection !== before);
            await ready();
        }
        check(app.snapshot().projection === listing, 'Undo restores the original braces and text');
        if (shot) await b.screenshot(shot);
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                nativeListLinkEditing: true,
                linkDeletion: true,
                blockInParagraph: true,
                indentedListing: true,
                pasteIntoListing: true,
                literalDelimiters: true,
            }),
        );
    });
} finally {
    await app.close();
}
