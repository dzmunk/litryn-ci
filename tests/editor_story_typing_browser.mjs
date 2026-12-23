// Typing into an explicit story through the visible canvas: everything a person does while
// writing, with exact bytes. An empty story offers a caret and no source marker; Enter (beside
// a space, the caret at the new paragraph's text),
// deletion across paragraphs, formatting, generated-page typing, sustained typing and Undo
// work in a story because text belongs to one; Backspace in a block's paragraph beside a heading
// deletes there, and at its start joins it to the heading, and Enter over a selection there
// breaks that paragraph; Enter in a heading's text splits it and Enter in a list item splits the
// item, an empty item ending its list, and Backspace joins each back and removes an empty item;
// in the Headings example Enter splits a heading whose text follows on the next line;
// arrows cross from one list item to the next; End and Home reach past an inline picture at a
// line's end or start, typing there writes beside it; Enter over a selection holding a note's
// mark breaks its paragraph there, and in an item splits the item; and Shift+End extends over a
// picture from another line. An id-less frame's selection (`@frame1`) is dropped when a frame
// written before it takes its number. Empty files, unplaced stories and unowned root text keep
// their exact bytes and tell the truth about what they hold.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { openSourcePane, withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, hookKey, jsHook } from './editor_hooks.mjs';
import { caretAtOffset } from './story_fixture.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const [worker, browser = 'google-chrome'] = process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS,
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
});
const blank = await fs.readFile('examples/starters/blank.litryn', 'utf8');
const directory = temporaryDirectory('litryn-story-typing-');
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
                `document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview${expression}`,
            );
        const previewOf = `document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview`;
        // Where the keyboard and the page's caret are, and what the editor last said.
        const standing = () =>
            b.evaluate(
                `(()=>{const p=${previewOf},o=p?.observe(),f=document.activeElement,s=o?.nativeSelection;return JSON.stringify({focus:f?.id||f?.className||f?.tagName,inner:f?.contentDocument?.activeElement?.getAttribute('aria-label'),active:p?.isActive(),revision:p?.identity.revision,publication:p?.identity.publication,selection:s&&[String(s.target),String(s.anchor),String(s.focus)],input:o?.input?.hasIntent,notice:document.querySelector(${jsHook('status.notice')})?.textContent})})()`,
            );
        const ready = () =>
            b.wait(() =>
                b.evaluate(
                    `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication})()`,
                ),
            );
        const until = async (expected) => {
            try {
                await b.wait(async () => (await source()) === expected);
            } catch (error) {
                throw Error(
                    `${error.message}: expected ${JSON.stringify(expected)}, have ${JSON.stringify(await source())}, ${await standing()}`,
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
                `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),s=f.contentDocument.querySelectorAll('svg.page')[${page}],at=()=>{const p=s.createSVGPoint();p.x=${x};p.y=${y};return p.matrixTransform(s.getScreenCTM());};let q=at();const h=f.clientHeight,w=f.clientWidth;if(q.y<40||q.y>h-40||q.x<20||q.x>w-20){f.contentWindow.scrollBy(q.x<20||q.x>w-20?q.x-w/2:0,q.y-h/2);q=at();}const r=f.getBoundingClientRect();return{x:q.x+r.x,y:q.y+r.y};})()`,
            );
        const clickPage = async (page, x, y) => {
            const point = await pagePoint(page, x, y);
            await b.click(point.x, point.y);
        };
        const inStory = (text) => blank.replace('\\paginate(text){}', `\\paginate(text){${text}}`);
        const undoTo = async (expected, limit = 200) => {
            for (let i = 0; i < limit && (await source()) !== expected; i++) {
                const before = (await state()).cursor;
                await click(hook('edit.undo'));
                await b.wait(async () => (await state()).cursor !== before);
            }
            await until(expected);
        };
        // Another document, also where it holds the bytes shown already: the page is its own once
        // the one shown before has left the frame.
        const open = async (name, bytes) => {
            const { document } = await state();
            await b.evaluate(`void(window.pageBefore=${previewOf})`);
            await b.files(hook('file.open-input'), [await file(name, bytes)]);
            await b.wait(
                async () => (await state()).document !== document && (await source()) === bytes,
            );
            await b.wait(() => b.evaluate(`!!${previewOf}&&${previewOf}!==window.pageBefore`));
        };

        await b.viewport(1400, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `document.readyState==='complete'&&!!document.querySelector(${jsHook('file.new')})`,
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
        await clickPage(0, 2, 1.1);
        await b.type('H');
        await until(inStory('H'));
        await b.type('ello world.');
        await until(inStory('Hello world.'));

        stage = 'Enter makes a real empty paragraph';
        await b.key('Enter');
        await until(inStory('Hello world.\n\n\\blankline'));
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
        await b.drag(await pagePoint(0, 1.35, 1.1), await pagePoint(0, 1.35, 1.3));
        await b.wait(() => preview(`.selectionState().nativeSelection?.collapsed===false`));
        await b.key('Delete');
        await b.wait(async () => !(await source()).includes('world.\n\nSec'));
        await ready();
        assert((await source()).includes('{H') && (await source()).includes('d}'));
        await undoTo(inStory('Hello world.\n\nSecond'));

        stage = 'formatting';
        await clickPage(0, 2, 1.1);
        await b.key('End');
        // Bold comes after the six keys and covers what they select (EDITOR_APP "Typing and Undo").
        // Growing the selection never greys Bold: a press while its states are read is not lost.
        await b.wait(() =>
            b.evaluate(`!document.querySelector(${jsHook('format.strong')}).disabled`),
        );
        await b.evaluate(
            `(()=>{const e=document.querySelector(${jsHook('format.strong')});window.strongGreyed=0;new MutationObserver(()=>{window.strongGreyed+=e.disabled||e.getAttribute('aria-disabled')==='true'?1:0}).observe(e,{attributes:true})})()`,
        );
        for (let i = 0; i < 6; i++) await b.key('ArrowLeft', ['Shift']);
        await click(hook('format.strong'));
        try {
            await b.wait(async () => (await source()).includes('\\strong{world.}'));
        } catch (error) {
            throw Error(
                `${error.message}: have ${JSON.stringify(await source())}, ${await standing()}`,
            );
        }
        assert.equal(await b.evaluate('window.strongGreyed'), 0, 'Bold stays enabled');
        await ready();
        await undoTo(inStory('Hello world.\n\nSecond'));

        stage = 'deleting the last text leaves the story empty, with no marker';
        await undoTo(inStory('Hello world.'));
        await clickPage(0, 2, 1.1);
        await b.key('End');
        for (let i = 0; i < 12; i++) await b.key('Backspace');
        await until(inStory(''));
        await b.type('Again');
        await until(inStory('Again'));
        // The emptied story's bytes are the opening bytes; history reaches them again at its start.
        await undoTo(blank);
        while ((await state()).cursor) {
            const before = (await state()).cursor;
            await click(hook('edit.undo'));
            await b.wait(async () => (await state()).cursor !== before);
        }
        await until(blank);

        stage = 'Enter in an empty story makes real empty paragraphs';
        await clickPage(0, 2, 1.1);
        await b.wait(() => preview(`.selectionState().story==='text'`));
        await b.key('Enter');
        await until(inStory('\\blankline\n\n\\blankline'));
        await b.type('Below');
        await until(inStory('\\blankline\n\nBelow'));
        await undoTo(blank);

        stage = 'holding Enter across pages keeps the caret on the last blank line';
        await clickPage(0, 2, 1.1);
        await b.wait(() => preview(".selectionState().story==='text'"));
        const presses = 75;
        const preceding = '\\blankline\n\n'.repeat(presses);
        const emptyLines = inStory(preceding + '\\blankline');
        await b.repeat('Enter', presses, 32);
        await until(emptyLines);
        assert.equal((await state()).cursor, presses);
        const end = await preview('.selectionState()');
        assert(end.nativeSelection?.collapsed && end.pages >= 2 && end.focusPage === end.pages - 1);
        await b.type('Z');
        await until(inStory(preceding + 'Z'));
        await b.key('z', ['Control']);
        await until(emptyLines);

        stage = 'Enter on a split empty story keeps its closing brace on its line';
        const split = inStory('\n');
        await open('split.litryn', split);
        await ready();
        await clickPage(0, 2, 1.1);
        await b.wait(() => preview(`.selectionState().story==='text'`));
        await b.key('Enter');
        await b.wait(async () => (await source()).includes('\\blankline'));
        await ready();
        assert((await source()).includes('\\blankline\n}'), await source());
        await undoTo(split);

        stage = 'Enter at the end of a story keeps the line ending before its brace';
        const lined = inStory('\nHello.\n');
        await open('lined.litryn', lined);
        await ready();
        await clickPage(0, 2, 1.1);
        await b.key('End');
        await b.key('Enter');
        await until(inStory('\nHello.\n\n\\blankline\n'));
        await b.type('Next');
        await until(inStory('\nHello.\n\nNext\n'));
        await undoTo(lined);

        // Enter beside a space: the caret stands at the new paragraph's text (past the whitespace
        // the separator leaves before it), so the next letter lands before `world.`
        // (EDITING "Relocation").
        for (const back of [6, 7]) {
            stage = `Enter ${back === 6 ? 'after' : 'before'} a space puts the caret at the new paragraph's text`;
            const spaced = inStory('Hello world.');
            await open(`spaced-${back}.litryn`, spaced);
            await ready();
            await clickPage(0, 2, 1.1);
            await b.key('End');
            for (let i = 0; i < back; i++) await b.key('ArrowLeft');
            await b.key('Enter');
            await b.wait(async () => (await source()) !== spaced);
            await ready();
            const broken = await source();
            assert(/Hello *\n\n *world\./.test(broken), broken);
            await b.wait(() => preview(`.observe().nativeSelection?.collapsed===true`));
            await b.type('Z');
            await until(broken.replace('world.', 'Zworld.'));
            await undoTo(spaced);
        }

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
        await clickPage(1, 2, 1.1);
        await b.type('Z');
        await b.wait(async () => (await source()).length === growing.length + 1);
        await ready();
        assert.equal((await source()).replace('Z', ''), growing);
        await undoTo(growing);

        stage = 'sustained typing keeps every character, in order';
        await clickPage(0, 2, 1.1);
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
        await clickPage(0, 2, 1.1);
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
        // At the paragraph's start Backspace joins the paragraph to the heading, as it joins back
        // what Enter split there; Undo restores it, and a letter typed next (from a fresh click)
        // finds every other byte as it was.
        for (let i = typed.indexOf('X') - paragraph; i > 0; i--) await b.key('ArrowLeft');
        await b.key('Backspace');
        await until(blocked.replace('{Notes}\n\nThe tide turns.', '{NotesThe tide turns.}'));
        await ready();
        await undoTo(blocked);
        await ready();
        await clickPage(0, 2, 1.1);
        await b.key('ArrowDown');
        await b.type('Y');
        await b.wait(async () => {
            const now = await source();
            return now.replace('Y', '') === blocked && now.indexOf('Y') >= paragraph;
        });
        await ready();
        await undoTo(blocked);

        stage = 'Enter over a selection beside a heading in a block breaks its own paragraph';
        await clickPage(0, 2, 1.1);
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

        stage = "Enter in a heading's text splits it, as in Word: the rest is a heading of its own";
        // In "Notes", after "No": "tes" is a second heading of the same level and style, and a
        // letter typed next lands at its start.
        await clickPage(0, 2, 1.1);
        await b.key('Home');
        for (let i = 0; i < 2; i++) await b.key('ArrowRight');
        await b.key('Enter');
        const headingSplit = blocked.replace('\\heading{Notes}', '\\heading{No}\n\n\\heading{tes}');
        await until(headingSplit);
        await ready();
        await b.type('Z');
        await until(headingSplit.replace('{tes}', '{Ztes}'));
        await ready();
        await undoTo(blocked);
        await ready();

        stage = 'Backspace after a heading split joins it back';
        await clickPage(0, 2, 1.1);
        await b.key('Home');
        for (let i = 0; i < 2; i++) await b.key('ArrowRight');
        await b.key('Enter');
        await until(headingSplit);
        await ready();
        await b.key('Backspace');
        await until(blocked);
        await ready();

        stage = 'Enter in the Headings example, a heading with its text on the next line';
        // A heading ends the paragraph before it and starts the one after it, no blank line
        // between: in its text the rest becomes a heading of its own, without the first's id, the
        // text on the next line staying where it is; at that text's start an empty paragraph goes
        // between. Undo restores each.
        const headings = await fs.readFile('examples/headings.litryn', 'utf8');
        const heading = '\\heading(intro){Recoverable writing}\nA native heading';
        assert(headings.includes(heading));
        await open('headings.litryn', headings);
        await ready();
        await clickPage(0, 2, 1.1);
        for (let i = 0; i < 3; i++) await b.key('ArrowUp', ['Control']);
        for (let i = 0; i < 4; i++) await b.key('ArrowRight');
        await b.key('Enter');
        const headingRest = headings.replace(
            heading,
            '\\heading(intro){Reco}\n\n\\heading{verable writing}\nA native heading',
        );
        await until(headingRest);
        await b.type('Z');
        await until(headingRest.replace('{verable', '{Zverable'));
        await undoTo(headings);
        await clickPage(0, 2, 1.1);
        for (let i = 0; i < 3; i++) await b.key('ArrowUp', ['Control']);
        await b.key('ArrowDown', ['Control']);
        await b.key('Enter');
        const textStart = headings.replace(
            heading,
            '\\heading(intro){Recoverable writing}\n\\blankline\n\nA native heading',
        );
        await until(textStart);
        await undoTo(headings);

        stage = 'Enter in a list item splits it; Enter in an empty item ends the list';
        const listed = inStory('\\list{\\item{Oars}\n\\item{Rope}}\n\nThe end.');
        await open('list.litryn', listed);
        await ready();
        // At the first item's end: a new empty item after it; Enter again there ends the list:
        // an empty paragraph between two lists.
        await clickPage(0, 2, 1.1);
        await b.key('End');
        await b.key('Enter');
        const opened = listed.replace('\\item{Oars}', '\\item{Oars}\n\\item{}');
        await until(opened);
        await ready();
        await b.key('Enter');
        await until(
            listed.replace(
                '\\item{Oars}\n\\item{Rope}',
                '\\item{Oars}}\n\n\\blankline\n\n\\list{\\item{Rope}',
            ),
        );
        await ready();
        await undoTo(listed);
        await ready();
        // The new empty item takes a letter typed next.
        await clickPage(0, 2, 1.1);
        await b.key('End');
        await b.key('Enter');
        await until(opened);
        await ready();
        await b.type('S');
        await until(opened.replace('\\item{}', '\\item{S}'));
        await ready();
        await undoTo(listed);
        await ready();

        stage = 'Backspace makes an item a paragraph, and a second joins it back, as in Word';
        // At an item's start the first Backspace makes the item a paragraph between the list's two
        // halves; the second joins it to the item before.
        const parted = (before, text) =>
            listed.replace(
                '\\item{Oars}\n\\item{Rope}',
                `\\item{${before}}}\n\n${text}\n\n\\list{\\item{Rope}`,
            );
        await clickPage(0, 2, 1.1);
        await b.key('End');
        await b.key('Enter');
        await until(opened);
        await ready();
        await b.key('Backspace');
        await until(parted('Oars', '\\blankline'));
        await ready();
        await b.key('Backspace');
        await until(listed);
        await ready();
        // Enter inside "Oars" splits the item, the caret at the new item's start; Backspace there
        // makes "rs" a paragraph, and a second joins it back.
        await b.key('ArrowLeft');
        await b.key('ArrowLeft');
        await b.key('Enter');
        await until(listed.replace('\\item{Oars}', '\\item{Oa}\n\\item{rs}'));
        await ready();
        await b.key('Backspace');
        await until(parted('Oa', 'rs'));
        await ready();
        await b.key('Backspace');
        await until(listed);
        await ready();
        await undoTo(listed);
        await ready();

        stage = 'Arrows cross from one item to the next and back';
        // Right at "Oars"'s end stands at "Rope"'s start (past the marker), where Backspace makes
        // "Rope" a paragraph and a second joins it to "Oars", as in Word; Down from "Oars" reaches
        // "Rope" and Up from "Rope" comes back to "Oars".
        await clickPage(0, 2, 1.1);
        await b.key('End');
        await b.key('ArrowRight');
        await b.key('Backspace');
        await until(listed.replace('\\item{Oars}\n\\item{Rope}}', '\\item{Oars}}\n\nRope'));
        await ready();
        await b.key('Backspace');
        await until(listed.replace('\\item{Oars}\n\\item{Rope}', '\\item{OarsRope}'));
        await ready();
        await undoTo(listed);
        await ready();
        await clickPage(0, 2, 1.1);
        await b.key('End');
        await b.key('ArrowDown');
        await b.key('End');
        await b.type('s');
        await until(listed.replace('\\item{Rope}', '\\item{Ropes}'));
        await ready();
        await b.key('ArrowUp');
        await b.key('Home');
        await b.type('O');
        await until(listed.replace('\\item{Oars}\n\\item{Rope}', '\\item{OOars}\n\\item{Ropes}'));
        await ready();
        await undoTo(listed);
        await ready();

        stage = 'End before a line-final inline picture lands after it, Home before a first one';
        const picture = '\\group(width: 0.15in, height: 0.15in, alt: "Dot"){\\dot}';
        const pictured = blank.replace(
            '\\paginate(text){}',
            '\\artwork(dot){\\rectangle(x: 0in, y: 0in, width: 0.15in, height: 0.15in)}\n' +
                `\\paginate(text){${picture} Lead ${picture}\\newline()Next}`,
        );
        await open('picture.litryn', pictured);
        await ready();
        // A click on "Lead" places the caret in the line (one inside a dot, where no glyph stands,
        // would choose it, EDITOR_APP "One tool for text and objects"). End puts the caret after the
        // last picture, so Backspace removes that picture; Home puts it before the first, so Delete
        // removes that one. Each undone.
        await clickPage(0, 1.35, 1.1);
        await b.key('End');
        await b.key('Backspace');
        await until(pictured.replace(`Lead ${picture}\\newline`, 'Lead \\newline'));
        await ready();
        await undoTo(pictured);
        await ready();
        await clickPage(0, 1.35, 1.1);
        await b.key('Home');
        await b.key('Delete');
        await until(pictured.replace(`{${picture} Lead`, '{Lead'));
        await ready();
        await undoTo(pictured);
        await ready();
        // Shift+Home from after the last picture selects the whole line, both pictures in it (a
        // selection across their targets), and Backspace removes it, the line break kept.
        await clickPage(0, 1.35, 1.1);
        await b.key('End');
        await b.key('Home', ['Shift']);
        await b.wait(() =>
            b.evaluate(
                `(()=>{const s=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection;return !!s&&!s.collapsed&&s.anchorTarget!==s.focusTarget;})()`,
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
        await clickPage(0, 1.35, 1.1);
        await b.key('End');
        await b.type('Zed');
        await until(edged.replace(`Lead ${picture}}`, `Lead ${picture}Zed}`));
        await ready();
        await undoTo(edged);
        await ready();
        await clickPage(0, 1.35, 1.1);
        await b.key('Home');
        await b.type('Ab');
        await until(edged.replace(`{${picture} Lead`, `{Ab${picture} Lead`));
        await ready();
        await undoTo(edged);
        await ready();

        stage = 'a paragraph-final page number has a caret after it; Enter after and before it';
        // A field in text is one object of its paragraph: End lands after it, typing there ends
        // its name with an empty body first, Enter there writes a paragraph after it, and Enter
        // at its start splits its paragraph before it.
        const numbered = blank.replace(
            '\\paginate(text){}',
            '\\paginate(text){Page \\page-number}',
        );
        await open('numbered.litryn', numbered);
        await ready();
        await clickPage(0, 1.6, 1.1);
        await b.key('End');
        await b.type('Z');
        await until(numbered.replace('\\page-number}', '\\page-number()Z}'));
        await ready();
        await undoTo(numbered);
        await ready();
        await clickPage(0, 1.6, 1.1);
        await b.key('End');
        await b.key('Enter');
        await until(numbered.replace('\\page-number}', '\\page-number\n\n\\blankline}'));
        await ready();
        await undoTo(numbered);
        await ready();
        await clickPage(0, 1.6, 1.1);
        await b.key('End');
        await b.key('ArrowLeft');
        await b.key('Enter');
        await until(numbered.replace('Page \\page-number', 'Page \n\n\\page-number'));
        await ready();

        stage = 'Backspace before a page number starting its paragraph joins it to the one before';
        // A join from the object's edge, as from a Text's, giving the bytes back: the caret stays
        // before the object.
        await b.key('Backspace');
        await until(numbered);
        await ready();
        await b.type('X');
        await until(numbered.replace('Page \\page-number', 'Page X\\page-number'));
        await ready();

        stage = "Enter at a paragraph's start keeps the caret at its text";
        await b.key('Home');
        await b.key('Enter');
        await until(numbered.replace('Page \\page-number', '\\blankline\n\nPage X\\page-number'));
        await ready();
        await b.type('Y');
        await until(numbered.replace('Page \\page-number', '\\blankline\n\nYPage X\\page-number'));
        await ready();
        await undoTo(numbered);
        await ready();

        const noted = inStory('Oars and\\footnote{Wet.} rope.');
        await open('noted.litryn', noted);
        await ready();
        stage = 'Enter at the very start keeps the first footnote with its paragraph';
        await clickPage(0, 1.6, 1.1);
        await b.key('Home');
        await b.key('Enter');
        await until(noted.replace('Oars', '\\blankline\n\nOars'));
        await ready();
        await b.type('X');
        await until(noted.replace('Oars', '\\blankline\n\nXOars'));
        await ready();
        await undoTo(noted);
        await ready();

        stage = "Enter over a selection holding a note's mark breaks the paragraph there";
        // Shift+End from inside the text selects across the mark (its own target) to the line's
        // end: Enter deletes the selection, the mark with its note, and leaves an empty paragraph
        // after the rest; one Undo restores every byte.
        await clickPage(0, 1.6, 1.1);
        await b.key('Home');
        for (let i = 0; i < 4; i++) await b.key('ArrowRight');
        await b.key('End', ['Shift']);
        await b.wait(() =>
            b.evaluate(
                `(()=>{const s=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection;return !!s&&!s.collapsed&&s.anchorTarget!==s.focusTarget;})()`,
            ),
        );
        await b.key('Enter');
        await until(noted.replace('Oars and\\footnote{Wet.} rope.', 'Oars\n\n\\blankline'));
        await ready();
        await undoTo(noted);
        await ready();

        stage = "Enter over a selection holding a note's mark in an item splits the item there";
        // The same selection in a list item's text: it goes, and the item's rule leaves an empty
        // item after the rest.
        const itemNoted = inStory('\\list{\\item{Oars and\\footnote{Wet.} rope.}}');
        await open('item-noted.litryn', itemNoted);
        await ready();
        // The item's text stands right of its marker, as in the list stage above.
        await clickPage(0, 2, 1.1);
        await b.key('Home');
        for (let i = 0; i < 4; i++) await b.key('ArrowRight');
        await b.key('End', ['Shift']);
        await b.wait(() =>
            b.evaluate(
                `(()=>{const s=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection;return !!s&&!s.collapsed&&s.anchorTarget!==s.focusTarget;})()`,
            ),
        );
        await b.key('Enter');
        await until(
            itemNoted.replace('\\item{Oars and\\footnote{Wet.} rope.}', '\\item{Oars}\n\\item{}'),
        );
        await ready();
        await undoTo(itemNoted);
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
        await clickPage(0, 1.6, 1.1);
        await b.key('ArrowDown', ['Shift']);
        // The focus on the next line, still in the anchor's Text.
        await b.wait(() =>
            b.evaluate(
                `(()=>{const s=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection;return !!s&&!s.collapsed&&s.anchorTarget===s.focusTarget;})()`,
            ),
        );
        await b.key('End', ['Shift']);
        await b.wait(() =>
            b.evaluate(
                `(()=>{const s=document.querySelector(${jsHook('preview.frame')}).contentWindow.litrynPreview.selectionState().nativeSelection;return !!s&&!s.collapsed&&s.anchorTarget!==s.focusTarget;})()`,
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
            await b.wait(() =>
                b.evaluate(`!document.querySelector(${jsHook('preview.empty')}).hidden`),
            );
            assert.equal((await state()).cursor, 0);
        }

        stage = 'New from an empty document finds the real owner';
        await click(hook('start.new'));
        await click(hook('new.create'));
        await until(blank);
        await b.wait(() => preview(`?.selectionState().story==='text'`));
        await b.type('Q');
        await until(inStory('Q'));

        stage = 'each starter finds a real owner from its own structure';
        for (const [starter, owner] of [
            ['report', 'report'],
            ['fixed-page', '@notice'],
            ['editorial', '@title'],
        ]) {
            const bytes = await fs.readFile(`examples/starters/${starter}.litryn`, 'utf8');
            await click(hook('file.new'));
            await click(hookKey('new.starter', starter));
            await until(bytes);
            await b.wait(() => preview(`?.selectionState().story===${JSON.stringify(owner)}`));
            await b.type('X');
            await b.wait(async () => (await source()).length === bytes.length + 1);
            await ready();
            const typed = await source();
            assert.equal(typed.replace('X', ''), bytes, `${starter}: one character, nothing else`);
            const at = typed.indexOf('X');
            // A frame's own text is the story `@` and the frame's id.
            const opened = Math.max(
                typed.lastIndexOf(`\\paginate(${owner}`, at),
                typed.lastIndexOf(`\\frame(${owner.slice(1)}`, at),
            );
            assert(opened >= 0 && typed.indexOf('}', at) > at, `${starter}: inside ${owner}`);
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

        stage =
            "an id-less frame's selection is dropped when an id-less frame is written before it";
        // The caption's frame has no id: it is `@frame1`, numbered among the id-less frames in
        // source order. A frame written before it in Source makes the new one `@frame1`, so the
        // selection is dropped, as a `#N` one is, never moved to the new frame.
        const pressed = () =>
            b.evaluate(
                `[...document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelectorAll('[data-publishing-frame][aria-pressed="true"]')].map(e=>e.dataset.publishingFrame)`,
            );
        const chosenFrame = () =>
            b.evaluate(
                `document.querySelector(${jsHook('properties.object', ':not([hidden])')})?.dataset.testKey??''`,
            );
        await click(hook('tool.select'));
        await b.wait(() =>
            b.evaluate(
                `!!document.querySelector(${jsHook('preview.frame')}).contentDocument.querySelector('[data-publishing-frame="@frame1"]')`,
            ),
        );
        await clickPage(0, 3, 7.6);
        await b.wait(async () => (await pressed()).join() === '@frame1');
        // An object's Properties load when one is first selected.
        await b.wait(async () => (await chosenFrame()) === '@frame1');
        const captionFrame = framed.indexOf('\\frame(x: 0.75in, y: 7.2in');
        assert(captionFrame > 0);
        const credit = '\\frame(x:0.75in,y:8.1in,width:4.5in,height:0.5in){Credit} ';
        await openSourcePane(b);
        await caretAtOffset(b, captionFrame);
        await b.type(credit);
        await until(framed.slice(0, captionFrame) + credit + framed.slice(captionFrame));
        await b.wait(
            async () => (await pressed()).length === 0 && (await chosenFrame()) !== '@frame1',
        );
        await undoTo(framed);
        await click(hook('tool.text'));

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
