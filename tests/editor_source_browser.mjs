import { headingJourney } from './editor_heading_journey.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import {
    withEditorBrowser,
    check,
    openSourcePane,
    awaitPublication,
    found,
    shownParagraphs,
} from './editor_browser_driver.mjs';
import { storySource, caretAtOffset } from './story_fixture.mjs';
import { hook, hookKey, jsHook } from './editor_hooks.mjs';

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
        // The document opens with its caret and the keyboard on the page, which keeps them when
        // Source opens.
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection`,
            ),
        );
        await openSourcePane(b);
        const clicks = [];
        const click = async (selector) => {
            await b.reveal(selector);
            clicks.push({
                selector,
                cursor: app.snapshot().cursor,
                revision: app.snapshot().revision,
                disabled: await b.evaluate(
                    `!!document.querySelector(${JSON.stringify(selector)}).disabled`,
                ),
            });
            if (clicks.length > 16) clicks.shift();
            await b.clickElement(selector);
        };
        const starter = app.snapshot().projection;
        check(starter === storySource('', ''), 'New holds an empty paginate and no marker');
        // F6 takes the keyboard to Source, and F6 again back to the page, where Z is typed.
        await b.key('F6');
        await b.wait(() => b.evaluate('document.activeElement?.classList.contains("cm-content")'));
        await b.key('F6');
        await b.type('Z');
        await b.wait(
            () =>
                app.snapshot().projection === storySource('', 'Z') &&
                app.snapshot().preview === 'current',
        );
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('menu-bar.undo')}).disabled`),
        );
        await click(hook('edit.undo'));
        await b.wait(() => app.snapshot().cursor === 0 && app.snapshot().preview === 'current');
        await click('.cm-content');
        await b.key('a', ['Control']);
        const inStory = (text) => storySource('', text);
        await b.type(inStory('Hello world.'));
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello world.') &&
                app.snapshot().preview === 'current',
        );
        await awaitPublication(b);
        check(
            await b.evaluate(
                `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow,p=w.litrynPreview,layers=w.document.querySelectorAll("#document svg.page foreignObject[data-glyphs] canvas"),first=p&&w.litrynPreviewInstallation.diagnostic(p.publication,0,0);return layers.length>0&&!!first&&/^g[0-9]+$/.test(first.outline)&&first.fields.length===15;})()`,
            ),
            'right pane paints actual native outlines',
        );
        const steps = app.snapshot().cursor;
        for (let i = steps; i > 0; i--) {
            // Undo is disabled while the previous step's publication is composed.
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${jsHook('menu-bar.undo')}).disabled`),
            );
            await click(hook('edit.undo'));
            // Intermediate sources need not compose.
            await b.wait(() => app.snapshot().cursor === i - 1);
        }
        await b.wait(() => app.snapshot().preview === 'current');
        check(app.snapshot().projection === starter, 'Undo restores the exact starter');
        try {
            for (let i = 0; i < steps; i++) {
                await b.wait(() =>
                    b.evaluate(`!document.querySelector(${jsHook('menu-bar.redo')}).disabled`),
                );
                await click(hook('edit.redo'));
                await b.wait(() => app.snapshot().cursor === i + 1);
            }
            await b.wait(() => app.snapshot().preview === 'current');
        } catch (error) {
            const s = app.snapshot();
            console.error(
                JSON.stringify({
                    phase: 'source-redo',
                    document: s.document,
                    revision: s.revision,
                    cursor: s.cursor,
                    preview: s.preview,
                    clicks,
                    // Not a wait for the current page: what the page showed, reported.
                    ui: await b.evaluate(
                        `({busy:document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy'),diagnostics:document.querySelector('#diagnostic-data')?.textContent.slice(0,8000),identity:document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.identity,active:document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.isActive()})`,
                    ),
                }),
            );
            await b.screenshot(
                `/tmp/litryn-source-redo-failure-${b.firefox ? 'firefox' : 'chrome'}.png`,
            );
            throw error;
        }
        check(
            app.snapshot().projection === inStory('Hello world.'),
            'Redo restores exact typed source',
        );
        // A word typed over a selected word, key by key in Firefox, at once in Chrome: every key
        // lands, in order, and the word is one Undo step however its keys reach the session
        // (EDITOR_APP "Typing and Undo"): one Undo restores the word typed over.
        const typedFrom = app.snapshot().cursor;
        await caretAtOffset(b, inStory('Hello world.').indexOf('world'));
        for (let i = 0; i < 'world'.length; ++i) await b.key('ArrowRight', ['Shift']);
        await b.type('there');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('Hello there.') &&
                app.snapshot().preview === 'current',
        );
        check(
            app.snapshot().cursor === typedFrom + 1,
            `the typed word is one Undo step (${app.snapshot().cursor - typedFrom})`,
        );
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('menu-bar.undo')}).disabled`),
        );
        await click(hook('edit.undo'));
        await b.wait(
            () => app.snapshot().cursor === typedFrom && app.snapshot().preview === 'current',
        );
        check(
            app.snapshot().projection === inStory('Hello world.'),
            'Undo restores the word typed over',
        );
        // The first problem's mark on the page: its middle and its colour, or null with none.
        const mark = `(()=>{const f=document.querySelector(${jsHook('preview.frame')});const r=f.contentDocument.querySelector('svg.page g[data-problems] rect.native-problem');if(!r)return null;const o=f.getBoundingClientRect(),q=r.getBoundingClientRect();return{x:o.x+q.x+q.width/2,y:o.y+q.y+q.height/2,stroke:getComputedStyle(r).stroke};})()`;
        // A command half-written in the middle of a paragraph stands in as it is typed: every
        // revision publishes, the finished call to no command is marked where it is (2005), and
        // deleting it removes the mark (LANGUAGE "Problems and their stand-ins").
        {
            const typed = '\\nosuch ',
                broken = inStory('Hello \\nosuch world.'),
                at = broken.indexOf('\\nosuch');
            await caretAtOffset(b, inStory('Hello world.').indexOf('world'));
            await b.type(typed);
            await b.wait(
                () =>
                    app.snapshot().projection === broken &&
                    app.snapshot().preview === 'current' &&
                    app
                        .snapshot()
                        .problems.some((problem) => problem.code === 2005 && problem.from === at),
            );
            // The page marks it in the problem colour, over the page (never in output), once
            // typing rests at the latest; its mark offers the problem and its fixes.
            await b.wait(async () => !!(await b.evaluate(mark)));
            const placed = await b.evaluate(mark);
            check(
                placed.stroke === 'rgb(209, 26, 42)',
                `the mark is in the problem colour (${placed.stroke})`,
            );
            await b.click(placed.x, placed.y);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const p=document.querySelector(${jsHook('problem.popover')});return !p.hidden&&p.textContent.includes('No command has this name')&&!!p.querySelector(${jsHook('problem.fix')});})()`,
                ),
            );
            await b.evaluate(
                `document.querySelector(${jsHook('problem.popover')}).querySelector(${jsHook('problem.fix')}).click()`,
            );
            await b.wait(
                () =>
                    app.snapshot().projection === inStory('Hello  world.') &&
                    app.snapshot().preview === 'current' &&
                    !app.snapshot().problems.length,
            );
            await b.wait(async () => !(await b.evaluate(mark)));
            // One Undo takes the fix back, and the mark returns; Undo again clears the typing.
            await click(hook('edit.undo'));
            await b.wait(
                () =>
                    app.snapshot().projection === broken &&
                    app.snapshot().preview === 'current' &&
                    app.snapshot().problems.some((problem) => problem.code === 2005),
            );
            await b.wait(async () => !!(await b.evaluate(mark)));
            await caretAtOffset(b, broken.indexOf('world'));
            for (let i = 0; i < typed.length; ++i) await b.key('ArrowLeft', ['Shift']);
            await b.key('Backspace');
            await b.wait(
                () =>
                    app.snapshot().projection === inStory('Hello world.') &&
                    app.snapshot().preview === 'current' &&
                    !app.snapshot().problems.length,
            );
        }
        // Braces that open no command's body stand in as they are typed, with the text behind them
        // while they are open, and alone once closed (22): every revision publishes.
        {
            const at = inStory('Hello world.').indexOf('world');
            await caretAtOffset(b, at);
            for (const [typed, text] of [
                ['{', 'Hello {world.'],
                ['}', 'Hello {}world.'],
            ]) {
                await b.type(typed);
                await b.wait(
                    () =>
                        app.snapshot().projection === inStory(text) &&
                        app.snapshot().preview === 'current' &&
                        app
                            .snapshot()
                            .problems.some((problem) => problem.code === 22 && problem.from === at),
                );
                await b.wait(async () => !!(await b.evaluate(mark)));
            }
            check(app.snapshot().problems.length === 1, 'closed braces are the one problem');
            for (let i = 0; i < 2; ++i) await b.key('Backspace');
            await b.wait(
                () =>
                    app.snapshot().projection === inStory('Hello world.') &&
                    app.snapshot().preview === 'current' &&
                    !app.snapshot().problems.length,
            );
        }
        // A reference asking for the number of an unnumbered heading is a problem (2006) listed
        // in Problems, whose fixes number the heading or show its title instead, each one Undo
        // step.
        {
            const asked = inStory('\\heading(h, level: 1){Harbour}\n\nSee \\ref(h).'),
                numbered = inStory(
                    '\\heading(h, level: 1, numbering: arabic){Harbour}\n\nSee \\ref(h).',
                ),
                titled = inStory('\\heading(h, level: 1){Harbour}\n\nSee \\ref(h, show: title).');
            const replace = (text) =>
                b.evaluate(
                    `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({changes:{from:0,to:v.state.doc.length,insert:${JSON.stringify(text)}},userEvent:'input.paste'});})()`,
                );
            const fix = async (key) => {
                const offered = jsHook('problems.list', ` ${hookKey('problem.fix', key)}`);
                await b.wait(() => b.evaluate(`!!document.querySelector(${offered})`));
                await b.evaluate(`document.querySelector(${offered}).click()`);
            };
            await replace(asked);
            await b.wait(
                () =>
                    app.snapshot().projection === asked &&
                    app.snapshot().preview === 'current' &&
                    app.snapshot().problems.some((problem) => problem.code === 2006),
            );
            await click(hook('problems.toggle'));
            for (const [key, fixed] of [
                ['number-one', numbered],
                ['show-title', titled],
            ]) {
                await fix(key);
                await b.wait(
                    () =>
                        app.snapshot().projection === fixed &&
                        app.snapshot().preview === 'current' &&
                        !app.snapshot().problems.length,
                );
                await click(hook('edit.undo'));
                await b.wait(
                    () =>
                        app.snapshot().projection === asked &&
                        app.snapshot().problems.some((problem) => problem.code === 2006),
                );
            }
            await click(hook('edit.undo'));
            await b.wait(
                () =>
                    app.snapshot().projection === inStory('Hello world.') &&
                    app.snapshot().preview === 'current' &&
                    !app.snapshot().problems.length,
            );
        }
        // A call to no command offers a close command the document declares: what mends it is
        // asked of the session once it is idle after the Source edit, whose render rides in the
        // same exchange. Of two such calls the mark of the first on the page offers it alone.
        {
            const declaring = '\\command(shout, takes: inline){ return body }\n';
            const called = declaring + inStory('Say \\shuot{this} and \\nosuch{that}.');
            await b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({changes:{from:0,to:v.state.doc.length,insert:${JSON.stringify(called)}},userEvent:'input.paste'});})()`,
            );
            await b.wait(
                () =>
                    app.snapshot().projection === called &&
                    app.snapshot().preview === 'current' &&
                    app.snapshot().problems.filter((p) => p.code === 2005).length === 2,
            );
            const offer = `[...document.querySelectorAll(${jsHook('problems.list', ` ${hookKey('problem.fix', 'rename')}`)})].find((e)=>e.textContent==='Use \\\\shout')`;
            await b.wait(() => b.evaluate(`!!${offer}`));
            await b.wait(async () => !!(await b.evaluate(mark)));
            const placed = await b.evaluate(mark);
            await b.click(placed.x, placed.y);
            const popover = `document.querySelector(${jsHook('problem.popover')})`;
            await b.wait(() =>
                b.evaluate(`!${popover}.hidden&&${popover}.textContent.includes('Use \\\\shout')`),
            );
            const marked = await b.evaluate(
                `${popover}.querySelectorAll(${jsHook('problem.item')}).length`,
            );
            check(marked === 1, `a mark offers its own problem (${marked})`);
            await b.key('Escape');
            await b.evaluate(`${offer}.click()`);
            await b.wait(
                () =>
                    app.snapshot().projection ===
                        declaring + inStory('Say \\shout{this} and \\nosuch{that}.') &&
                    app.snapshot().preview === 'current' &&
                    app.snapshot().problems.filter((p) => p.code === 2005).length === 1,
            );
            await click(hook('edit.undo'));
            await b.wait(() => app.snapshot().projection === called);
            await click(hook('edit.undo'));
            await b.wait(
                () =>
                    app.snapshot().projection === inStory('Hello world.') &&
                    app.snapshot().preview === 'current' &&
                    !app.snapshot().problems.length,
            );
        }
        // A reference to no target is a problem (2001) that stands as `?` on the page, and the
        // rest of its paragraph is set; Undo returns the clean document.
        {
            const missing = inStory('See \\ref(gone) here.');
            await b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({changes:{from:0,to:v.state.doc.length,insert:${JSON.stringify(missing)}},userEvent:'input.paste'});})()`,
            );
            await b.wait(
                () =>
                    app.snapshot().projection === missing &&
                    app.snapshot().preview === 'current' &&
                    app
                        .snapshot()
                        .problems.some(
                            (p) => p.code === 2001 && p.from === missing.indexOf('\\ref(gone)'),
                        ),
            );
            await b.wait(async () =>
                (await shownParagraphs(b))?.some((p) => p.includes('See ? here.')),
            );
            await click(hook('edit.undo'));
            await b.wait(
                () =>
                    app.snapshot().projection === inStory('Hello world.') &&
                    app.snapshot().preview === 'current' &&
                    !app.snapshot().problems.length,
            );
        }
        // An object left out of its page (3014: an ellipse with no height) is boxed on that page
        // at the point its x and y give, and its box offers the problem with Show in Source.
        {
            const added = `${inStory('Hello world.')}\\page(width: 4in, height: 3in){\\ellipse(x: 1in, y: 1in, width: 2in, fill: black)}\n`;
            await b.evaluate(
                `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({changes:{from:0,to:v.state.doc.length,insert:${JSON.stringify(added)}},userEvent:'input.paste'});})()`,
            );
            await b.wait(
                () =>
                    app.snapshot().projection === added &&
                    app.snapshot().preview === 'current' &&
                    app.snapshot().problems.some((p) => p.code === 3014 && p.mark?.page === 1),
            );
            const box = `(()=>{const f=document.querySelector(${jsHook('preview.frame')});const r=f.contentDocument.querySelector('svg.page g[data-problems] rect.native-problem[data-problem-box]');if(!r)return null;const o=f.getBoundingClientRect(),q=r.getBoundingClientRect();return{x:o.x+q.x+q.width/2,y:o.y+q.y+q.height/2,stroke:getComputedStyle(r).stroke,page:[...f.contentDocument.querySelectorAll('svg.page')].indexOf(r.closest('svg.page'))};})()`;
            await b.wait(async () => !!(await b.evaluate(box)));
            const boxed = await b.evaluate(box);
            check(
                boxed.page === 1 && boxed.stroke === 'rgb(209, 26, 42)',
                `the left-out ellipse is boxed on its page (${JSON.stringify(boxed)})`,
            );
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('svg.page')[1].scrollIntoView({block:'center'})`,
            );
            const shown = await b.evaluate(box);
            await b.click(shown.x, shown.y);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const p=document.querySelector(${jsHook('problem.popover')});return !p.hidden&&p.textContent.includes('ellipse')&&!!p.querySelector(${jsHook('problem.show')});})()`,
                ),
            );
            // Show in Source closes the offer and selects the problem's bytes.
            const listed = app.snapshot().problems.find((p) => p.code === 3014);
            await b.evaluate(
                `document.querySelector(${jsHook('problem.popover')}).querySelector(${jsHook('problem.show')}).click()`,
            );
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const p=document.querySelector(${jsHook('problem.popover')}),s=document.querySelector('.cm-content').cmTile.root.view.state.selection.main;return p.hidden&&s.from===${listed.from}&&s.to===${listed.to};})()`,
                ),
            );
            await click(hook('edit.undo'));
            await b.wait(
                () =>
                    app.snapshot().projection === inStory('Hello world.') &&
                    app.snapshot().preview === 'current' &&
                    !app.snapshot().problems.length,
            );
            await b.wait(async () => !(await b.evaluate(box)));
            await b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('svg.page').scrollIntoView({block:'start'})`,
            );
        }
        // A length typed in Source stands in at every key (LANGUAGE "Problems and their
        // stand-ins"): `2`, a length without its unit (3331), and `2i`, a unit no value has
        // (3332), leave the rectangle out, the story current beside it; `2in` draws it.
        {
            const clean = inStory('Hello world.');
            const head = `${clean}\\page(width: 4in, height: 3in){\\rectangle(x: 1in, y: 1in, width: 2in, height: `;
            const tail = ', fill: black)}\n';
            const view = `document.querySelector('.cm-content').cmTile.root.view`;
            await b.evaluate(
                `(()=>{const v=${view};v.dispatch({changes:{from:0,to:v.state.doc.length,insert:${JSON.stringify(head + tail)}},userEvent:'input.paste'});})()`,
            );
            await b.wait(
                () =>
                    app.snapshot().projection === head + tail &&
                    app.snapshot().preview === 'current',
            );
            let written = '';
            for (const [key, code] of [
                ['2', 3331],
                ['i', 3332],
                ['n', null],
            ]) {
                await b.evaluate(
                    `(()=>{const v=${view};v.dispatch({changes:{from:${head.length + written.length},insert:${JSON.stringify(key)}},userEvent:'input.type'});})()`,
                );
                written += key;
                const expected = head + written + tail;
                await b.wait(
                    () =>
                        app.snapshot().projection === expected &&
                        app.snapshot().preview === 'current' &&
                        (code === null
                            ? !app.snapshot().problems.length
                            : app.snapshot().problems.length === 1 &&
                              app.snapshot().problems[0].code === code &&
                              app.snapshot().problems[0].from === head.length),
                );
                check(
                    (await found(b, () => shownParagraphs(b))).some((p) =>
                        p.includes('Hello world.'),
                    ),
                    `the story is set beside the rectangle at ${written}`,
                );
            }
            // Undo, step by step, returns the clean document.
            for (let steps = 0; app.snapshot().projection !== clean; ++steps) {
                check(steps < 4, 'Undo returns the clean document within four steps');
                const before = app.snapshot().projection;
                await click(hook('edit.undo'));
                await b.wait(
                    () =>
                        app.snapshot().projection !== before &&
                        app.snapshot().preview === 'current',
                );
            }
            await b.wait(() => !app.snapshot().problems.length);
        }
        await awaitPublication(b);
        const storyPoint = await b.evaluate(
            `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),at=136+n(64)*64+(n(128)?n(72)*56:0)+n(96)*104+n(104)*8;if(!n(120))throw Error('No direct story cells');const x=Number(v.getBigInt64(at+48,true))/4294967296+(Number(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true))/4294967296)*0.2,y=Number(v.getBigInt64(at+56,true)+v.getBigInt64(at+72,true))/8589934592,svg=w.document.querySelector('svg.page'),p=new w.DOMPoint(x,y).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};})()`,
        );
        await b.click(storyPoint.x, storyPoint.y);
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection`,
            ),
        );
        await b.evaluate(
            `(()=>{const w=document.querySelector(${jsHook('preview.frame')}).contentWindow;w.__events=[];for(const t of ['focus','keydown','beforeinput','input'])w.addEventListener(t,e=>w.__events.push({t,trusted:e.isTrusted,type:e.inputType,data:e.data,key:e.key,cancelable:e.cancelable,composing:e.isComposing,hasFocus:w.document.hasFocus(),focus:w.document.activeElement?.outerHTML.slice(0,120)}),true);})()`,
        );
        await b.type('X');
        try {
            await b.wait(
                () =>
                    app.snapshot().projection === inStory('XHello world.') &&
                    app.snapshot().preview === 'current',
            );
        } catch (e) {
            console.error(
                JSON.stringify({
                    snapshot: app.snapshot(),
                    browser: await b.evaluate(
                        `({events:document.querySelector(${jsHook('preview.frame')}).contentWindow.__events,status:document.querySelector('footer')?.textContent,observe:document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe()})`,
                    ),
                }),
            );
            throw e;
        }
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview?.observe().nativeSelection`,
            ),
        );
        await b.type('Y');
        await b.wait(
            () =>
                app.snapshot().projection === inStory('XYHello world.') &&
                app.snapshot().preview === 'current',
        );
        await b.screenshot(`/tmp/litryn-editor-source-${b.firefox ? 'firefox' : 'chrome'}.png`);
        await headingJourney(
            b,
            async () => app.snapshot(),
            click,
            // Ready: the frame holds the host's current publication, not merely an active one.
            async () => {
                await b.wait(async () => {
                    const { preview, revision, artifact } = app.snapshot();
                    return (
                        preview === 'current' &&
                        (await b.evaluate(
                            `(()=>{const p=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview;return !!p?.isActive()&&p.identity.revision===${JSON.stringify(revision)}&&p.identity.publication===${JSON.stringify(artifact?.publication ?? null)};})()`,
                        ))
                    );
                });
            },
        );
        check(!b.errors.length, JSON.stringify(b.errors));
        console.log(
            JSON.stringify({
                browser: b.version,
                source: app.snapshot().projection,
                revision: app.snapshot().revision,
                history: app.snapshot().steps,
                sourceUndoRedo: true,
                nativeOutlines: true,
            }),
        );
    });
} finally {
    await app.close();
}
