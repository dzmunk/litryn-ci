// The browser app reads a catalogue family's faces the first time a document names it (LANGUAGE
// "Font catalogue"): nothing is fetched before; a document with code fetches the code face alone;
// opening the Font catalogue example fetches the faces of the five families it names and no other,
// and composes with no missing font; Edit Style's font
// lists offer the catalogue's families beside the document's, and choosing Crimson Pro writes it
// and fetches its faces alone. A family that cannot be fetched leaves its text a missing font,
// without a reload; back online the engine asks again and the page renders in it, the source
// unchanged. The project it downloads carries the faces its document names, and opens on a
// computer that cannot fetch them composed in those faces.
//
//   node tests/editor_font_catalogue_browser.mjs <worker> <browser> wasm
import fs from 'node:fs';
import path from 'node:path';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    check,
    clickExample,
    openEditStyle,
    setStyleField,
    styleField,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { fieldControl, hook } from './editor_hooks.mjs';
import { decodeProject } from '../apps/editor/host/project.mjs';

const [, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
check(route === 'wasm', 'Catalogue faces are fetched on the browser-engine route');
const app = await launchBrowserEditor(path.resolve(process.env.LITRYN_BROWSER_ASSETS));
const catalogue = JSON.parse(fs.readFileSync('dependencies/fonts/catalogue.json', 'utf8'));
// The catalogue faces fetched, by the served file's stem (`catalogue-EBGaramond-Variable`).
const facesAsked = () => [
    ...new Set(
        app.requested
            .filter((name) => name.startsWith('catalogue-'))
            .map((name) => name.split('.')[0]),
    ),
];
const stems = (...families) =>
    catalogue.families
        .filter((family) => families.includes(family.family))
        .flatMap((family) => family.faces.map((face) => 'catalogue-' + face.file.split('.')[0]));
const same = (a, b) => JSON.stringify([...a].sort()) === JSON.stringify([...b].sort());
let carried, projectFile, project;
const timings = {};
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `performance.getEntriesByName('litryn-editable').length > 0`,
                );
            } catch {
                return false; // the page redirects once to its own path while loading
            }
        });
        const state = () => b.evaluate(`fetch('state').then((r) => r.json())`);
        const settled = async (test) => {
            let last;
            await b.wait(async () => {
                last = await state();
                return test(last);
            });
            return last;
        };
        await b.evaluate(`(() => { window.confirm = () => true; window.litrynLoaded = true; })()`);
        const fonts = (await state()).policies.fonts;
        check(
            fonts.filter((f) => f.kind !== 'fallback').length === 13 &&
                fonts.filter((f) => f.kind === 'fallback').length === 35 &&
                fonts.some((f) => f.family === 'EB Garamond' && f.kind === 'text'),
            'The release lists its catalogue families',
        );
        check(!facesAsked().length, 'No catalogue face is fetched before a document names one');
        // Code reads the release's code face, which no setting names: its faces and no other.
        const started = await state();
        const code = path.join(b.downloadDir, 'code.litryn');
        fs.writeFileSync(code, '\\paginate(t){Run \\verb{make}.}\n');
        const tCode = Date.now();
        await b.files(hook('file.open-input'), [code]);
        const coded = await settled(
            (s) => s.document !== started.document && s.preview === 'current' && s.phase === 0,
        );
        check(
            !coded.problems.length && same(facesAsked(), stems('JetBrains Mono')),
            `Opening a document with code fetches the code face alone: ${facesAsked()}`,
        );

        await b.clickElement(hook('menu.file'));
        await b.clickElement(hook('file.examples'));
        const tExample = Date.now();
        await clickExample(b, 'Font catalogue');
        // The code document's state is current too: the example's is a document of its own.
        const opened = await settled(
            (s) => s.document !== coded.document && s.preview === 'current' && s.phase === 0,
        );
        console.log(`TIMING cold code ${tExample - tCode} ms, example current ${Date.now() - tExample} ms`);
        const named = [
            'EB Garamond',
            'Literata',
            'Source Sans 3',
            'JetBrains Mono',
            'Latin Modern Math',
        ];
        check(
            same(facesAsked(), stems(...named)),
            `The faces of the five families named are fetched, and no other: ${facesAsked()}`,
        );
        check(!opened.problems.length, 'The example composes with no problem');

        // Edit Style shows the document's style first, as Document; it offers the catalogue beside
        // the document's families, and Crimson Pro is fetched when chosen, and only then.
        await openEditStyle(b, '#document');
        check(
            await b.evaluate(
                `(()=>{const o=document.querySelector(${JSON.stringify(fieldControl('edit-style.style'))}).options[0];return o.value==='#document'&&o.textContent==='Document'})()`,
            ),
            'Edit Style lists the document style first, as Document',
        );
        const offered = (name) =>
            b.evaluate(
                `[...document.getElementById(document.querySelector(${JSON.stringify(styleField(name))}).getAttribute('list')).options].map((o) => o.value)`,
            );
        await b.wait(async () => (await offered('font-family')).includes('Crimson Pro'));
        const families = await offered('font-family');
        check(
            families.includes('Tinos') &&
                fonts.every((f) => families.includes(f.family) === (f.kind !== 'maths')),
            'Font family lists the document family and every text, sans and mono family',
        );
        const maths = await offered('math-font');
        check(
            ['STIX Two Math', 'Libertinus Math', 'Fira Math', 'Latin Modern Math'].every((f) =>
                maths.includes(f),
            ),
            'Maths font lists the release maths face and the catalogue maths families',
        );
        await setStyleField(b, 'font-family', 'Crimson Pro');
        const crimson = await settled(
            (s) => s.revision !== opened.revision && s.preview === 'current' && s.phase === 0,
        );
        const source = await b.evaluate(`fetch('source').then((r) => r.text())`);
        check(
            crimson.problems.length === 0 &&
                same(facesAsked(), stems(...named, 'Crimson Pro')) &&
                /\\document\(font-family: "Crimson Pro",/.test(source),
            'Crimson Pro is written, fetched and composes',
        );

        // Inter cannot be fetched: its text is a missing font until it can be.
        app.unreachable(/^catalogue-Inter/);
        await setStyleField(b, 'font-family', 'Inter');
        const offline = await settled((s) => s.revision !== crimson.revision && s.phase !== 0);
        check(
            facesAsked().some((stem) => stem.startsWith('catalogue-Inter')),
            'Inter was asked for when named',
        );
        app.unreachable(null);
        await b.evaluate(`window.dispatchEvent(new Event('online'))`);
        const online = await settled((s) => s.preview === 'current' && s.phase === 0);
        check(online.revision === offline.revision, 'Inter arrives without a source change');
        check(!online.problems.length, 'Inter composes once fetched');
        check(await b.evaluate('window.litrynLoaded === true'), 'The page was not reloaded');

        // The project carries the faces its document uses, with their families' versions.
        // Edit Style closes first: it is modal.
        await b.key('Escape');
        await b.wait(() =>
            b.evaluate(
                `document.querySelector(${JSON.stringify(hook('edit-style.dialog'))})?.open !== true`,
            ),
        );
        await b.reveal(hook('file.save-project'));
        const saving = performance.now();
        await b.clickElement(hook('file.save-project'));
        await b
            .wait(async () => {
                const name = fs
                    .readdirSync(b.downloadDir)
                    .find((n) => n.endsWith('.litryn-project'));
                if (!name) return false;
                try {
                    carried = await decodeProject(fs.readFileSync(path.join(b.downloadDir, name)));
                    projectFile = path.join(b.downloadDir, name);
                    return true;
                } catch {
                    return false;
                }
            })
            .catch(async (error) => {
                error.message += `; the editor said: ${await b.evaluate(`document.querySelector(${JSON.stringify(hook('status.notice'))})?.textContent`)}`;
                throw error;
            });
        check(
            same(
                carried.catalogue
                    .filter((face) => face.family !== 'STIX Two Math')
                    .map((face) => 'catalogue-' + path.basename(face.path).split('.')[0]),
                stems('Inter', 'Literata', 'Source Sans 3', 'JetBrains Mono', 'Latin Modern Math'),
            ) &&
                carried.catalogue.some(
                    (face) => face.family === 'STIX Two Math' && face.version === '2.13',
                ) &&
                carried.catalogue.every(
                    (face) =>
                        face.family === 'STIX Two Math' ||
                        face.version ===
                            catalogue.families.find((family) => family.family === face.family)
                                .version,
                ),
            'The project carries the faces of each family its document names and the maths face, with versions',
        );
        project = fs.readFileSync(projectFile);
        timings.written = Math.round(performance.now() - saving);
        // TEMP: Open's time from clicking the example to its document current, five times.
        for (let k = 0; k < 5; ++k) {
            const before = await state();
            const again = path.join(b.downloadDir, `code${k}.litryn`);
            fs.writeFileSync(again, '\\paginate(t){Run \\verb{make}.}\n');
            await b.files(hook('file.open-input'), [again]);
            const back = await settled(
                (s) => s.document !== before.document && s.preview === 'current' && s.phase === 0,
            );
            await b.clickElement(hook('menu.file'));
            await b.clickElement(hook('file.examples'));
            const t0 = Date.now();
            await clickExample(b, 'Font catalogue');
            const clicked = Date.now() - t0;
            let left = 0;
            await b.wait(async () => {
                const s = await state();
                if (!left && s.document !== back.document) left = Date.now() - t0;
                return s.document !== back.document && s.preview === 'current' && s.phase === 0;
            });
            console.log(`TIMING warm ${k} click ${clicked} ms, new document ${left} ms, current ${Date.now() - t0} ms`);
        }
    });
    // Another computer that never fetched them, offline for catalogue faces: the project's own
    // faces compose it, nothing fetched.
    const before = app.requested.length;
    app.unreachable(/^catalogue-|^STIXTwoMath-Regular/);
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `performance.getEntriesByName('litryn-editable').length > 0`,
                );
            } catch {
                return false;
            }
        });
        const state = () => b.evaluate(`fetch('state').then((r) => r.json())`);
        const first = await state();
        const file = path.join(b.downloadDir, 'carried.litryn-project');
        fs.writeFileSync(file, project);
        // Opening replaces the starter, which asks first.
        await b.evaluate('window.confirm=()=>true');
        const opening = performance.now();
        await b.files(hook('file.open-input'), [file]);
        let last;
        await b.wait(async () => {
            last = await state();
            return (
                last.document !== first.document && last.preview === 'current' && last.phase === 0
            );
        });
        timings.opened = Math.round(performance.now() - opening);
        check(!last.problems.length, 'The opened project composes in its carried faces');
        check(
            !app.requested.slice(before).some((name) => name.startsWith('catalogue-')),
            `No catalogue face is fetched for the opened project: ${app.requested
                .slice(before)
                .filter((name) => name.startsWith('catalogue-'))
                .join(', ')}`,
        );
    });
    app.unreachable(null);
    console.log(
        `PASS the browser app reads catalogue families on first use (${browser}; a project of ` +
            `${(project.length / 1e6).toFixed(1)} MB written in ${timings.written} ms, opened and ` +
            `composed in ${timings.opened} ms)`,
    );
} finally {
    await app.close();
}
process.exit(0);
