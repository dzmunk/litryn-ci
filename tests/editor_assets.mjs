import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';
import { enableExplicitContext, viewHash } from '../apps/editor/codemirror-context.mjs';
const original = await fs.readFile(
    new URL('../apps/editor/node_modules/@codemirror/view/dist/index.js', import.meta.url),
);
assert.equal(createHash('sha256').update(original).digest('hex'), viewHash);
const modified = enableExplicitContext(original);
assert(modified.includes('(browser.android || view.constructor.EDIT_CONTEXT === true)'));
assert.throws(
    () => enableExplicitContext(Buffer.concat([original, Buffer.from('\n')])),
    /hash mismatch/,
);
const app = await fs.readFile(
    new URL('../apps/editor/src/core/source_state.ts', import.meta.url),
    'utf8',
);
assert(
    !/\b(?:basicSetup|historyKeymap|history)\s*[,({]/.test(app),
    'No widget-owned document history',
);
const files = [
    'app.js',
    'style.css',
    'index.html',
    'icon.svg',
    'dependencies.json',
    'LICENSES.txt',
    'Tinos-Regular.ttf',
    'Tinos-OFL.txt',
    'inter-latin-400-normal.woff2',
    'jetbrains-mono-latin-400-normal.woff2',
];
const testRoot = process.env.LITRYN_TEST_BUILD_ROOT || 'build-validation';
const outputs = [`${testRoot}/editor-assets-a`, `${testRoot}/editor-assets-b`];
for (const out of outputs)
    execFileSync(
        process.execPath,
        [
            'apps/editor/build.mjs',
            out,
            process.argv[2] || 'build-native-edit/litryn_editor_worker',
            process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
        ],
        { stdio: 'pipe' },
    );
// The chunks the app's parts load on first use are content-named, so both builds name the same.
const chunks = async (out) => (await fs.readdir(out)).filter((name) => name.startsWith('chunk-'));
assert.deepEqual(await chunks(outputs[0]), await chunks(outputs[1]), 'chunk names deterministic');
assert((await chunks(outputs[0])).length > 0, 'the app is split');
files.push(...(await chunks(outputs[0])));
for (const file of files)
    assert.deepEqual(
        await fs.readFile(`${outputs[0]}/${file}`),
        await fs.readFile(`${outputs[1]}/${file}`),
        file + ' deterministic',
    );
// Readers loaded when first wanted stay out of the first view's chunk, the one app.js imports
// (docs/EDITOR_APP.md "Loading"): each is a source of another chunk, by the chunks' source maps.
const firstChunk = /from"\.\/(chunk-[A-Z0-9]+\.js)"/.exec(
    await fs.readFile(`${outputs[0]}/app.js`, 'utf8'),
)?.[1];
assert(firstChunk, 'app.js imports the first view chunk');
const sources = async (chunk) =>
    JSON.parse(await fs.readFile(`${outputs[0]}/${chunk}.map`, 'utf8')).sources;
const firstView = await sources(firstChunk);
const parts = await Promise.all(
    (await chunks(outputs[0]))
        .filter((name) => name.endsWith('.js') && name !== firstChunk)
        .map(sources),
);
for (const late of [
    'core/paragraph_reading.ts',
    'core/text_objects_reading.ts',
    'commands/paragraph_settings.ts',
]) {
    const named = (source) => source.endsWith(`apps/editor/src/${late}`);
    assert(!firstView.some(named), `${late} is not in the first view`);
    assert(
        parts.some((list) => list.some(named)),
        `${late} loads as a part`,
    );
}
const manifest = JSON.parse(await fs.readFile(`${outputs[0]}/dependencies.json`, 'utf8'));
assert(manifest.dependencies.length >= 10);
assert.equal(
    JSON.parse(await fs.readFile(`${outputs[0]}/manifest.json`, 'utf8')).nativePaintReuse,
    'current-metadata-v1',
);
// The vendored icons and interface faces are credited with their pinned archives.
for (const vendored of ['lucide', 'inter', 'jetbrains-mono'])
    assert(
        manifest.dependencies.some((d) => d.vendored === 'dependencies/' + vendored),
        vendored + ' credited',
    );
for (const d of manifest.dependencies) {
    assert(d.integrity.startsWith('sha512-'));
    assert(/^[0-9a-f]{64}$/.test(d.licenseSha256));
    assert(d.version);
    assert(d.license);
}
console.log(
    `PASS editor dependency pin/license audit, explicit CodeMirror opt-in rejection, ${files.length} reproducible assets, ${manifest.dependencies.length} installed dependencies`,
);

// Every session route must reach the browser-owned engine: the Service Worker and the page's
// own fetch send only the routes browser/routes.mjs names to it, so an unnamed one is a 404 on
// that route alone. Both must use that one list.
const startup = await fs.readFile('apps/editor/browser/start.mjs', 'utf8');
assert(startup.includes("import { engineFetch } from './engine_fetch.mjs';"));
assert.match(startup, /window\.fetch\s*=\s*engineFetch\(/);
for (const script of ['service.mjs', 'engine_fetch.mjs'])
    assert(
        (await fs.readFile(`apps/editor/browser/${script}`, 'utf8')).includes(
            "import { engineRoute } from './routes.mjs';",
        ),
        `${script} does not use the shared engine routes`,
    );
const serviceRoutes = /\/\^\(([a-z|-]+)\)\$\//
    .exec(await fs.readFile('apps/editor/browser/routes.mjs', 'utf8'))[1]
    .split('|');
const sessionRoutes = new Set(
    [
        ...(await fs.readFile('apps/editor/host/session.mjs', 'utf8')).matchAll(
            /route === '([a-z-]+)'/g,
        ),
    ].map((m) => m[1]),
);
assert(sessionRoutes.size > 20);
for (const route of sessionRoutes)
    assert(serviceRoutes.includes(route), `Browser engine does not route ${route}`);
console.log(`PASS the browser engine routes all ${sessionRoutes.size} session routes`);

// Independently reconstruct the worker's conservative source compatibility ID.
// This is build input association, not a substitute for cross-host layout tests.
const appManifest = JSON.parse(await fs.readFile(`${outputs[0]}/manifest.json`, 'utf8'));
const names = execFileSync(
    'git',
    ['ls-files', '-z', 'src', 'include', 'app', 'cli', 'dependencies'],
    {
        encoding: 'utf8',
    },
)
    .split('\0')
    .filter((name) =>
        /^(?:src\/.*\.(?:c|h|inc)|include\/.*\.h|(?:app|cli)\/.*\.[ch]|dependencies\/.*(?:\.(?:c|h|cc|hh|inc|hyph)|(?:manifest|MANIFEST).*\.json))$/.test(
            name,
        ),
    )
    .sort();
assert(names.length > 1000);
let material = 'litryn-layout-inputs-v1\n';
for (const name of names)
    material +=
        name +
        ':' +
        createHash('sha256')
            .update(await fs.readFile(name))
            .digest('hex') +
        '\n';
assert.equal(
    appManifest.nativeBuild.layoutInputs,
    createHash('sha256').update(material).digest('hex'),
);
// The portable faces and their license are served files, named with their digests.
const digestOf = (bytes) => createHash('sha256').update(bytes).digest('hex');
assert.equal(appManifest.fonts.length, 4);
for (const [i, face] of ['Regular', 'Bold', 'Italic', 'BoldItalic'].entries()) {
    const originalFont = await fs.readFile(`dependencies/fonts/tinos/Tinos-${face}.ttf`),
        entry = appManifest.fonts[i];
    assert.equal(entry.name, `Tinos-${face}.ttf`);
    assert.deepEqual(await fs.readFile(`${outputs[0]}/${entry.name}`), originalFont);
    assert.equal(entry.sha256, digestOf(originalFont));
    assert.equal(appManifest.files[entry.name], entry.sha256);
}
const license = await fs.readFile('dependencies/fonts/tinos/OFL.txt');
assert.deepEqual(appManifest.fontLicense, { name: 'Tinos-OFL.txt', sha256: digestOf(license) });
assert.deepEqual(await fs.readFile(`${outputs[0]}/Tinos-OFL.txt`), license);
console.log(
    `PASS independent layout input identity (${names.length} files) and exact licensed portable font assets`,
);
