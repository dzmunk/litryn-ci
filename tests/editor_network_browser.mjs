import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { withEditorBrowser, check, openSourcePane } from './editor_browser_driver.mjs';
import { caretToStoryEnd, storySource } from './story_fixture.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
const [worker = 'build-native-edit/litryn_editor_worker', browser = 'google-chrome'] =
    process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) =>
        path.join('dependencies/fonts/tinos', `Tinos-${face}.ttf`),
    ),
});
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 900);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await openSourcePane(b);
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        await click('.cm-content');
        await b.key('a', ['Control']);
        const inStory = (text) => storySource('', text);
        const shown = (text) => inStory(text).replaceAll('\n', '');
        await b.type(inStory('Hello'));
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello') &&
                app.snapshot().preview === 'current',
        );
        await caretToStoryEnd(b, inStory('Hello'));
        const before = app.snapshot();
        // Lose one response after the actual native commit. The browser must recover
        // through status + identical replay, never through a second source command.
        await b.evaluate(
            `(()=>{const original=fetch.bind(window);window.networkControl={mode:'lost',requests:[]};window.fetch=async(...args)=>{const c=networkControl,route=String(args[0]);if(c.mode==='offline'&&(route==='command'||route==='state'))throw Error('Controlled connection loss');const response=await original(...args);if(route==='command'){c.requests.push(JSON.parse(args[1].body));if(c.mode==='lost'){c.mode='normal';throw Error('Controlled lost committed response');}}return response;};})()`,
        );
        await b.type('X');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('HelloX') &&
                app.snapshot().preview === 'current',
        );
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(".cm-content").textContent===${JSON.stringify(shown('HelloX'))}`,
            ),
        );
        check(
            BigInt(app.snapshot().revision) === BigInt(before.revision) + 1n &&
                app.snapshot().cursor === before.cursor + 1,
            'Lost response commits once',
        );
        // The host has committed and rendered the edit once its first response is lost; the page's
        // replay is answered after that render, so its receipt is awaited before it is compared.
        await b.wait(() => b.evaluate('networkControl.requests.length >= 2'));
        const requests = await b.evaluate('networkControl.requests');
        check(
            requests.length === 2 && JSON.stringify(requests[0]) === JSON.stringify(requests[1]),
            'Replay retains exact command identity/payload',
        );
        await b.evaluate("networkControl.mode='offline'");
        const ack = app.snapshot();
        await b.type('Y');
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('session.state')}).textContent.includes("Disconnected")`,
            ),
        );
        check(
            app.snapshot().revision === ack.revision &&
                app.snapshot().projection === inStory('HelloX'),
            'Disconnected draft is not committed',
        );
        check(
            (await b.evaluate('document.querySelector(".cm-content").textContent')) ===
                shown('HelloXY'),
            'Uncommitted source draft retained',
        );
        await click(hook('problems.toggle'));
        await click(hook('problems.recovery-bundle'));
        let recovery;
        await b.wait(async () => {
            try {
                const name = (await fs.readdir(b.downloadDir)).find((n) => n.endsWith('.json'));
                if (!name) return false;
                recovery = JSON.parse(await fs.readFile(path.join(b.downloadDir, name), 'utf8'));
                return !!recovery.acknowledgedSource;
            } catch {
                return false;
            }
        });
        check(
            Buffer.from(recovery.acknowledgedSource.bytes, 'base64').toString() ===
                inStory('HelloX') &&
                recovery.projectedSourceDraft === inStory('HelloXY') &&
                !recovery.committed,
            'Recovery separates exact committed bytes and pending draft',
        );
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                lostResponseExactlyOnce: true,
                disconnectedDraftRetained: true,
                acknowledged: 'HelloX',
                draft: 'HelloXY',
            }),
        );
    });
} finally {
    await app.close();
}
