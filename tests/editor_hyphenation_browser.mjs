import { commitChoice } from './editor_browser_driver.mjs';
import { installHyphenationTrace, observeHyphenation } from './editor_hyphenation_gesture.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
import path from 'node:path';
import os from 'node:os';
import fs from 'node:fs/promises';
import { launchEditor } from '../tools/editor.mjs';
import { clickExample, withEditorBrowser, check, chooseSplit } from './editor_browser_driver.mjs';
const [
    worker = 'build-editor-typography-native/litryn_editor_worker',
    browser = 'google-chrome',
    editorAssets = process.env.LITRYN_EDITOR_ASSETS || 'build-editor-typography-app',
    inspectionAssets = process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
] = process.argv.slice(2);
const fitAware = process.argv.includes('--fit-aware');
const app = await launchEditor({
    worker,
    editorAssets,
    inspectionAssets,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) =>
        path.join('tests/fonts/tinos', `Tinos-${face}.ttf`),
    ),
});
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await chooseSplit(b);
        const ready = () =>
            b.evaluate(
                `(()=>{const p=document.querySelector("#native-frame")?.contentWindow?.litrynPreview;return p?.isActive()&&p.identity.revision===${JSON.stringify(app.snapshot().revision)}&&document.querySelector("#document-pane").getAttribute("aria-busy")==="false";})()`,
            );
        await b.wait(ready);
        await installHyphenationTrace(b);
        // Failure reporting is observational and cannot replace the first exception.
        const settingFailure = async (stage, error) => {
            try {
                console.error(JSON.stringify(await observeHyphenation(b, app, stage)));
            } catch {
                console.error(JSON.stringify({ stage, observationUnavailable: true }));
            }
            throw error;
        };
        const click = async (selector) => {
            await b.reveal(selector);
            await b.evaluate(
                `(()=>{window.hyphenationGesture.add('before-click',{observation:window.hyphenationGesture.observe(${JSON.stringify(selector)})});})()`,
            );
            await b.clickElement(selector);
        };
        await b.evaluate('window.confirm=()=>true');
        await click('[data-command=examples]');
        await clickExample(b, 'English automatic breaks');
        await b.wait(() => app.snapshot().document === '2' && app.snapshot().preview === 'current');
        await b.wait(ready);
        if (fitAware) {
            await click('[aria-controls=typography-panel]');
            await b.wait(() =>
                b.evaluate('!document.querySelector("#composition-objective").disabled'),
            );
            await b.evaluate('document.querySelector("#composition-objective").value="2"');
            await commitChoice(b, '#composition-objective');
            await b.wait(
                () =>
                    app.snapshot().projection.includes('objective: fit-first') &&
                    app.snapshot().preview === 'current',
            );
            await b.wait(ready);
            await click('#typography-panel [data-command=typography]');
        }
        const originalSteps = app.snapshot().steps;
        const original = app.snapshot().source,
            witness = { ...app.snapshot().usage };
        check(
            witness.candidates === 6 && witness.automaticBreaks === 3,
            'Real compiled pack selects three displayed breaks',
        );
        // Locate an actual INSERTION region, then use native logical word flags on its
        // ORIGINAL neighbors. No source bytes/offsets or browser text measurement enter this selection.
        const word = async (ordinal = 0) => {
            return b.evaluate(
                `(async()=>{const f=document.querySelector('iframe'),w=f.contentWindow,d=(await ${snapshotExpression('w')}),raw=w.litrynFlatPacket(d.native),packet=raw,v=new DataView(packet.buffer,packet.byteOffset,packet.byteLength),n=o=>Number(v.getBigUint64(o,true)),q=o=>Number(v.getBigInt64(o,true))/4294967296,regions=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16,cells=regions+n(96)*104+n(104)*8;let mark,found=0;for(let i=0;i<n(96);i++){const p=regions+i*104;if(n(p+72)===1&&(n(p+80)&2)&&found++===${ordinal}){mark={cluster:n(p+48),page:n(p+32),line:n(p+40),x:(q(p)+q(p+16))/2,y:(q(p+8)+q(p+24))/2,edit:n(p+88)};break;}}if(!mark)throw Error('No generated mark');const c=[];for(let i=0;i<n(120);i++){const p=cells+i*96;c.push({target:n(p),page:n(p+8),line:n(p+16),cluster:n(p+24),start:n(p+32),end:n(p+32)+n(p+40),left:q(p+48),right:q(p+64),y:(q(p+56)+q(p+72))/2,flags:n(p+80)});}const before=c.filter(x=>x.line===mark.line&&x.cluster<mark.cluster).at(-1);if(!before)throw Error('No original left side');const begin=c.filter(x=>x.target===before.target&&x.start<=before.start&&((x.flags>>5)&1)).at(-1),end=c.find(x=>x.target===before.target&&x.end>before.end&&((x.flags>>7)&2));if(!begin||!end)throw Error('No native word boundaries');const point=(page,x,y)=>{const svg=w.document.querySelectorAll('svg.page')[page],p=new w.DOMPoint(x,y).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};};return{begin:point(begin.page,begin.left+(begin.right-begin.left)*.1,begin.y),end:point(end.page,end.left+(end.right-end.left)*.9,end.y),mark:point(mark.page,mark.x,mark.y),edit:mark.edit,nativePoints:{begin,end},matrix:(()=>{const m=w.document.querySelectorAll('svg.page')[begin.page].getScreenCTM();return[m.a,m.b,m.c,m.d,m.e,m.f];})(),logical:[begin.start,end.end],lines:[begin.line,end.line]};})()`,
            );
        };
        let selected = await word();
        check(
            selected.logical[0] === 5 &&
                selected.logical[1] === 16 &&
                selected.lines[0] !== selected.lines[1],
            'Native word boundaries span the observed mark',
        );
        check(selected.edit === 0, 'Generated mark has no mutation target');
        await b.click(selected.mark.x, selected.mark.y);
        check(
            app.snapshot().source === original && app.snapshot().steps === originalSteps,
            'Mark inspection never commits source',
        );
        // Observe the first real cross-line gesture without changing admission or timing.
        await b.evaluate(
            `(()=>{const f=document.querySelector('#native-frame'),w=f.contentWindow;window.hyphenationSelection=[];const record=e=>{if(window.hyphenationSelection.length>=32)return;const r=f.getBoundingClientRect();window.hyphenationSelection.push({type:e.type,pointerId:e.pointerId,trusted:e.isTrusted,inPreview:e.view===w,x:e.clientX,y:e.clientY,buttons:e.buttons,target:e.target?.outerHTML?.slice(0,600),frame:r.toJSON(),svg:w.document.querySelector('svg.page')?.getBoundingClientRect().toJSON(),matrix:(()=>{const m=w.document.querySelector('svg.page').getScreenCTM();return[m.a,m.b,m.c,m.d,m.e,m.f];})(),topHit:document.elementFromPoint(e.clientX+r.x,e.clientY+r.y)?.id,innerHit:w.document.elementFromPoint(e.clientX,e.clientY)?.tagName,preview:w.litrynPreview.observe(),notice:document.querySelector('#notice').textContent});};for(const type of ['pointerdown','pointermove','pointerup','mousedown','mousemove','mouseup']){w.document.addEventListener(type,record,true);document.addEventListener(type,record,true);}})()`,
        );
        console.log(
            JSON.stringify({
                stage: 'initial-word-gesture',
                browser: b.version,
                selected,
                observation: await b.evaluate(
                    `(()=>{const f=document.querySelector('#native-frame'),w=f.contentWindow,r=f.getBoundingClientRect();return{frame:r.toJSON(),svg:w.document.querySelector('svg.page')?.getBoundingClientRect().toJSON(),viewport:[innerWidth,innerHeight],points:${JSON.stringify(selected)},preview:w.litrynPreview.observe(),diagnostics:JSON.parse(document.querySelector('#diagnostics').textContent)};})()`,
                ),
            }),
        );
        await b.drag(selected.begin, selected.end);
        console.log(
            JSON.stringify({
                stage: 'initial-word-delivered',
                selected,
                observation: await b.evaluate(
                    `({events:window.hyphenationSelection,preview:document.querySelector('#native-frame').contentWindow.litrynPreview.observe(),hits:[${JSON.stringify(selected.begin)},${JSON.stringify(selected.end)}].map(p=>document.elementsFromPoint(p.x,p.y).slice(0,5).map(e=>({tag:e.tagName,id:e.id,cls:e.className})))})`,
                ),
            }),
        );
        const delivered = await b.evaluate('window.hyphenationSelection');
        const down = delivered.findIndex(
            (e) => e.type === 'pointerdown' && e.trusted && e.inPreview && e.buttons & 1,
        );
        check(down >= 0, 'Trusted press reaches native iframe');
        const pointer = delivered[down].pointerId,
            move = delivered.findIndex(
                (e, i) =>
                    i > down &&
                    e.type === 'pointermove' &&
                    e.pointerId === pointer &&
                    e.trusted &&
                    e.inPreview &&
                    e.buttons & 1,
            );
        check(move > down, 'Held move follows press inside native iframe');
        check(
            delivered.some(
                (e, i) =>
                    i > move &&
                    e.type === 'pointerup' &&
                    e.pointerId === pointer &&
                    e.trusted &&
                    e.inPreview &&
                    e.buttons === 0,
            ),
            'Same pointer releases inside native iframe after held move',
        );
        try {
            await b.wait(() =>
                b.evaluate(
                    'document.querySelector("#native-frame")?.contentWindow?.litrynPreview?.observe().nativeSelection?.collapsed===false',
                ),
            );
        } catch (error) {
            console.error(
                JSON.stringify({
                    stage: 'initial-word-selection-failed',
                    selected,
                    observation: await b.evaluate(
                        `({events:window.hyphenationSelection,preview:document.querySelector('#native-frame').contentWindow.litrynPreview.observe(),notice:document.querySelector('#notice').textContent,hits:[${JSON.stringify(selected.begin)},${JSON.stringify(selected.end)}].map(p=>document.elementsFromPoint(p.x,p.y).slice(0,6).map(e=>({tag:e.tagName,id:e.id,cls:e.className,rect:e.getBoundingClientRect().toJSON(),pointer:getComputedStyle(e).pointerEvents}))),diagnostics:JSON.parse(document.querySelector('#diagnostics').textContent)})`,
                    ),
                }),
            );
            throw error;
        }
        await b.screenshot(
            `${os.tmpdir()}/litryn-hyphenation-${b.firefox ? 'firefox' : 'chrome'}${fitAware ? '-v2' : ''}-selection.png`,
        );
        await b.type('X');
        await b.wait(
            () =>
                app.snapshot().projection.includes('Some X') &&
                app.snapshot().preview === 'current',
        );
        const replaced = app.snapshot().source;
        check(
            Buffer.from(replaced, 'base64').toString() ===
                Buffer.from(original, 'base64').toString().replace('Some hyphenation', 'Some X'),
            'Cross-break replacement changes the authored word exactly once',
        );
        await click('[data-command=undo]');
        await b.wait(
            () => app.snapshot().source === original && app.snapshot().preview === 'current',
        );
        await click('[data-command=redo]');
        await b.wait(
            () => app.snapshot().source === replaced && app.snapshot().preview === 'current',
        );
        await click('[data-command=undo]');
        await b.wait(
            () => app.snapshot().source === original && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        selected = await word();
        await b.drag(selected.begin, selected.end);
        await b.key('Backspace');
        await b.wait(
            () => app.snapshot().source !== original && app.snapshot().preview === 'current',
        );
        check(
            Buffer.from(app.snapshot().source, 'base64').toString() ===
                Buffer.from(original, 'base64')
                    .toString()
                    .replace('Some hyphenation', 'Some\\space{}'),
            'Cross-break deletion contains no generated bytes',
        );
        await click('[data-command=undo]');
        await b.wait(
            () => app.snapshot().source === original && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        for (const side of ['begin', 'end']) {
            selected = await word();
            await b.click(selected[side].x, selected[side].y);
            await b.type('Z');
            await b.wait(
                () => app.snapshot().source !== original && app.snapshot().preview === 'current',
            );
            check(
                Buffer.from(app.snapshot().source, 'base64').toString() ===
                    Buffer.from(original, 'base64')
                        .toString()
                        .replace(
                            'Some hyphenation',
                            side === 'begin' ? 'Some Zhyphenation' : 'Some hyphenationZ',
                        ),
                'Original word part remains editable',
            );
            await undoForward();
        }
        selected = await word();
        await b.drag(selected.begin, selected.end);
        await b.wait(() => b.evaluate('!document.querySelector("[data-command=bold]").disabled'));
        await click('[data-command=bold]');
        await b.wait(
            () => app.snapshot().source !== original && app.snapshot().preview === 'current',
        );
        check(
            Buffer.from(app.snapshot().source, 'base64').toString() ===
                Buffer.from(original, 'base64')
                    .toString()
                    .replace('Some hyphenation', 'Some \\strong{hyphenation}'),
            'Formatting across the displayed break wraps the logical word once',
        );
        await undoForward();
        selected = await word();
        await b.drag(selected.begin, selected.end);
        await b.key('Enter');
        await b.wait(
            () => app.snapshot().source !== original && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        const split = app.snapshot().source;
        check(
            Buffer.from(split, 'base64').toString() ===
                Buffer.from(original, 'base64')
                    .toString()
                    .replace('Some hyphenation', 'Some\\space{}\n\n\\blankline{}'),
            'Selected Enter removes the logical word and creates a real blank Paragraph',
        );
        await b.type('Q');
        await b.wait(() => app.snapshot().source !== split && app.snapshot().preview === 'current');
        check(
            Buffer.from(app.snapshot().source, 'base64').toString() ===
                Buffer.from(original, 'base64')
                    .toString()
                    .replace('Some hyphenation', 'Some\\space{}\n\nQ'),
            'Typing continues at the proved post-break marker',
        );
        await click('[data-command=undo]');
        await b.wait(() => app.snapshot().source === split && app.snapshot().preview === 'current');
        await undoForward();
        selected = await word(2);
        check(selected.edit === 0, 'Forwarded display mark has no mutation target');
        await b.drag(selected.begin, selected.end);
        await b.type('X');
        await b.wait(
            () => app.snapshot().source !== original && app.snapshot().preview === 'current',
        );
        if (
            Buffer.from(app.snapshot().source, 'base64').toString() !==
            Buffer.from(original, 'base64')
                .toString()
                .replace('\\identity{Some hyphenation}', '\\identity{Some X}')
        )
            console.error(
                JSON.stringify({
                    stage: 'forward-cross-break',
                    source: app.snapshot().projection,
                    view: await b.evaluate(
                        `({notice:document.querySelector('#notice').textContent,diagnostics:document.querySelector('#diagnostics').textContent.slice(0,12000)})`,
                    ),
                }),
            );
        check(
            Buffer.from(app.snapshot().source, 'base64').toString() ===
                Buffer.from(original, 'base64')
                    .toString()
                    .replace('\\identity{Some hyphenation}', '\\identity{Some X}'),
            'Unique forward cross-break replacement edits only its supplied Content',
        );
        await b.evaluate('window.hyphenationGesture.enabled=true');
        console.log(JSON.stringify(await observeHyphenation(b, app, 'before-final-undo')));
        await undoForward();
        console.log(JSON.stringify(await observeHyphenation(b, app, 'after-final-undo')));
        async function undoForward() {
            await click('[data-command=undo]');
            await b.wait(
                () => app.snapshot().source === original && app.snapshot().preview === 'current',
            );
            await b.wait(ready);
        }
        await click('[aria-controls=typography-panel]');
        // Select only once the panel shows native values for the current revision,
        // no query is in flight and the controls are enabled.
        await b.wait(() =>
            b.evaluate(
                `(()=>{const q=JSON.parse(document.querySelector("#diagnostics").textContent).queue;return document.querySelector("#typography-panel").dataset.revision===${JSON.stringify(`${app.snapshot().document}:${app.snapshot().revision}`)}&&!q.querying&&!q.busy&&!document.querySelector("#composition-hyphenation").disabled;})()`,
            ),
        );
        const beforeAuto = app.snapshot();
        await b.evaluate(
            '(()=>{document.querySelector("#composition-hyphenation").value="0";window.hyphenationGesture.add("value-selected",{observation:window.hyphenationGesture.observe()});})()',
        );
        await commitChoice(b, '#composition-hyphenation');
        // A submission from values read for an earlier revision is refused visibly
        // and the native values are refreshed (pinned by the settings readiness
        // journey). Record that refusal, then apply once more as a person would.
        const stale = 'Settings changed while input was pending';
        await b.wait(async () =>
            app.snapshot().projection.includes('hyphenate: false')
                ? true
                : b.evaluate(
                      `document.querySelector('#setting-error-hyphenate').textContent.includes(${JSON.stringify(stale)})`,
                  ),
        );
        if (!app.snapshot().projection.includes('hyphenate: false')) {
            console.log(JSON.stringify(await observeHyphenation(b, app, 'auto-off-stale-refused')));
            await b.wait(() =>
                b.evaluate(
                    '(()=>{const q=JSON.parse(document.querySelector("#diagnostics").textContent).queue;return !q.querying&&!q.busy&&!document.querySelector("#composition-hyphenation").disabled;})()',
                ),
            );
            await b.evaluate(
                '(()=>{window.hyphenationGesture.events=[];document.querySelector("#composition-hyphenation").value="0";window.hyphenationGesture.add("value-selected",{observation:window.hyphenationGesture.observe()});})()',
            );
            await commitChoice(b, '#composition-hyphenation');
        }
        try {
            await b.wait(
                () =>
                    app.snapshot().projection.includes('hyphenate: false') &&
                    app.snapshot().preview === 'current',
            );
        } catch (error) {
            await settingFailure('auto-off-after-undo', error);
        }
        check(app.snapshot().usage.automaticBreaks === 0, 'Auto off removes displayed marks');
        await b.wait(ready);
        const afterAuto = app.snapshot(),
            gesture = await observeHyphenation(b, app, 'auto-off-completed');
        const submissions = gesture.events.filter(
            (e) => e.event === 'input' && e.type === 'submit' && e.form?.field === 'hyphenate',
        );
        const requests = gesture.events.filter(
            (e) =>
                e.event === 'request' &&
                e.route === 'command' &&
                e.identity.kind === 'composition' &&
                e.identity.field === 'hyphenate',
        );
        check(
            submissions.length === 1 &&
                submissions[0].trusted &&
                submissions[0].observation.value === '0',
            'One trusted Auto Off form submission carries the selected value',
        );
        for (const type of ['keydown', 'change'])
            check(
                gesture.events.some(
                    (e) =>
                        e.event === 'input' &&
                        e.type === type &&
                        e.target?.field === 'hyphenate' &&
                        e.trusted &&
                        e.observation.targetHit,
                ),
                'Real ' + type + ' reaches the current Auto form',
            );
        check(
            requests.length === 1 &&
                requests[0].identity.value === 0 &&
                requests[0].identity.document === beforeAuto.document &&
                requests[0].identity.revision === beforeAuto.revision,
            'Auto Off dispatches exactly one current settings intention',
        );
        const receipt = gesture.events.find(
            (e) =>
                e.event === 'receipt' &&
                e.route === 'command' &&
                e.request.sequence === requests[0].identity.sequence,
        );
        check(
            receipt?.identity.sequence === requests[0].identity.sequence &&
                receipt.identity.revision === afterAuto.revision &&
                receipt.status === 0,
            'Native receipt acknowledges the same settings command',
        );
        check(
            afterAuto.source ===
                Buffer.from(
                    Buffer.from(beforeAuto.source, 'base64')
                        .toString()
                        .replace('hyphenate: true', 'hyphenate: false'),
                ).toString('base64') &&
                afterAuto.cursor === beforeAuto.cursor + 1 &&
                BigInt(afterAuto.revision) === BigInt(beforeAuto.revision) + 1n,
            'Auto Off changes only its source value in one journal transaction',
        );
        check(
            gesture.source.modelMatches,
            'CodeMirror matches acknowledged native source after Auto Off',
        );
        console.log(JSON.stringify(gesture));
        await click('[data-command=undo]');
        await b.wait(
            () => app.snapshot().source === original && app.snapshot().preview === 'current',
        );
        await b.wait(() =>
            b.evaluate(
                'document.querySelector("#composition-hyphenation").value==="1"&&!document.querySelector("#composition-language").disabled',
            ),
        );
        await click('#composition-language');
        await b.key('a', ['Control']);
        await b.type('en-gb');
        await click('[data-setting="language"] button');
        try {
            await b.wait(
                () =>
                    app.snapshot().projection.includes('language: "en-gb"') &&
                    app.snapshot().preview === 'current',
            );
        } catch (error) {
            await settingFailure('language-after-undo', error);
        }
        check(
            app.snapshot().usage.automaticBreaks === 0 &&
                app.snapshot().usage.unavailableLanguages === 3,
            'Unavailable en-gb is retained with no English substitution',
        );
        await b.screenshot(
            `${os.tmpdir()}/litryn-hyphenation-${b.firefox ? 'firefox' : 'chrome'}${fitAware ? '-v2' : ''}-language.png`,
        );
        await click('[data-command=undo]');
        await b.wait(
            () => app.snapshot().source === original && app.snapshot().preview === 'current',
        );
        await b.wait(ready);
        await click('#typography-panel [data-command=typography]');
        await click(
            (await b.evaluate('document.querySelector("#download-button").hidden'))
                ? '#save-button'
                : '#download-button',
        );
        let file;
        await b.wait(async () => {
            file = (await fs.readdir(b.downloadDir)).find((n) => n.endsWith('.litryn'));
            return (
                !!file &&
                !(await fs.readdir(b.downloadDir)).some((n) => n.endsWith('.part')) &&
                (await fs.stat(path.join(b.downloadDir, file))).size ===
                    Buffer.from(original, 'base64').length
            );
        });
        file = path.join(b.downloadDir, file);
        check(
            (await fs.readFile(file)).toString('base64') === original,
            'Exact source export excludes generated marks',
        );
        await b.wait(
            () =>
                app.snapshot().exported &&
                b.evaluate('!document.querySelector("[data-command=open]").disabled'),
        );
        await b.files('#open-file', [file]);
        await b.wait(() => app.snapshot().document === '3');
        check(
            app.snapshot().source === original && !app.snapshot().trusted,
            'Normal reopen retains exact source',
        );
        if (!app.snapshot().authorized) await click('[data-command=trust]');
        await b.wait(() => app.snapshot().preview === 'current');
        await b.wait(ready);
        check(
            app.snapshot().usage.automaticBreaks === 3,
            'Reopened source selects equivalent breaks',
        );
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                policy: fitAware ? 2 : 1,
                witness,
                markReadonly: true,
                replaceAcrossBreak: true,
                originalPartsEditable: true,
                formatAcrossBreak: true,
                selectedEnter: true,
                forwardAcrossBreak: true,
                deleteAcrossBreak: true,
                undoRedo: true,
                autoOff: true,
                unavailableLanguage: true,
                exactDownloadReopen: true,
                screenshots: 2,
                osIme: 'UNRUN',
            }),
        );
    });
} finally {
    await app.close();
}
