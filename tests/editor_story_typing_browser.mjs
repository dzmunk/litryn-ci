// Typing into an explicit story through the visible canvas: everything a person does while
// writing, with exact bytes. An empty story offers a caret and no source marker; Enter,
// deletion across paragraphs, formatting, generated-page typing, sustained typing and Undo
// work in a story because text belongs to one; Backspace in a block's paragraph beside a heading
// deletes there, and never into the heading, and Enter over a selection there breaks that
// paragraph; End and Home reach past an inline picture at a line's end or start, typing there
// writes beside it, and Shift+End extends over it from another line. Empty files, unplaced
// stories and unowned root
// text keep their exact bytes and tell the truth about what they hold.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { withEditorBrowser } from './editor_browser_driver.mjs';

const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`tests/fonts/tinos/Tinos-${f}.ttf`),
    ),
});
const blank = await fs.readFile('examples/starters/blank.litryn', 'utf8');
const directory = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-story-typing-'));
const file = async (name, bytes) => {
    const at = path.join(directory, name);
    await fs.writeFile(at, bytes);
    return at;
};
let stage = 'startup';
try {
    await withEditorBrowser(browser, async (b) => {
        const state = () =>
            b.evaluate(
                '(async()=>{const r=await fetch("state");if(!r.ok)throw Error(await r.text());return r.json()})()',
            );
        const source = async () => Buffer.from((await state()).source, 'base64').toString();
        const preview = (expression) =>
            b.evaluate(
                `document.querySelector('#native-frame').contentWindow.litrynPreview${expression}`,
            );
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector('#native-frame')?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision})()`,
                ),
            );
        const until = async (expected) => {
            try {
                await b.wait(async () => (await source()) === expected);
            } catch (error) {
                throw Error(
                    `${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await source())}`,
                );
            }
            await ready();
        };
        const click = async (selector) => {
            await b.reveal(selector);
            await b.wait(() =>
                b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.matches(':disabled')&&e.getBoundingClientRect().width>0})()`,
                ),
            );
            await b.clickElement(selector);
        };
        // Inch coordinates on a rendered page: a gesture input, not authority.
        const pagePoint = (page, x, y) =>
            b.evaluate(
                `(()=>{const f=document.querySelector('#native-frame'),s=f.contentDocument.querySelectorAll('svg.page')[${page}],at=()=>{const p=s.createSVGPoint();p.x=${x};p.y=${y};return p.matrixTransform(s.getScreenCTM());};let q=at();const h=f.clientHeight,w=f.clientWidth;if(q.y<40||q.y>h-40||q.x<20||q.x>w-20){f.contentWindow.scrollBy(q.x<20||q.x>w-20?q.x-w/2:0,q.y-h/2);q=at();}const r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y};})()`,
            );
        const clickPage = async (page, x, y) => {
            const point = await pagePoint(page, x, y);
            await b.click(point.x, point.y);
        };
        const inStory = (text) => blank.replace('\\paginate(text){}', `\\paginate(text){${text}}`);
        const undoTo = async (expected, limit = 200) => {
            for (let i = 0; i < limit && (await source()) !== expected; i++) {
                const before = (await state()).cursor;
                await click('[data-command=undo]');
                await b.wait(async () => (await state()).cursor !== before);
            }
            await until(expected);
        };
        const open = async (name, bytes) => {
            await b.files('#open-file', [await file(name, bytes)]);
            await b.wait(async () => (await source()) === bytes);
        };

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector('[data-command=new]')`,
                );
            } catch {
                return false;
            }
        });

        await b.evaluate('window.confirm=()=>true');

        stage = 'an empty story has a caret and no marker';
        await b.wait(async () => (await source()) === blank);
        await ready();
        await b.wait(() => preview(`?.selectionState().story==='text'`));
        assert.equal((await state()).cursor, 0, 'opening writes nothing');

        stage = 'the first character goes between the braces';
        await clickPage(0, 2, 0.85);
        await b.type('H');
        await until(inStory('H'));
        await b.type('ello world.');
        await until(inStory('Hello world.'));

        stage = 'Enter makes a real empty paragraph';
        await b.key('Enter');
        await until(inStory('Hello world.\n\n\\blankline{}'));
        await b.type('Second');
        await until(inStory('Hello world.\n\nSecond'));

        stage = 'Backspace joins paragraphs';
        for (let i = 0; i < 6; i++) await b.key('ArrowLeft');
        await b.key('Backspace');
        await b.wait(async () => !(await source()).includes('\n\nSecond'));
        await ready();
        const joined = await source();
        assert(joined.includes('Hello world.') && joined.includes('Second'), joined);
        await undoTo(inStory('Hello world.\n\nSecond'));

        stage = 'a selection across paragraphs deletes';
        await b.drag(await pagePoint(0, 1.1, 0.85), await pagePoint(0, 1.1, 1.05));
        await b.wait(() => preview(`.selectionState().nativeSelection?.collapsed===false`));
        await b.key('Delete');
        await b.wait(async () => !(await source()).includes('world.\n\nSec'));
        await ready();
        assert((await source()).includes('{H') && (await source()).includes('d}'));
        await undoTo(inStory('Hello world.\n\nSecond'));

        stage = 'formatting';
        await clickPage(0, 2, 0.85);
        await b.key('End');
        for (let i = 0; i < 6; i++) await b.key('ArrowLeft', ['Shift']);
        await b.wait(() => preview(`.selectionState().nativeSelection?.collapsed===false`));
        await b.wait(() => b.evaluate('!document.querySelector("[data-command=bold]").disabled'));
        await click('[data-command=bold]');
        await b.wait(async () => (await source()).includes('\\strong{world.}'));
        await ready();
        await undoTo(inStory('Hello world.\n\nSecond'));

        stage = 'deleting the last text leaves the story empty, with no marker';
        await undoTo(inStory('Hello world.'));
        await clickPage(0, 2, 0.85);
        await b.key('End');
        for (let i = 0; i < 12; i++) await b.key('Backspace');
        await until(inStory(''));
        await b.type('Again');
        await until(inStory('Again'));
        // The emptied story's bytes are the opening bytes; history reaches them again at its start.
        await undoTo(blank);
        while ((await state()).cursor) {
            const before = (await state()).cursor;
            await click('[data-command=undo]');
            await b.wait(async () => (await state()).cursor !== before);
        }
        await until(blank);

        stage = 'Enter in an empty story makes real empty paragraphs';
        await clickPage(0, 2, 0.85);
        await b.wait(() => preview(`.selectionState().story==='text'`));
        await b.key('Enter');
        await until(inStory('\\blankline{}\n\n\\blankline{}'));
        await b.type('Below');
        await until(inStory('\\blankline{}\n\nBelow'));
        await undoTo(blank);

        stage = 'Enter on a split empty story keeps its closing brace on its line';
        const split = inStory('\n');
        await open('split.litryn', split);
        await ready();
        await clickPage(0, 2, 0.85);
        await b.wait(() => preview(`.selectionState().story==='text'`));
        await b.key('Enter');
        await b.wait(async () => (await source()).includes('\\blankline{}'));
        await ready();
        assert((await source()).includes('\\blankline{}\n}'), await source());
        await undoTo(split);

        stage = 'Enter at the end of a story keeps the line ending before its brace';
        const lined = inStory('\nHello.\n');
        await open('lined.litryn', lined);
        await ready();
        await clickPage(0, 2, 0.85);
        await b.key('End');
        await b.key('Enter');
        await until(inStory('\nHello.\n\n\\blankline{}\n'));
        await b.type('Next');
        await until(inStory('\nHello.\n\nNext\n'));
        await undoTo(lined);

        stage = 'text on a generated page edits its story';
        const long = Array.from(
            { length: 120 },
            (_, i) => `Paragraph ${i} of a long story that continues onto generated pages.`,
        ).join('\n\n');
        const growing = inStory(long);
        await open('growing.litryn', growing);
        await ready();
        const pages = await preview(`.selectionState().pages`);
        assert(pages >= 2, `${pages} pages`);
        await clickPage(1, 2, 1);
        await b.type('Z');
        await b.wait(async () => (await source()).length === growing.length + 1);
        await ready();
        assert.equal((await source()).replace('Z', ''), growing);
        await undoTo(growing);

        stage = 'sustained typing keeps every character, in order';
        await clickPage(0, 2, 0.85);
        await b.key('Home');
        const sustained = 'Sustained typing into a story. ';
        for (const letter of sustained) await b.type(letter);
        await b.wait(async () => (await source()).includes(sustained));
        await ready();
        assert.equal((await source()).replace(sustained, ''), growing);
        await undoTo(growing);

        stage = 'Backspace beside a heading in a block deletes in its own paragraph';
        const blocked =
            '\\style(notes, leading: 15pt)\n' +
            '\\paginate(text){\\block(notes){\\heading{Notes}\n\nThe tide turns.}}\n';
        const paragraph = blocked.indexOf('The tide');
        await open('block.litryn', blocked);
        await ready();
        // A click in the heading's line, then down into the paragraph: a letter lands there and
        // Backspace takes it away again.
        await clickPage(0, 2, 0.85);
        await b.key('ArrowDown');
        await b.type('X');
        let typed = '';
        await b.wait(async () => {
            typed = await source();
            return typed.replace('X', '') === blocked && typed.indexOf('X') >= paragraph;
        });
        await ready();
        await b.key('Backspace');
        await until(blocked);
        // At the paragraph's start Backspace would reach into the heading: it is refused, said so,
        // and a letter typed next (from a fresh click) finds every other byte as it was.
        for (let i = typed.indexOf('X') - paragraph; i > 0; i--) await b.key('ArrowLeft');
        await b.key('Backspace');
        await b.wait(() =>
            b.evaluate(`/refused/.test(document.querySelector('#notice')?.textContent ?? '')`),
        );
        await ready();
        assert.equal(await source(), blocked);
        await clickPage(0, 2, 0.85);
        await b.key('ArrowDown');
        await b.type('Y');
        await b.wait(async () => {
            const now = await source();
            return now.replace('Y', '') === blocked && now.indexOf('Y') >= paragraph;
        });
        await ready();
        await undoTo(blocked);

        stage = 'Enter over a selection beside a heading in a block breaks its own paragraph';
        await clickPage(0, 2, 0.85);
        await b.key('ArrowDown');
        for (let i = 0; i < 4; i++) await b.key('ArrowLeft');
        for (let i = 0; i < 2; i++) await b.key('ArrowRight', ['Shift']);
        await b.key('Enter');
        await b.wait(async () => {
            const now = await source();
            let at = 0;
            while (at < blocked.length && now[at] === blocked[at]) at++;
            return (
                at > paragraph &&
                now.slice(at, at + 2) === '\n\n' &&
                now.slice(at + 2) === blocked.slice(at + 2)
            );
        });
        await ready();
        await undoTo(blocked);

        stage = 'End before a line-final inline picture lands after it, Home before a first one';
        const picture = '\\group(width: 0.15in, height: 0.15in, alt: "Dot"){\\dot}';
        const pictured = blank.replace(
            '\\paginate(text){}',
            '\\artwork(dot){\\rectangle(x: 0in, y: 0in, width: 0.15in, height: 0.15in)}\n' +
                `\\paginate(text){${picture} Lead ${picture}\\newline{}Next}`,
        );
        await open('picture.litryn', pictured);
        await ready();
        // End puts the caret after the last picture, so Backspace removes that picture; Home
        // puts it before the first, so Delete removes that one. Each undone.
        await clickPage(0, 1.6, 0.85);
        await b.key('End');
        await b.key('Backspace');
        await until(pictured.replace(`Lead ${picture}\\newline`, 'Lead \\newline'));
        await ready();
        await undoTo(pictured);
        await ready();
        await clickPage(0, 1.6, 0.85);
        await b.key('Home');
        await b.key('Delete');
        await until(pictured.replace(`{${picture} Lead`, '{Lead'));
        await ready();
        await undoTo(pictured);
        await ready();
        // Shift+Home from after the last picture selects the whole line, both pictures in it (a
        // selection across their targets), and Backspace removes it, the line break kept.
        await clickPage(0, 1.6, 0.85);
        await b.key('End');
        await b.key('Home', ['Shift']);
        await b.wait(() =>
            b.evaluate(
                `(()=>{const s=document.querySelector('#native-frame').contentWindow.litrynPreview.selectionState().nativeSelection;return !!s&&!s.collapsed&&s.anchorTarget!==s.focusTarget;})()`,
            ),
        );
        await b.key('Backspace');
        await until(pictured.replace(`${picture} Lead ${picture}\\newline`, '\\newline'));
        await ready();
        await undoTo(pictured);

        stage = 'End after a paragraph-final picture types after it, Home before a first one';
        // No text beside either end of the paragraph: the typed word is written after the last
        // picture's construct, or before the first one's, and the next keys follow it.
        const edged = blank.replace(
            '\\paginate(text){}',
            '\\artwork(dot){\\rectangle(x: 0in, y: 0in, width: 0.15in, height: 0.15in)}\n' +
                `\\paginate(text){${picture} Lead ${picture}}`,
        );
        await open('edged.litryn', edged);
        await ready();
        await clickPage(0, 1.6, 0.85);
        await b.key('End');
        await b.type('Zed');
        await until(edged.replace(`Lead ${picture}}`, `Lead ${picture}Zed}`));
        await ready();
        await undoTo(edged);
        await ready();
        await clickPage(0, 1.6, 0.85);
        await b.key('Home');
        await b.type('Ab');
        await until(edged.replace(`{${picture} Lead`, `{Ab${picture} Lead`));
        await ready();
        await undoTo(edged);
        await ready();

        stage = 'Shift+End from the line above extends over a picture ending the next line';
        // The anchor on the paragraph's first line, the focus moved to its second: Shift+End
        // takes the focus past the picture (its own target), and Backspace deletes it all.
        const longText =
            'Lead tail words run over the measure and on, written long enough that this ' +
            'paragraph wraps onto a second line, where the picture';
        const wrapped = blank.replace(
            '\\paginate(text){}',
            '\\artwork(dot){\\rectangle(x: 0in, y: 0in, width: 0.15in, height: 0.15in)}\n' +
                `\\paginate(text){${longText} ${picture}}`,
        );
        await open('wrapped.litryn', wrapped);
        await ready();
        await clickPage(0, 1.6, 0.85);
        await b.key('ArrowDown', ['Shift']);
        // The focus on the next line, still in the anchor's Text.
        await b.wait(() =>
            b.evaluate(
                `(()=>{const s=document.querySelector('#native-frame').contentWindow.litrynPreview.selectionState().nativeSelection;return !!s&&!s.collapsed&&s.anchorTarget===s.focusTarget;})()`,
            ),
        );
        await b.key('End', ['Shift']);
        await b.wait(() =>
            b.evaluate(
                `(()=>{const s=document.querySelector('#native-frame').contentWindow.litrynPreview.selectionState().nativeSelection;return !!s&&!s.collapsed&&s.anchorTarget!==s.focusTarget;})()`,
            ),
        );
        await b.key('Backspace');
        const head = wrapped.slice(0, wrapped.indexOf(longText) + 4);
        const tail = wrapped.slice(wrapped.indexOf(picture) + picture.length);
        await b.wait(async () => {
            const now = await source();
            return (
                now.startsWith(head) &&
                now.endsWith(tail) &&
                !now.includes(picture) &&
                now.length < wrapped.length - longText.length / 2
            );
        });
        await ready();
        await undoTo(wrapped);

        stage = 'an empty file stays empty and tells the truth';
        const document = '\\style(basic,font-size:11pt)\n\\document(style:basic)\n';
        for (const bytes of ['', '   \n\n', '\ufeff', '-- a comment\n', document]) {
            await open('empty.litryn', bytes);
            await ready();
            assert.equal(await preview(`.selectionState().pages`), 0);
            assert.equal(await source(), bytes, 'Open changes nothing');
            await b.wait(() => b.evaluate(`!document.querySelector('#empty-state').hidden`));
            assert.equal((await state()).cursor, 0);
        }

        stage = 'New from an empty document finds the real owner';
        await click('#empty-state [data-command=new]');
        await click('[data-command=new-publication]');
        await until(blank);
        await b.wait(() => preview(`?.selectionState().story==='text'`));
        await b.type('Q');
        await until(inStory('Q'));

        stage = 'each starter finds a real owner from its own structure';
        for (const [starter, owner] of [
            ['report', 'report'],
            ['fixed-page', 'title'],
            ['editorial', 'title'],
        ]) {
            const bytes = await fs.readFile(`examples/starters/${starter}.litryn`, 'utf8');
            await click('[data-command=new]');
            await click(`[data-starter=${starter}]`);
            await until(bytes);
            await b.wait(() => preview(`?.selectionState().story===${JSON.stringify(owner)}`));
            await b.type('X');
            await b.wait(async () => (await source()).length === bytes.length + 1);
            await ready();
            const typed = await source();
            assert.equal(typed.replace('X', ''), bytes, `${starter}: one character, nothing else`);
            const at = typed.indexOf('X');
            const opened = Math.max(
                typed.lastIndexOf(`\\story(${owner}`, at),
                typed.lastIndexOf(`\\paginate(${owner}`, at),
            );
            assert(opened >= 0 && typed.indexOf('}', at) > at, `${starter}: inside story ${owner}`);
        }

        stage = 'an unplaced story stays source-editable and gets no caret';
        const unplaced = '\\story(quiet, through: []){Text with nowhere to go.}\n';
        await open('unplaced.litryn', unplaced);
        await ready();
        assert.equal(await preview(`.selectionState().pages`), 0);
        assert.equal(await preview(`.selectionState().story ?? null`), null);

        stage = 'a frame holding its own text is typed into in place';
        const framed = await fs.readFile('examples/frame-text.litryn', 'utf8');
        await open('frame-text.litryn', framed);
        await ready();
        await clickPage(0, 1.5, 1);
        await b.wait(() => preview(`?.selectionState().story==='@headline'`));
        await b.type('X');
        await b.wait(async () => (await source()).length === framed.length + 1);
        await ready();
        const intoFrame = await source();
        assert.equal(intoFrame.replace('X', ''), framed, 'one character, nothing else');
        const typedAt = intoFrame.indexOf('X');
        const headline = intoFrame.indexOf('\\frame(headline');
        assert(
            headline >= 0 && typedAt > headline && typedAt < intoFrame.indexOf('\n', headline),
            'inside the headline frame',
        );
        await undoTo(framed);

        stage = 'root text is refused at its bytes, which stay exact';
        const rootProse =
            '\\style(basic,font-size:12pt)\n\\document(style:basic)\n\nRoot prose.\n\n\\foo{bar}\n';
        await open('root.litryn', rootProse);
        await b.wait(async () => (await state()).problems?.some((p) => p.code === 3005));
        const problem = (await state()).problems.find((p) => p.code === 3005);
        assert.equal((await source()).slice(problem.from, problem.from + 11), 'Root prose.');
        assert.equal(await source(), rootProse);
    });
    console.log('PASS typing into a story, empty sources and refused root text');
} catch (error) {
    console.error(`stage: ${stage}`);
    throw error;
} finally {
    await app.close?.();
    await fs.rm(directory, { recursive: true, force: true });
}
