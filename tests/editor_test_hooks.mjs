// The journeys' test hooks (tests/editor_hooks.mjs) against the built editor app:
//   - every hook a journey names exists in the app, statically in index.html or written by its
//     code (`dataset.test = '…'`), and static hooks are unique;
//   - no journey finds a control by a raw id, an app class or a command attribute;
//   - the hook map (tests/editor_hook_map.json) names every hook the app has, every kept hook it
//     names exists, and no journey names a merged or retired hook once the app no longer has it
//     (docs/EDITOR_APP.md, Testing).
// Usage: node tests/editor_test_hooks.mjs [worker], with LITRYN_EDITOR_ASSETS naming the built
// app (the worker argument is accepted for the smoke-test convention and unused).
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const assets = path.resolve(process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app');
const html = fs.readFileSync(path.join(assets, 'index.html'), 'utf8');
// The minified bundle: app.js and the chunks its parts load on first use.
const app = fs
    .readdirSync(assets)
    .filter((name) => name === 'app.js' || /^chunk-.*\.js$/.test(name))
    .map((name) => fs.readFileSync(path.join(assets, name), 'utf8'))
    .join('\n');
const css = fs.readFileSync(path.join(assets, 'style.css'), 'utf8');

const NAME = /^[a-z][a-z0-9-]*(\.[a-z0-9][a-z0-9-]*)+$/;
const staticHooks = [...html.matchAll(/\bdata-test="([^"]*)"/g)].map((m) => m[1]);
const duplicates = staticHooks.filter((h, k) => staticHooks.indexOf(h) !== k);
assert.deepEqual(duplicates, [], 'Static test hooks are unique');
// Hooks the app's code writes: `element.dataset.test = '…'`, or data-test in markup it builds.
const dynamicHooks = [
    ...[...app.matchAll(/\.dataset\.test\s*=\s*(['"`])([^'"`$]*)\1/g)].map((m) => m[2]),
    ...[...app.matchAll(/\bdata-test=\\?"([^"\\]*)\\?"/g)].map((m) => m[1]),
    // Kit controls take their hook as an option: { test: '…' } (kit.ts); command specs name their
    // menu item's hook as { menuTest: '…' }.
    ...[
        ...app.matchAll(
            /\b(?:test|closeTest|rowTest|resetTest|menuTest|detailTest|enabledTest):\s*(['"])([a-z][a-z0-9-]*\.[a-z0-9.-]+)\1/g,
        ),
    ].map((m) => m[2]),
];
const hooks = new Set([...staticHooks, ...dynamicHooks]);
for (const h of hooks) assert.match(h, NAME, `Hook name ${h} is area.action`);

// The journeys and their shared browser helpers. The publishing SDK's sample host page
// (publishing_*_browser) is not the editor and keeps its own ids.
const tests = path.join(root, 'tests');
const journeys = fs
    .readdirSync(tests)
    .filter(
        (f) => (/_browser\.mjs$/.test(f) || /journey.*\.mjs$/.test(f)) && !/^publishing_/.test(f),
    )
    .concat(['editor_browser_driver.mjs', 'editor_recovery_browser_controls.mjs'])
    .filter((f, k, all) => all.indexOf(f) === k && fs.existsSync(path.join(tests, f)));
assert(journeys.length > 60, 'Journeys found');

// Raw selectors that name an editor control.
const ids = new Set([
    ...[...html.matchAll(/\bid="([^"]+)"/g)].map((m) => m[1]),
    ...[...app.matchAll(/\.id\s*=\s*(['"`])([a-z][a-z0-9-]*)\1/g)].map((m) => m[2]),
]);
// The app's own classes (its stylesheet's and those its code writes), less CodeMirror's.
const classes = new Set(
    [
        // Not in comments or url(): `style.css.map`, `inter-latin-400-normal.woff2`.
        ...[
            ...css.replace(/\/\*[\s\S]*?\*\/|url\([^)]*\)/g, '').matchAll(/\.([a-z][a-z0-9-]*)/g),
        ].map((m) => m[1]),
        ...[...html.matchAll(/\bclass="([^"]+)"/g)].flatMap((m) => m[1].split(/\s+/)),
        ...[...app.matchAll(/\.className\s*=\s*(['"`])([a-z][a-z0-9 -]*)\1/g)].flatMap((m) =>
            m[2].split(' '),
        ),
    ].filter((c) => c && !c.startsWith('cm-')),
);
// Classes the native document inside the preview frame also writes: the journeys read the
// rendered page by them (svg.page), which is output, not chrome.
for (const output of ['page', 'paper']) classes.delete(output);
// A class in a selector: after a selector boundary, alone or on a tag name (not a member access).
const TAGS =
    'a|aside|button|details|dialog|div|fieldset|footer|form|header|input|label|li|main|nav|ol|p|section|select|small|span|strong|summary|ul';
const CLASS = new RegExp(`(?<=^|[\\s'"\`(>,~+:])(?:${TAGS})?\\.([a-z][a-z0-9-]*)(?![\\w(-])`, 'g');
const failures = [];
for (const file of journeys) {
    const text = fs.readFileSync(path.join(tests, file), 'utf8');
    const lines = text.split('\n');
    lines.forEach((line, k) => {
        const where = `${file}:${k + 1}`;
        if (/^\s*\/\//.test(line)) return;
        // A check that a removed command has no control may name its command attribute.
        if (/^\s*\/\/ Absent control:/.test(lines[k - 1] ?? '')) return;
        for (const m of line.matchAll(/\b(hook|jsHook|hookKey|fieldControl)\(([^)]*)/g)) {
            const literal = /^\s*'([^']*)'/.exec(m[2]);
            if (!literal) failures.push(`${where}: ${m[1]}() takes a literal hook name`);
            else if (!hooks.has(literal[1]))
                failures.push(`${where}: no hook ${literal[1]} in the built app`);
        }
        for (const m of line.matchAll(/(?<![\w&$-])#([a-z][a-z0-9-]*)(?![\w-])/g))
            if (ids.has(m[1])) failures.push(`${where}: raw id #${m[1]}`);
        // An id built from parts: '#layers-group-' + name, `#document-${field}`.
        for (const m of line.matchAll(/(?<![\w&$-])#([a-z][a-z0-9-]*-)(?:\$\{|['"`]\s*\+)/g))
            if ([...ids].some((id) => id.startsWith(m[1])))
                failures.push(`${where}: raw id built from #${m[1]}`);
        // ARIA references (aria-labelledby, label for) are ids by definition; a literal is not.
        for (const m of line.matchAll(/\bdocument\.getElementById\((?=\s*['"`])/g))
            failures.push(`${where}: getElementById ${line.slice(m.index, m.index + 40)}`);
        for (const m of line.matchAll(
            /(?<![\]}])\[(data-command|data-menu-command|data-source-pane|aria-controls)\b/g,
        ))
            failures.push(`${where}: raw [${m[1]}] selector`);
        for (const m of line.matchAll(CLASS))
            if (classes.has(m[1])) failures.push(`${where}: raw class .${m[1]}`);
    });
}
assert.deepEqual(failures, [], 'Journeys find controls through test hooks');

// The hook map: each hook's fate in the workspace rebuild. A merged or retired hook the app still
// has is yet to change; once the app lacks it, no journey may name it.
const map = JSON.parse(fs.readFileSync(path.join(tests, 'editor_hook_map.json'), 'utf8'));
const mapFailures = [];
for (const h of hooks)
    if (!map.hooks[h])
        mapFailures.push(
            `${h}: an app hook missing from tests/editor_hook_map.json (add its fate)`,
        );
const gone = (entry, h) => entry.fate !== 'kept' && !hooks.has(h);
for (const [h, entry] of Object.entries(map.hooks)) {
    assert.match(entry.fate, /^(kept|merged|retired)$/, `${h} has a fate`);
    if (entry.fate === 'kept' && !hooks.has(h))
        mapFailures.push(`${h}: kept in the hook map but not in the built app`);
}
for (const file of journeys) {
    const text = fs.readFileSync(path.join(tests, file), 'utf8');
    for (const m of text.matchAll(
        /\b(?:hook|jsHook|hookKey|jsHookKey|fieldControl)\(\s*'([^']*)'/g,
    )) {
        const entry = map.hooks[m[1]];
        if (entry && gone(entry, m[1]))
            mapFailures.push(
                `${file}: names ${m[1]}, ${entry.fate}` +
                    (entry.into ? ` (use ${entry.into})` : ` (${entry.place})`),
            );
    }
}
assert.deepEqual(mapFailures, [], 'The hook map matches the app and the journeys');
console.log(
    JSON.stringify({
        hooks: hooks.size,
        static: staticHooks.length,
        dynamic: dynamicHooks.length,
        journeys: journeys.length,
        mapped: Object.keys(map.hooks).length,
        changed: Object.entries(map.hooks).filter(([h, e]) => gone(e, h)).length,
    }),
);
