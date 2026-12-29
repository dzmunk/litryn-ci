// Maths in the running editor, through visible UI and real input only (LANGUAGE §12). A story
// typed in Source gets inline maths from Insert → Inline Maths…, which asks for the formula; on the
// page it is one object: Backspace just after it and Delete just before it remove the whole
// construct, in one Undo step. Insert → Equation… on an empty line writes \equation{…}, set on
// lines of its own, and its notation is changed in Source. A name maths does not have is
// a problem at its letters (3150) while the maths stands in as its bytes and the page stays
// current; Problems offers a close maths name, `\sqrt` for `\sqr`. The PDF exported from Export
// reads each maths as its TeX: a Formula element with the notation as /Alt, and pdftotext (where
// it is installed) copies `x^2`, never U+FFFC. Type › Edit Style › Maths font names the face
// maths is set in: Tinos has no MATH table, a problem at the maths (3154); STIX Two Math, the
// release's face, sets it. Inline maths longer than a line breaks after a relation or a binary
// operator and stays one object: one cell, no stop inside, Backspace after it and Delete before it
// (from the line it starts on) remove it whole.
// Every step checks the exact source bytes.
// A broken formula's pieces on its earlier lines take clicks (before or after it) and a
// selection's highlight. In a justified paragraph inline maths' medium and thick spaces take their
// share of the line, as TeX's do.
// argv: worker, browser.
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { launchEditor } from '../tools/editor.mjs';
import { snapshotExpression } from './editor_snapshot_expression.mjs';
import {
    answerAsks,
    withEditorBrowser,
    check,
    closeEditStyle,
    openEditStyle,
    openSourcePane,
    setStyleField,
    sourceTextPoint,
    pdfCheck,
    awaitPublication,
} from './editor_browser_driver.mjs';
import { storySource } from './story_fixture.mjs';
import { hook, hookKey, jsHook } from './editor_hooks.mjs';
import { pdfText } from './pdf_streams.mjs';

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
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 900);
        await b.navigate(app.url);
        await b.wait(() => b.evaluate('!!document.querySelector(".cm-content")'));
        await openSourcePane(b);
        // A control is pressed once it can be: Export's controls wait for the pages' reading.
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `!document.querySelector(${JSON.stringify(selector)}).matches(':disabled')`,
                ),
            );
            await b.clickElement(selector);
        };
        const current = async () => {
            await b.wait(() => app.snapshot().preview === 'current');
            await awaitPublication(b);
        };
        const until = async (expected) => {
            try {
                await b.wait(() => app.snapshot().projection === expected);
            } catch (error) {
                throw Error(
                    `${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(app.snapshot().projection)}`,
                );
            }
            await current();
        };
        // The caret in Source `from` characters into the story's first line.
        const caretInSource = async (from) => {
            await click('.cm-content');
            await b.key('Home', ['Control']);
            await b.key('ArrowDown');
            for (let i = 0; i < from; i++) await b.key('ArrowRight');
        };
        const menu = async (command) => {
            await click(hook('menu.edit'));
            await click({ math: hook('menu.math'), equation: hook('menu.equation') }[command]);
        };
        // The preview scrolled sideways, when a page is wider than its pane, until screen x `x`
        // stands well inside the preview frame `f`.
        const reveal = `(f,x)=>{const d=f.contentDocument,up=(s)=>{while(s&&s.scrollWidth<=s.clientWidth+1)s=s.parentElement;return s;},e=d.scrollingElement,s=e.scrollWidth>e.clientWidth+1?e:up(d.querySelector('svg.page').parentElement),r=f.getBoundingClientRect();if(s&&(x<r.x+24||x>r.right-24))s.scrollBy(Math.round(x-(r.x+r.width/2)),0);}`;
        // A native caret edge on the page, brought into view: the display position's cluster,
        // before or after it; a
        // maths broken across lines by its own cell, on the line where it ends, not a continuation
        // cell (flag 2048) of its pieces on an earlier line, which may stand anywhere across it.
        const edge = async (position, after) =>
            b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8;for(let i=0;i<n(120);i++){const at=base+i*96;if(n(at+32)+(${after}?n(at+40):0)!==${position}||n(at+80)&2048)continue;const x=Number(v.getBigInt64(at+48,true))/4294967296+Number(v.getBigInt64(at+64,true)-v.getBigInt64(at+48,true))/4294967296*(${after}?0.8:0.2),y=Number(v.getBigInt64(at+56,true)+v.getBigInt64(at+72,true))/8589934592,svg=w.document.querySelector('svg.page'),screen=()=>{const p=new w.DOMPoint(x,y).matrixTransform(svg.getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+p.x,y:r.y+p.y};};(${reveal})(f,screen().x);return screen();}throw Error('No native edge');})()`,
            );
        const inStory = (text) => storySource('', text);

        stage = 'a story typed in Source';
        await click('.cm-content');
        await b.key('a', ['Control']);
        await b.type(inStory('Area is  here.\n\n\n\nLast.'));
        await until(inStory('Area is  here.\n\n\n\nLast.'));
        console.log(`PASS ${stage}`);

        stage =
            'Insert → Inline Maths… puts the formula asked for in the line, the caret behind it';
        let cursor = app.snapshot().cursor;
        await b.evaluate(answerAsks('x^2'));
        await caretInSource('Area is '.length);
        await menu('math');
        await until(inStory('Area is \\(x^2\\) here.\n\n\n\nLast.'));
        check(app.snapshot().cursor === cursor + 1, 'one history step');
        await b.type('y');
        await until(inStory('Area is \\(x^2\\)y here.\n\n\n\nLast.'));
        await b.key('Backspace');
        await until(inStory('Area is \\(x^2\\) here.\n\n\n\nLast.'));
        console.log(`PASS ${stage}`);

        stage = 'Backspace just after the maths on the page removes it whole; Undo restores it';
        // Display text "Area is ￼ here.": the maths is bytes 8 to 11.
        const after = await edge(11, true);
        await b.click(after.x, after.y);
        cursor = app.snapshot().cursor;
        await b.key('Backspace');
        // A key takes the maths alone: the spaces on both sides of it still show.
        await until(inStory('Area is \\space()here.\n\n\n\nLast.'));
        check(app.snapshot().cursor === cursor + 1, 'one history step');
        await click(hook('edit.undo'));
        await until(inStory('Area is \\(x^2\\) here.\n\n\n\nLast.'));
        console.log(`PASS ${stage}`);

        stage = 'Delete just before the maths on the page removes it whole; Undo restores it';
        const ahead = await edge(8, true);
        await b.click(ahead.x, ahead.y);
        cursor = app.snapshot().cursor;
        await b.key('Delete');
        await until(inStory('Area is \\space()here.\n\n\n\nLast.'));
        check(app.snapshot().cursor === cursor + 1, 'one history step');
        await click(hook('edit.undo'));
        await until(inStory('Area is \\(x^2\\) here.\n\n\n\nLast.'));
        console.log(`PASS ${stage}`);

        stage = 'typing on the page just after the maths goes into the text';
        const beside = await edge(11, true);
        await b.click(beside.x, beside.y);
        await b.type('y');
        await until(inStory('Area is \\(x^2\\)y here.\n\n\n\nLast.'));
        await click(hook('edit.undo'));
        await until(inStory('Area is \\(x^2\\) here.\n\n\n\nLast.'));
        console.log(`PASS ${stage}`);

        stage = 'Insert → Equation… on an empty line';
        await b.evaluate(answerAsks('a+b=c'));
        await caretInSource('Area is \\(x^2\\) here.\n\n'.length);
        await menu('equation');
        await until(inStory('Area is \\(x^2\\) here.\n\n\\equation{a+b=c}\n\nLast.'));
        check(!app.snapshot().problems.length, 'no problems');
        console.log(`PASS ${stage}`);

        stage = 'a name maths does not have is a problem at its letters (3150)';
        await caretInSource('Area is \\(x^2\\) here.\n\n\\equation{a+b=c'.length);
        await b.type('\\qq');
        const wrong = inStory('Area is \\(x^2\\) here.\n\n\\equation{a+b=c\\qq}\n\nLast.');
        await b.wait(
            () =>
                app.snapshot().projection === wrong &&
                app.snapshot().problems.some((p) => p.code === 3150),
        );
        const at = wrong.indexOf('\\qq');
        const problem = app.snapshot().problems.find((p) => p.code === 3150);
        check(problem.from === at && problem.to === at + 3, JSON.stringify(problem));
        await b.wait(() => app.snapshot().preview === 'current');
        for (let i = 0; i < 3; i++) await b.key('Backspace');
        await until(inStory('Area is \\(x^2\\) here.\n\n\\equation{a+b=c}\n\nLast.'));
        check(!app.snapshot().problems.length, 'repaired');
        console.log(`PASS ${stage}`);

        stage = 'Problems offers the close maths name, one Undo step';
        await caretInSource('Area is \\(x^2\\) here.\n\n\\equation{a+b=c'.length);
        await b.type('\\alpah');
        const close = inStory('Area is \\(x^2\\) here.\n\n\\equation{a+b=c\\alpah}\n\nLast.');
        await b.wait(
            () =>
                app.snapshot().projection === close &&
                app.snapshot().preview === 'current' &&
                app.snapshot().problems.some((p) => p.code === 3150),
        );
        await click(hook('problems.toggle'));
        const rename = jsHook('problems.list', ` ${hookKey('problem.fix', 'rename')}`);
        await b.wait(() => b.evaluate(`!!document.querySelector(${rename})`));
        const label = await b.evaluate(`document.querySelector(${rename}).textContent`);
        check(label === 'Use \\alpha', `the close name first (${label})`);
        await b.evaluate(`document.querySelector(${rename}).click()`);
        await until(inStory('Area is \\(x^2\\) here.\n\n\\equation{a+b=c\\alpha}\n\nLast.'));
        check(!app.snapshot().problems.length, 'renamed');
        await click(hook('edit.undo'));
        await until(close);
        await click(hook('problems.toggle'));
        await caretInSource('Area is \\(x^2\\) here.\n\n\\equation{a+b=c\\alpah'.length);
        for (let i = 0; i < 6; i++) await b.key('Backspace');
        await until(inStory('Area is \\(x^2\\) here.\n\n\\equation{a+b=c}\n\nLast.'));
        console.log(`PASS ${stage}`);

        stage = 'the exported PDF reads each maths as its TeX, a Formula with it as /Alt';
        await click(hook('export.open'));
        await click(hook('export.preflight'));
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('export.result')}).textContent.includes("All text is placed")`,
            ),
        );
        await click(hook('export.pdf-proof'));
        const whole = pdfCheck(b.downloadDir);
        let pdf = null;
        await b.wait(async () => !!(pdf = await whole()));
        // Spans and MathML are in streams the writer compresses: read them inflated.
        const bytes = pdfText(pdf.bytes);
        const formulas = bytes.split('/S /Formula ').length - 1;
        check(formulas === 2, `two Formula elements, not ${formulas}`);
        // x^2 and a+b=c, each in UTF-16BE: its /Alt and its /ActualText span.
        for (const hex of ['<FEFF0078005E0032>', '<FEFF0061002B0062003D0063>']) {
            check(bytes.includes(`/Alt ${hex}`), `the /Alt ${hex}`);
            check(bytes.includes(`/Span << /ActualText ${hex} >> BDC`), `the span ${hex}`);
        }
        // Each Formula's MathML is its associated file (OUTPUT "Tagged PDF profile").
        const files = bytes.split('/AFRelationship /Supplement ').length - 1;
        check(files === 2, `two MathML files, not ${files}`);
        check(bytes.includes('/Subtype /application#2Fmathml+xml'), 'a MathML embedded file');
        check(bytes.includes('<mn>2</mn></msup>'), 'the MathML of x^2');
        const reader = spawnSync('pdftotext', ['-raw', pdf.at, '-'], { encoding: 'utf8' });
        if (!reader.error) {
            check(reader.stdout.includes('Area is x^2 here.'), reader.stdout);
            check(reader.stdout.includes('a+b=c'), reader.stdout);
            check(!reader.stdout.includes('\ufffc'), reader.stdout);
        }
        await click(hook('export.close'));
        console.log(`PASS ${stage}`);

        stage =
            'Edit Style › Maths font: Tinos is refused at the maths (3154), STIX Two Math sets it';
        const body = 'Area is \\(x^2\\) here.\n\n\\equation{a+b=c}\n\nLast.';
        await click('.cm-content');
        await b.key('Home', ['Control']);
        // Each line typed whole, any completion Source offers closed before its line ends.
        for (const line of ['\\style(plain)', '\\document(style: plain)']) {
            await b.type(line);
            await b.key('Escape');
            await b.key('Enter');
        }
        const styled = storySource('\\style(plain)\n\\document(style: plain)\n', body);
        await until(styled);
        const mathsFont = async (family) => {
            await openEditStyle(b, 'plain');
            await setStyleField(b, 'math-font', family);
        };
        cursor = app.snapshot().cursor;
        // The field lists the faces it can name: the release's maths face and the catalogue's maths
        // families, each with a MATH table.
        await openEditStyle(b, 'plain');
        await b.wait(() =>
            b.evaluate(
                `[...document.querySelectorAll(${jsHook('edit-style.maths-families', ' option')})].map((o)=>o.value).join()==='STIX Two Math,Libertinus Math,Fira Math,Latin Modern Math'`,
            ),
        );
        await mathsFont('Tinos');
        const tinos = storySource(
            '\\style(plain, math-font: "Tinos")\n\\document(style: plain)\n',
            body,
        );
        await b.wait(
            () =>
                app.snapshot().projection === tinos &&
                app.snapshot().problems.some((p) => p.code === 3154),
        );
        check(app.snapshot().cursor === cursor + 1, 'one history step');
        const refusal = app.snapshot().problems.find((p) => p.code === 3154);
        const maths = tinos.indexOf('\\(x^2\\)');
        check(refusal.from === maths && refusal.to === maths + 7, JSON.stringify(refusal));
        await mathsFont('STIX Two Math');
        await until(
            storySource(
                '\\style(plain, math-font: "STIX Two Math")\n\\document(style: plain)\n',
                body,
            ),
        );
        check(!app.snapshot().problems.length, 'the release face sets it');
        await closeEditStyle(b);
        await click(hook('edit.undo'));
        await b.wait(() => app.snapshot().projection === tinos);
        // Undo waits while the refused document settles.
        await b.wait(() => b.evaluate(`!document.querySelector(${jsHook('edit.undo')}).disabled`));
        await click(hook('edit.undo'));
        await until(styled);
        check(app.snapshot().cursor === cursor, 'two Undo steps');
        console.log(`PASS ${stage}`);

        stage = 'maths in a footnote and a table cell is set';
        // From the head's second line, past it and the paginate's, to the end of the first line.
        await caretInSource(
            '\\document(style: plain)\n\\paginate(text){\n'.length +
                'Area is \\(x^2\\) here.'.length,
        );
        // A table stands on a line of its own inside the paragraph.
        await b.type('\\footnote{Note \\(y^2\\).}');
        await b.key('Escape');
        await b.key('Enter');
        await b.type('\\table{\\row{a | \\(z\\)}}');
        await b.key('Escape');
        const sited = storySource(
            '\\style(plain)\n\\document(style: plain)\n',
            'Area is \\(x^2\\) here.\\footnote{Note \\(y^2\\).}\n\\table{\\row{a | \\(z\\)}}' +
                '\n\n\\equation{a+b=c}\n\nLast.',
        );
        await until(sited);
        check(!app.snapshot().problems.length, JSON.stringify(app.snapshot().problems));
        console.log(`PASS ${stage}`);

        stage = 'maths in a heading, an equation in a quote, maths in a prose script';
        const head = '\\document(style: plain)\n\\paginate(text){\n';
        const before =
            'Area is \\(x^2\\) here.\\footnote{Note \\(y^2\\).}\n\\table{\\row{a | \\(z\\)}}' +
            '\n\n\\equation{a+b=c}\n\n';
        await caretInSource(head.length + before.length);
        await b.type('\\heading{On \\(h^2\\)}');
        await b.key('Escape');
        await b.key('Enter');
        await b.key('Enter');
        await b.type('\\quote{Q \\equation{q^2} end.}');
        await b.key('Escape');
        await b.key('Enter');
        await b.key('Enter');
        const blocks = storySource(
            '\\style(plain)\n\\document(style: plain)\n',
            before + '\\heading{On \\(h^2\\)}\n\n\\quote{Q \\equation{q^2} end.}\n\nLast.',
        );
        await until(blocks);
        check(!app.snapshot().problems.length, JSON.stringify(app.snapshot().problems));
        await b.type('m^{\\(s\\)} ');
        await b.key('Escape');
        const scripted = blocks.replace('\n\nLast.', '\n\nm^{\\(s\\)} Last.');
        await until(scripted);
        check(!app.snapshot().problems.length, JSON.stringify(app.snapshot().problems));
        for (let i = 0; i < 'm^{\\(s\\)} '.length; i++) await b.key('Backspace');
        await until(blocks);
        check(!app.snapshot().problems.length, 'removed');
        console.log(`PASS ${stage}`);

        stage = 'a hat over a wide base and a kerned subscript are set';
        await b.type('\\(\\hat{xy} P_x\\) ');
        await b.key('Escape');
        await until(blocks.replace('\n\nLast.', '\n\n\\(\\hat{xy} P_x\\) Last.'));
        check(!app.snapshot().problems.length, JSON.stringify(app.snapshot().problems));
        console.log(`PASS ${stage}`);
        stage = 'a long inline maths breaks across lines and stays one object on the page';
        // Twenty-four terms: a break after each of its 23 + and its =, so 49 U+FFFC on the page.
        const terms = Array.from({ length: 24 }, (_, i) => `a_{${i + 1}}`).join(' + ');
        const long = `Sum \\(${terms} = s\\) end. `;
        await b.type(long);
        await b.key('Escape');
        const longBlocks = blocks.replace('\n\nLast.', `\n\n\\(\\hat{xy} P_x\\) ${long}Last.`);
        await until(longBlocks);
        check(!app.snapshot().problems.length, JSON.stringify(app.snapshot().problems));
        // The native cells: the maths is one cell, on the line where it ends, below "Sum".
        const cells = await b.evaluate(
            `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8,out=[];for(let i=0;i<n(120);i++){const at=base+i*96;out.push({start:n(at+32),length:n(at+40),top:Number(v.getBigInt64(at+56,true)),flags:n(at+80)});}return out;})()`,
        );
        // Its pieces on earlier lines are continuation cells (flag 2048), checked below.
        const broken = cells.filter((c) => c.length === 3 * 49 && !(c.flags & 2048));
        check(broken.length === 1, `one cell for the maths: ${broken.length}`);
        const lead = cells.find((c) => c.start === broken[0].start - 'Sum '.length);
        check(lead && lead.top < broken[0].top, 'the maths ends on a later line than it starts');
        check(
            !cells.some(
                (c) => c.start > broken[0].start && c.start < broken[0].start + broken[0].length,
            ),
            'no stop inside the maths',
        );
        const end = await edge(broken[0].start + broken[0].length, true);
        await b.click(end.x, end.y);
        cursor = app.snapshot().cursor;
        await b.key('Backspace');
        await until(longBlocks.replace(long, 'Sum \\space()end. '));
        check(app.snapshot().cursor === cursor + 1, 'one history step');
        await click(hook('edit.undo'));
        await until(longBlocks);
        // Delete from the end of the text before it, on the line it starts on, removes it whole.
        const start = await edge(broken[0].start, true);
        await b.click(start.x, start.y);
        cursor = app.snapshot().cursor;
        await b.key('Delete');
        await until(longBlocks.replace(long, 'Sum \\space()end. '));
        check(app.snapshot().cursor === cursor + 1, 'one history step');
        await click(hook('edit.undo'));
        await until(longBlocks);
        // Left from its end puts the caret where it starts, on the line it starts on (its own
        // cell is one-sided: no stop at the start of the line it ends on), and typing there writes
        // before it.
        // The export's download took the window's focus (Firefox): the page takes it back before
        // text typed there counts.
        await b.activate();
        const ending = await edge(broken[0].start + broken[0].length, true);
        await b.click(ending.x, ending.y);
        await b.key('ArrowLeft');
        await b.wait(() =>
            b.evaluate(
                `(()=>{const l=document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-native-edit=caret]');return !!l&&Number(l.getAttribute('y1'))*4294967296<${broken[0].top};})()`,
            ),
        );
        await b.type('Q');
        await until(longBlocks.replace('Sum \\(', 'Sum Q\\('));
        await click(hook('edit.undo'));
        await until(longBlocks);
        console.log(`PASS ${stage}`);

        stage =
            'its pieces on the line where it starts take clicks and a selection highlights them';
        // Its pieces on each earlier line are a continuation cell (flag 2048): a click on its left
        // part puts the caret before the maths, on its right part after it, as on its own cell;
        // Shift+Right from before it selects it whole, highlighting every line it stands on.
        const parts = await b.evaluate(
            `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8,out=[];for(let i=0;i<n(120);i++){const at=base+i*96;if(n(at+40)!==3*49)continue;const point=(share)=>{const x=Number(v.getBigInt64(at+48,true))/4294967296*(1-share)+Number(v.getBigInt64(at+64,true))/4294967296*share,y=Number(v.getBigInt64(at+56,true)+v.getBigInt64(at+72,true))/8589934592;return{x,y};};out.push({continuation:(n(at+80)&2048)!==0,left:point(0.1),right:point(0.9)});}return out;})()`,
        );
        // The export's download took the window's focus (Firefox): the page takes it back before
        // keys typed there count.
        await b.activate();
        check(await b.evaluate('document.hasFocus()'), 'the editor holds the focus');
        const continued = parts.filter((p) => p.continuation);
        check(
            continued.length >= 1 && parts.length === continued.length + 1,
            JSON.stringify(parts),
        );
        // A page point (its parts are in page units) on the screen as the page stands at the click,
        // first brought into view.
        const pointAt = (p) =>
            `((first)=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,at=()=>{const q=new w.DOMPoint(${p.x},${p.y}).matrixTransform(w.document.querySelector('svg.page').getScreenCTM()),r=f.getBoundingClientRect();return{x:r.x+q.x,y:r.y+q.y,within:f};};if(first)(${reveal})(f,at().x);return at();})`;
        const typedAt = async (point, expected) => {
            await b.clickAt(pointAt(point));
            await b.type('Q');
            await until(expected);
            await click(hook('edit.undo'));
            await until(longBlocks);
        };
        await typedAt(continued[0].left, longBlocks.replace('Sum \\(', 'Sum Q\\('));
        await typedAt(continued[0].right, longBlocks.replace('= s\\) end.', '= s\\)Q end.'));
        await b.clickAt(pointAt(continued[0].left));
        await b.key('ArrowRight', ['Shift']);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('[data-native-edit=range]').length === ${parts.length}`,
            ),
        );
        await b.key('Escape');
        console.log(`PASS ${stage}`);

        stage = "a justified paragraph stretches its maths' spaces as TeX does";
        // The same maths in a justified paragraph, with words after it filling the line where it
        // ends: its cell there is wider or narrower than the same maths set ragged, as its
        // medium and thick spaces take their share of the line.
        const tail =
            ' and the words after it run on past the end of the line on which the maths ends.';
        const aligned = (align) =>
            inStory(`\\block(align: ${align}){Then \\(${terms} = s\\)${tail}}`);
        const mathsCell = async () => {
            const all = await b.evaluate(
                `(async()=>{const f=document.querySelector(${jsHook('preview.frame')}),w=f.contentWindow,d=(await ${snapshotExpression('w')}),bytes=w.litrynFlatPacket(d.native),v=new DataView(bytes.buffer),n=o=>Number(v.getBigUint64(o,true)),base=136+n(64)*64+(n(128)?n(72)*56:0)+n(88)*16+n(96)*104+n(104)*8,out=[];for(let i=0;i<n(120);i++){const at=base+i*96;out.push({length:n(at+40),left:Number(v.getBigInt64(at+48,true)),right:Number(v.getBigInt64(at+64,true)),flags:n(at+80)});}return out;})()`,
            );
            const found = all.filter((c) => c.length === 3 * 49 && !(c.flags & 2048));
            check(found.length >= 1, `the maths' cell: ${found.length}`);
            return found[found.length - 1].right - found[found.length - 1].left;
        };
        // The Source pane's long lines scroll it sideways: a click on a word in it.
        await b.clickAt(sourceTextPoint('Last.'));
        await b.key('a', ['Control']);
        await b.type(aligned('justify'));
        await until(aligned('justify'));
        const justified = await mathsCell();
        await b.clickAt(sourceTextPoint('Then'));
        await b.key('a', ['Control']);
        await b.type(aligned('start'));
        await until(aligned('start'));
        const ragged = await mathsCell();
        check(justified !== ragged, `justified ${justified}, ragged ${ragged}`);
        console.log(`PASS ${stage}`);
        stage = 'select a displayed equation before removing it, then Undo';
        const displayed = inStory('One.\n\n\\equation(e){x}\n\nTwo.');
        await b.clickAt(sourceTextPoint('Then'));
        await b.key('a', ['Control']);
        await b.type(displayed);
        await until(displayed);
        for (const backward of [false, true]) {
            const first = await edge(4, true);
            await b.click(first.x, first.y);
            if (backward) {
                await b.key('End', ['Control']);
                await b.key('Home');
            }
            cursor = app.snapshot().cursor;
            await b.key(backward ? 'Backspace' : 'Delete');
            await b.wait(() =>
                b.evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-native-edit=range]')`,
                ),
            );
            check(
                app.snapshot().projection === displayed && app.snapshot().cursor === cursor,
                'the first key only selects',
            );
            await b.key(backward ? 'Delete' : 'Backspace');
            await until(inStory('One.\n\nTwo.'));
            check(app.snapshot().cursor === cursor + 1, 'one deletion');
            await click(hook('edit.undo'));
            await until(displayed);
        }
        console.log(`PASS ${stage}`);
        stage = 'choose a figure beside text, cancel or delete it, then Undo';
        const withFigure = inStory(
            'One.\n\n\\figure{\\rectangle(width: 1in, height: 0.5in, fill: red)}\n\nTwo.',
        );
        await b.clickAt(sourceTextPoint('One.'));
        await b.key('a', ['Control']);
        await b.type(withFigure);
        await until(withFigure);
        const outlined = () =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-chosen-in-text]')`,
            );
        const beforeFigure = await edge(4, true);
        await b.click(beforeFigure.x, beforeFigure.y);
        cursor = app.snapshot().cursor;
        await b.key('Delete');
        await b.wait(outlined);
        check(
            app.snapshot().projection === withFigure && app.snapshot().cursor === cursor,
            'only a selection',
        );
        await b.key('Escape');
        await b.wait(async () => !(await outlined()));
        await b.key('Delete');
        await b.wait(outlined);
        await b.key('Backspace');
        await until(inStory('One.\n\nTwo.'));
        check(app.snapshot().cursor === cursor + 1, 'one figure deletion');
        await click(hook('edit.undo'));
        await until(withFigure);
        console.log(`PASS ${stage}`);
        await click(hook('left.layers'));
        const row = hook('layers.in-text-select');
        stage =
            'choose Contents or Endnotes by the command, leaving headings and note bodies intact';
        for (const [name, first, call, tail] of [
            ['Contents', '\\heading(level: 1){Title}\n\nOne.', '\\contents(depth: 1)', ''],
            ['Endnotes', 'One.\\endnote{Keep this note.}', '\\endnotes', '\n\n\\endnotes'],
        ]) {
            const list = inStory(first + '\n\n' + call + '\n\nTwo.' + tail);
            await b.clickAt(sourceTextPoint('One.'));
            await b.key('a', ['Control']);
            await b.type(list);
            await until(list);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${JSON.stringify(row)})?.textContent===${JSON.stringify(name)}`,
                ),
            );
            await click(row);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${JSON.stringify(row)})?.getAttribute('aria-pressed')==='true'`,
                ),
            );
            await b.key('Delete');
            await until(inStory(first + '\n\n\\blankline\n\nTwo.' + tail));
            await click(hook('edit.undo'));
            await until(list);
            const final = await edge(0, false);
            await b.click(final.x, final.y);
            await b.key('End', ['Control']);
            await b.key('Home');
            cursor = app.snapshot().cursor;
            await b.key('Backspace');
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('selection.subject')})?.textContent.includes(${JSON.stringify(name)})`,
                ),
            );
            check(
                app.snapshot().projection === list && app.snapshot().cursor === cursor,
                'select the list',
            );
            await b.key('Delete');
            await until(inStory(first + '\n\nTwo.' + tail));
            await click(hook('edit.undo'));
            await until(list);
        }
        await b.clickAt(sourceTextPoint('One.'));
        await b.key('a', ['Control']);
        await b.type(withFigure);
        await until(withFigure);
        console.log(`PASS ${stage}`);
        stage = 'deleting from Layers or the figure box leaves a blank paragraph';
        const blank = inStory('One.\n\n\\blankline\n\nTwo.');
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${JSON.stringify(row)})?.textContent.includes('Figure')`,
            ),
        );
        await click(row);
        await b.wait(outlined);
        await b.key('Delete');
        await until(blank);
        await click(hook('edit.undo'));
        await until(withFigure);
        await click(hook('tool.select'));
        const handle = `document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-in-text] rect')`;
        await b.wait(() => b.evaluate(`!!${handle}`));
        await b.clickAt(
            `(()=>{const o=document.querySelector(${jsHook('preview.frame')}).getBoundingClientRect(),r=${handle}.getBoundingClientRect();return {within:document.querySelector(${jsHook('preview.frame')}),x:o.left+r.x+r.width/2,y:o.top+r.y+r.height/2};})`,
        );
        await b.wait(outlined);
        await b.key('Backspace');
        await until(blank);
        await click(hook('edit.undo'));
        await until(withFigure);
        console.log(`PASS ${stage}`);
        check(!b.errors.length, JSON.stringify(b.errors));
        await b.screenshot(
            '/tmp/litryn-editor-maths-' + (b.firefox ? 'firefox' : 'chrome') + '.png',
        );
        console.log(
            'PASS maths: inline maths and an equation inserted from the Edit menu, the inline ' +
                'maths one object on the page, a wrong name a located problem, the PDF reading ' +
                'each as its TeX, Maths font choosing its face, long maths broken across lines',
        );
    });
} catch (error) {
    error.message = `${stage}: ${error.message}`;
    throw error;
} finally {
    await app.close();
}
