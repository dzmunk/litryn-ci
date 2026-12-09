// Real source input reaches the bounded journal; UI reports pruning honestly.
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { withEditorBrowser, check, chooseSplit } from './editor_browser_driver.mjs';
import { caretAtOffset } from './story_fixture.mjs';
const [worker = 'build-native-edit/litryn_editor_worker', browser = 'google-chrome'] =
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
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await chooseSplit(b);
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector, { y: 12 });
        };
        await click('.cm-content');
        await b.key('a', ['Control']);
        const inStory = (text) => `\\paginate(text){${text}}\n`;
        await b.type(inStory('x'));
        await b.wait(() => app.snapshot().projection === inStory('x'));
        await caretAtOffset(b, inStory('x').indexOf('}'));
        for (let i = 0; i < 1001; i++) {
            await b.type('a');
            await b.wait(() => app.snapshot().projection.length === inStory('x').length + i + 1);
        }
        await b.wait(() =>
            b.evaluate(
                'document.querySelector("#connection-state").textContent.includes("Older Undo steps discarded")',
            ),
        );
        const before = app.snapshot();
        check(
            before.steps === 1000 && before.truncated > 0,
            'Native history is bounded and reports complete-entry pruning',
        );
        check(
            before.projection === inStory('x' + 'a'.repeat(1001)),
            'History pruning preserves every accepted source character',
        );
        // Source acknowledgement precedes its scheduled render. Wait for that frame
        // too, so the render cannot disable the button between readiness and click.
        await b.wait(() => app.snapshot().preview === 'current');
        await b.wait(() =>
            b.evaluate(
                'document.querySelector("#native-frame").contentWindow.litrynPreview?.isActive()&&!document.querySelector("[data-command=undo]").disabled',
            ),
        );
        await click('[data-command=undo]');
        await b.wait(() => app.snapshot().projection === inStory('x' + 'a'.repeat(1000)));
        check(
            BigInt(app.snapshot().revision) === BigInt(before.revision) + 1n,
            'Undo after pruning is one new source transaction',
        );
        // A second press during the first takes the next step; none is refused or lost.
        await b.evaluate(
            `(()=>{const c=document.querySelector('.cm-content');for(let i=0;i<3;i++)c.dispatchEvent(new InputEvent('beforeinput',{inputType:'historyUndo',bubbles:true,cancelable:true}));})()`,
        );
        await b.wait(() => app.snapshot().projection === inStory('x' + 'a'.repeat(997)));
        check(
            BigInt(app.snapshot().revision) === BigInt(before.revision) + 4n,
            'Presses during a command are separate Undo steps',
        );
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                steps: before.steps,
                truncated: before.truncated,
                acceptedSourceLength: before.projection.length,
                undoAfterPruning: true,
            }),
        );
    });
} finally {
    await app.close();
}
