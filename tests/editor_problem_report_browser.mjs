// Help › Report a Problem (docs/EDITOR_APP.md "Problem reports"): the editor records the person's
// actions on the page by their logical targets, and the report it saves (an action file,
// tests/editor_actions.mjs) holds the source they started from, the actions and the source at
// the end. Replaying the saved file on a fresh document reaches the saved end source exactly.
//
// argv: worker browser route
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { withEditorBrowser } from './editor_browser_driver.mjs';
import { hook, jsHook } from './editor_hooks.mjs';
import {
    checkFile,
    describe,
    observe,
    perform,
    placeOf,
    places,
    settle,
} from './editor_actions.mjs';

const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
const app =
    route === 'wasm'
        ? await launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS)
        : await launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS,
              inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
              family: 'Tinos',
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
              ),
          });
const example = 'column-balance';
const original = await fs.readFile(`examples/${example}.litryn`);

try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1280, 800);
        await b.navigate(app.url);
        await b.wait(() =>
            b
                .evaluate(
                    `!!document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview`,
                )
                .catch(() => false),
        );
        await b.evaluate('window.confirm=()=>true');
        const source = async () => (await observe(b, { source: true })).source;
        const open = async (name, bytes) => {
            const file = path.join(b.downloadDir, name);
            await fs.writeFile(file, bytes);
            await b.files(hook('file.open-input'), [file]);
            const want = Buffer.from(bytes).toString('base64');
            await b.wait(async () => {
                const o = await observe(b, { source: true });
                return o.source === want && o.preview === 'current' && o.active;
            });
            return settle(b);
        };
        // Performs each action through real input, settled after each.
        const act = async (list, reveal = false) => {
            for (const a of list) {
                assert(await perform(b, a, reveal), `Performed: ${describe(a)}`);
                await settle(b);
            }
        };

        let o = await open(`${example}.litryn`, original);
        const visible = (await places(b, [...Array(Math.min(o.stops, 400)).keys()])).filter(
            (p) => p?.visible,
        );
        assert(visible.length > 40, 'The first page shows caret stops');
        const at = (k) => placeOf(visible[k]);
        const performed = [
            { click: at(20) },
            { type: 'Report ' },
            { key: 'ArrowLeft' },
            { key: 'ArrowLeft', with: ['Shift'] },
            { key: 'ArrowLeft', with: ['Shift'] },
            { key: 'Backspace' },
            { paste: 'pasted' },
            { click: at(30), count: 2 },
            { type: 'W' },
            { command: 'edit.undo', menu: 'menu.edit', test: 'edit.undo' },
            { key: 'y', with: ['Control'] },
            { key: 'Enter' },
        ];
        await act(performed);
        const end = await source();
        assert.notEqual(end, original.toString('base64'), 'The actions changed the source');

        // Help › Report a Problem saves the report as a download.
        const before = new Set(await fs.readdir(b.downloadDir));
        await b.clickElement(hook('menu.help'));
        await b.clickElement(hook('help.report-problem'));
        let saved = null;
        await b.wait(async () => {
            const names = (await fs.readdir(b.downloadDir)).filter(
                (n) => !before.has(n) && /^litryn-problem-.*\.json$/.test(n),
            );
            if (!names.length) return false;
            try {
                saved = JSON.parse(await fs.readFile(path.join(b.downloadDir, names[0]), 'utf8'));
                return true;
            } catch {
                return false;
            }
        });
        const started = checkFile(saved);
        assert.deepEqual(started, original, 'The report holds the source the actions started from');
        assert.equal(saved.end.source, end, 'The report holds the source it was saved at');
        assert.equal(saved.route, route, 'The report names its route');
        const kinds = saved.actions.map((a) =>
            Object.keys(a).find((k) => k !== 'with' && k !== 'count'),
        );
        for (const kind of ['click', 'type', 'key', 'paste', 'command'])
            assert(
                kinds.includes(kind),
                `The report records a ${kind}: ${JSON.stringify(saved.actions)}`,
            );
        assert(
            saved.actions.some((a) => a.click && a.count === 2),
            'A double click is one action with its count',
        );

        // The report replayed on a fresh copy of its source reaches its end source exactly.
        await open(saved.document.name, started);
        await act(saved.actions, true);
        assert.equal(await source(), saved.end.source, 'The replay ends at the saved source');
        console.log(
            `PASS ${saved.actions.length} recorded actions replay to the saved source (${browser}, ${route}): ` +
                saved.actions.map(describe).join('; '),
        );
    });
} finally {
    await app.close();
}
