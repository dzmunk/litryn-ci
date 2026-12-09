// HTTPS smoke journey through the real portal, cookies, native assets and inputs.
import assert from 'node:assert/strict';
import { withEditorBrowser } from '../../tests/editor_browser_driver.mjs';
const address = 'https://litryn.munkworks.org/';
await withEditorBrowser(process.argv[2] || 'google-chrome', async (b) => {
    let opened = false;
    const click = async (selector) => {
        const p = await b.evaluate(
            `(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e||e.disabled)throw Error('Control unavailable');const r=e.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2};})()`,
        );
        await b.click(p.x, p.y);
    };
    const snapshot = () =>
        b.evaluate(
            "fetch(new URL('state',location.href)).then(r=>{if(!r.ok)throw Error('State unavailable');return r.json()})",
        );
    const active = () =>
        b.evaluate('!!document.querySelector("iframe")?.contentWindow.litrynPreview?.isActive()');
    try {
        await b.viewport(1440, 900);
        await b.navigate(address);
        await b.wait(() => b.evaluate(`!!document.querySelector('form[action="/new"] button')`));
        await click('form[action="/new"] button');
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        opened = true;
        await b.wait(active);
        const before = await snapshot();
        // New places a caret in the starter's empty story; visual typing writes it.
        await b.type('Hello from the public Litryn editor.');
        await b.wait(
            async () =>
                (await snapshot()).projection.includes('Hello from the public Litryn editor.') &&
                (await active()),
        );
        const edited = await snapshot();
        await click('[data-command=undo]');
        await b.wait(
            async () => (await snapshot()).cursor === edited.cursor - 1 && (await active()),
        );
        await click('[data-command=redo]');
        await b.wait(async () => (await snapshot()).source === edited.source && (await active()));
        const restored = await snapshot();
        assert.notEqual(edited.source, before.source);
        assert.equal(
            await b.evaluate(
                '!!document.querySelector("iframe").contentDocument.querySelector("defs path[d]")',
            ),
            true,
        );
        assert.equal(b.errors.length, 0, 'Browser exceptions');
        console.log(
            JSON.stringify({
                result: 'PASS',
                browser: b.version,
                build: restored.build,
                publicHTTPS: true,
                sourceUndoRedo: true,
                nativePublication: true,
            }),
        );
    } catch (error) {
        console.error(
            JSON.stringify({
                failure: error.message,
                page: await b.evaluate('document.body.innerText.slice(0,2000)'),
                errors: b.errors,
            }),
        );
        throw error;
    } finally {
        // Only this isolated browser profile's visitor session is closed.
        if (opened) {
            assert.equal(
                await b.evaluate("fetch('/close',{method:'POST'}).then(r=>r.status)"),
                200,
            );
        }
    }
});
