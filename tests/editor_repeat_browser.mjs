// Trusted repeated input, exact bytes and measured publication latency. No OS IME.
import path from 'node:path';
import fs from 'node:fs/promises';
import os from 'node:os';
import { launchEditor } from '../tools/editor.mjs';
import { withEditorBrowser, check, pause, chooseSplit } from './editor_browser_driver.mjs';
import { atStoryEnd, caretToStoryEnd, storySource } from './story_fixture.mjs';
const [worker = 'build-native-edit/litryn_editor_worker', browser = 'google-chrome'] =
    process.argv.slice(2);
const fixture = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-repeat-'));
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) =>
        path.join('tests/fonts/tinos', `Tinos-${face}.ttf`),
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
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return !!e&&!e.disabled&&e.getBoundingClientRect().width>0;})()`,
                ),
            );
            await b.clickElement(selector);
        };
        const paragraphs = Number(process.env.LITRYN_REPEAT_PARAGRAPHS || 1);
        // Line breaking is always optimized; modes vary the remaining composition record.
        const mode = process.env.LITRYN_REPEAT_COMPOSITION || 'default';
        const policies = {
            default: '',
            justify: ', objective:score-only,align:justify',
            all: ', objective:score-only,align:justify,hyphenate:true,glyph-scaling:(min:99%,max:101%),letter-spacing:(min:-0.4%,max:0.8%),protrusion:true',
        };
        check(Object.hasOwn(policies, mode), 'Known configured repeat mode');
        const fixtureMode = process.env.LITRYN_REPEAT_FIXTURE || 'short';
        check(['short', 'prose', 'hyphenation'].includes(fixtureMode), 'Known repeat fixture');
        const prose =
            'Typography begins with words and spaces. A paragraph can choose its lines together so that a short word on one line leaves more room for the next sentence. The native engine measures every glyph from the supplied font.';
        const body = Array.from({ length: paragraphs }, (_, i) =>
            fixtureMode === 'prose'
                ? prose
                : fixtureMode === 'hyphenation'
                  ? i % 2
                      ? '“Hello.”'
                      : 'Some hyphenation'
                  : 'Alpha beta. Hello.',
        ).join('\n\n');
        const source = storySource(
            '\\style(basic, font-family: "Tinos", font-size: 12pt, language: "en-us"' +
                policies[mode] +
                ')\n\\document(style: basic)\n',
            body,
            { flow: `width:${fixtureMode === 'hyphenation' ? '2.5' : '6'}in` },
        );
        const imported = paragraphs > 100 || (fixtureMode === 'prose' && paragraphs >= 100);
        if (imported) {
            // File input exercises production Open without a giant WebDriver key batch.
            // Source is explicitly trusted only after the native import acknowledgement.
            const input = path.join(fixture, 'repeat.litryn');
            await fs.writeFile(input, source);
            const download = await b.evaluate(
                '!document.querySelector("[data-command=download]").hidden',
            );
            await click(download ? '[data-command=download]' : '[data-command=save]');
            await b.wait(() => app.snapshot().exported);
            await b.files('#open-file', [input]);
            await b.wait(() => app.snapshot().projection === source);
            await click('[data-mode=document]');
            try {
                if (!app.snapshot().authorized) await click('[data-command=trust]');
            } catch (error) {
                const s = app.snapshot();
                console.error(
                    JSON.stringify({
                        stage: 'import-trust',
                        paragraphs,
                        trusted: s.trusted,
                        preview: s.preview,
                        phase: s.phase,
                        status: s.renderStatus,
                        button: await b.evaluate(
                            'document.querySelector("[data-command=trust]").outerHTML',
                        ),
                        notice: await b.evaluate('document.querySelector("#notice").textContent'),
                    }),
                );
                throw error;
            }
        } else {
            await click('#source-editor');
            await b.key('a', ['Control']);
            await b.type(source);
        }
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    '!!document.querySelector("#native-frame")?.contentWindow?.litrynPreview?.isActive()',
                ),
            );
        try {
            await b.wait(
                () => app.snapshot().projection === source && app.snapshot().preview === 'current',
            );
            await ready();
        } catch (error) {
            const s = app.snapshot();
            console.error(
                JSON.stringify({
                    paragraphs,
                    trusted: s.trusted,
                    preview: s.preview,
                    phase: s.phase,
                    status: s.renderStatus,
                    diagnostic: s.diagnostic,
                    notice: await b.evaluate('document.querySelector("#notice").textContent'),
                }),
            );
            throw error;
        }
        if (imported) await click('[data-mode=source]');
        await click('#source-editor');
        await caretToStoryEnd(b, source);
        await click('[data-command=reveal-document]');
        await b.wait(() =>
            b.evaluate(
                '!!document.querySelector("#native-frame").contentWindow.litrynPreview.observe().nativeSelection',
            ),
        );
        await b.evaluate(
            `(()=>{window.__inputWork=[];window.__adoptions=[];const fetch=window.fetch.bind(window);window.fetch=async(...args)=>{const start=performance.now();const result=await fetch(...args);const end=performance.now();const reply=await result.clone().json().catch(()=>null);window.__inputWork.push({route:String(args[0]),start,end,nativeCommandCpuUs:reply?.commandCpuUs,nativeRenderCpuUs:reply?.usage?.cpuUs});return result;};let last=null;const sample=()=>{const f=document.querySelector('#native-frame');if(f!==last&&f?.contentWindow?.litrynPreview?.isActive()){last=f;window.__adoptions.push({at:performance.now(),marks:f.contentWindow.performance.getEntriesByType('mark').map(m=>({name:m.name,at:m.startTime})),navigation:f.contentWindow.performance.getEntriesByType('navigation').map(n=>({responseEnd:n.responseEnd,domInteractive:n.domInteractive}))});}requestAnimationFrame(sample);};sample();})()`,
        );
        const start = Date.now();
        for (let i = 0; i < 40; i++) {
            await b.type('x');
            await pause(32);
        }
        const typed = Date.now();
        await b.wait(() => app.snapshot().projection === atStoryEnd(source, 'x'.repeat(40)));
        await ready();
        const typingSettled = Date.now();
        for (let i = 0; i < 40; i++) {
            await b.key('Backspace');
            await pause(32);
        }
        const deleted = Date.now();
        await b.wait(() => app.snapshot().projection === source);
        await ready();
        const settled = Date.now();
        check(
            !(await b.evaluate('document.querySelector("#notice").textContent.includes("Unsent")')),
            'All repeated input was consumed, not dropped into recovery',
        );
        const work = await b.evaluate(
            '({requests:window.__inputWork,adoptions:window.__adoptions})',
        );
        const summarize = (route) => {
            const times = work.requests
                .filter((x) => x.route === route)
                .map((x) => x.end - x.start)
                .sort((a, b) => a - b);
            return {
                count: times.length,
                medianMs: times[Math.floor(times.length / 2)],
                maxMs: times.at(-1),
            };
        };
        console.log(
            JSON.stringify({
                browser: b.version,
                mode,
                fixture: fixtureMode,
                paragraphs,
                sourceBytes: Buffer.byteLength(source),
                usage: app.snapshot().usage,
                characters: 40,
                deletions: 40,
                typingMs: typed - start,
                typingDrainMs: typingSettled - typed,
                deletingMs: deleted - typingSettled,
                deletingDrainMs: settled - deleted,
                command: summarize('command'),
                render: summarize('render'),
                publications: work.adoptions.length,
                exampleFrame: work.adoptions.at(-1),
                exampleCommand: work.requests.find((x) => x.route === 'command'),
                exampleRender: work.requests.find((x) => x.route === 'render'),
            }),
        );
    });
} finally {
    await app.close();
    for (const file of await fs.readdir(fixture)) await fs.unlink(path.join(fixture, file));
    await fs.rmdir(fixture);
}
