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
    new URL('../apps/editor/src/source_editor.ts', import.meta.url),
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
    'dependencies.json',
    'LICENSES.txt',
    'project-assets.json',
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
for (const file of files)
    assert.deepEqual(
        await fs.readFile(`${outputs[0]}/${file}`),
        await fs.readFile(`${outputs[1]}/${file}`),
        file + ' deterministic',
    );
const manifest = JSON.parse(await fs.readFile(`${outputs[0]}/dependencies.json`, 'utf8'));
assert(manifest.dependencies.length >= 10);
assert.equal(
    JSON.parse(await fs.readFile(`${outputs[0]}/manifest.json`, 'utf8')).nativePaintReuse,
    'current-metadata-v1',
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
for (const script of ['service.mjs', 'start.mjs'])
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
const names = execFileSync('git', ['ls-files', '-z', 'src', 'include', 'cli', 'dependencies'], {
    encoding: 'utf8',
})
    .split('\0')
    .filter((name) =>
        /^(?:src\/.*\.(?:c|h|inc)|include\/.*\.h|cli\/.*\.[ch]|dependencies\/.*(?:\.(?:c|h|cc|hh|inc)|(?:manifest|MANIFEST).*\.json))$/.test(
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
const projectAssets = JSON.parse(await fs.readFile(`${outputs[0]}/project-assets.json`, 'utf8'));
assert.equal(projectAssets.version, 1);
assert.equal(projectAssets.fonts.length, 4);
for (const [i, face] of ['Regular', 'Bold', 'Italic', 'BoldItalic'].entries()) {
    const originalFont = await fs.readFile(`tests/fonts/tinos/Tinos-${face}.ttf`),
        entry = projectAssets.fonts[i];
    assert.equal(entry.name, `Tinos-${face}.ttf`);
    assert.deepEqual(Buffer.from(entry.bytes, 'base64'), originalFont);
    assert.equal(entry.sha256, createHash('sha256').update(originalFont).digest('hex'));
}
assert.deepEqual(
    Buffer.from(projectAssets.license.bytes, 'base64'),
    await fs.readFile('tests/fonts/tinos/OFL.txt'),
);
console.log(
    `PASS independent layout input identity (${names.length} files) and exact licensed portable font assets`,
);
