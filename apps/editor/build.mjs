import { build, transform } from 'esbuild';
import { VERSION } from './host/protocol_constants.mjs';
import { enableExplicitContext, viewHash } from './codemirror-context.mjs';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';
import { iconModule, vendoredAssets } from './vendored.mjs';
import { manifestInput, nameHashedReferences, writeServedForm } from './served_form.mjs';
import { inspectionAbi } from '../../tools/inspection_abi.mjs';
import { MESSAGES } from './src/messages/catalogue.ts';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const out = path.resolve(process.argv[2] || path.join(root, 'build-editor-app'));
const worker = path.resolve(
    process.argv[3] || path.join(root, 'build-native-edit/litryn_editor_worker'),
);
const inspector = path.resolve(process.argv[4] || path.join(root, 'build-native-inspection-wasm'));
const browser = process.argv.includes('--browser');
// `--compressed-cache DIR` (repeatable): a directory holding an earlier build's compressed copies
// (a kept release, a CI cache), which the served form takes where they are of the same content.
const compressedCaches = process.argv
    .flatMap((arg, at) => (arg === '--compressed-cache' ? [process.argv[at + 1]] : []))
    .map((dir) => {
        if (!dir) throw Error('--compressed-cache needs a directory');
        return path.resolve(dir);
    });
// The release's hyphenation packs (dependencies/hyphenation/manifest.json): the browser engine
// fetches each the first time text in its language hyphenates, as the native worker reads it.
const hyphenation = JSON.parse(
    await fs.readFile(path.join(root, 'dependencies/hyphenation/manifest.json'), 'utf8'),
);
const packs = hyphenation.packs.sort((a, b) => (a.language < b.language ? -1 : 1));
// The release's word lists (dependencies/line-dictionaries/manifest.json, docs/TEXT_COMPOSITION.md
// "Dictionary line breaking"): Thai, Lao, Khmer and Burmese break between the words of their
// script's list, which the engine reads beside the hyphenation packs the first time it is needed.
const wordLists = JSON.parse(
    await fs.readFile(path.join(root, 'dependencies/line-dictionaries/manifest.json'), 'utf8'),
);
// The release's font catalogue (dependencies/fonts/catalogue.json, docs/LANGUAGE.md "Font
// catalogue"): each family's faces, which the browser engine fetches the first time a document
// names the family, as the native worker reads them.
const fontCatalogue = JSON.parse(
    await fs.readFile(path.join(root, 'dependencies/fonts/catalogue.json'), 'utf8'),
);
// The release fallback (dependencies/fonts/fallback.json, docs/LANGUAGE.md "Selection"): the Noto
// families after every list, served like the catalogue's from the font bundle, which
// `tools/font_catalogue.py fetch` writes (LITRYN_FONT_BUNDLE, or its place in the user's cache).
const fallback = JSON.parse(
    await fs.readFile(path.join(root, 'dependencies/fonts/fallback.json'), 'utf8'),
);
const bundle = path.resolve(
    process.env.LITRYN_FONT_BUNDLE ||
        path.join(os.homedir(), '.cache/litryn/font-bundle-' + fallback.bundle),
);
try {
    await fs.access(bundle);
} catch {
    throw Error(
        `The font bundle is not at ${bundle}: run tools/font_catalogue.py fetch, or set LITRYN_FONT_BUNDLE`,
    );
}
const workerBytes = await fs.readFile(browser ? worker.replace(/\.mjs$/, '.wasm') : worker);
const workerModuleSha256 = browser
    ? createHash('sha256')
          .update(await fs.readFile(worker))
          .digest('hex')
    : null;
// Capability markers are exact bytes of the Prettier-formatted app/evaluated_preview.js.
if (
    !workerBytes.includes(Buffer.from('visualMetadata: 1')) ||
    !workerBytes.includes(Buffer.from('window.litrynPreviewInstallation'))
)
    throw Error('Build the native owned-shell-v1 preview before editor assets');
if (
    !workerBytes.includes(Buffer.from('LITRYNU3')) ||
    !workerBytes.includes(Buffer.from('sections: 1'))
)
    throw Error('Build native-sections-v2 app worker before editor assets');
if (!workerBytes.includes(Buffer.from('planReuse:')))
    throw Error('Build native selected-plan-v1 diagnostics before editor assets');
const workerSha256 = createHash('sha256').update(workerBytes).digest('hex');
let nativeBuild = null;
try {
    const identity = JSON.parse(await fs.readFile(worker + '.build.json', 'utf8'));
    if (identity.workerSha256 !== (workerModuleSha256 || workerSha256))
        throw Error('Native build identity does not match worker');
    nativeBuild = identity.configuration;
} catch (error) {
    if (error.code !== 'ENOENT') throw error;
}

const inspection = JSON.parse(
    await fs.readFile(path.join(inspector, 'litryn_inspection.json'), 'utf8'),
);
if (inspection.packet !== 17 || inspection.abi !== inspectionAbi())
    throw Error(`Build matching packet17/ABI${inspectionAbi()} inspection assets first`);
await fs.mkdir(out, { recursive: true });
// The production bundle: minified, split at its dynamic imports into content-named chunks
// (parts a first view does not show load when first opened), with source maps written beside
// the files but not referenced (docs/EDITOR_APP.md, Loading).
const mainModule = path.join(root, 'apps/editor/src/main.ts');
const appOptions = {
    entryPoints: { app: mainModule },
    bundle: true,
    splitting: true,
    minify: true,
    metafile: true,
    chunkNames: 'chunk-[hash]',
    loader: {
        '.litryn': 'text',
        '.png': 'base64',
        '.jpg': 'base64',
        '.tif': 'base64',
        '.pdf': 'base64',
        '.svg': 'base64',
        '.icc': 'base64',
        '.ttf': 'base64',
        '.ttc': 'base64',
    },
    outdir: out,
    // The interface faces tokens.css names are served beside style.css, copied below.
    external: ['*.woff2'],
    format: 'esm',
    target: ['chrome123', 'firefox120'],
    sourcemap: 'external',
    legalComments: 'linked',
    plugins: [
        // `./x.css?text` is the stylesheet's text, minified, which a lazily loaded part (or a
        // development page, the kit's gallery) adopts itself, so the shell's style.css does not
        // carry it (ui/kit/adopt_sheet.ts).
        {
            name: 'stylesheet-text',
            setup(builder) {
                builder.onResolve({ filter: /\.css\?text$/ }, (args) => ({
                    path: path.join(args.resolveDir, args.path.slice(0, -'?text'.length)),
                    namespace: 'stylesheet-text',
                }));
                builder.onLoad({ filter: /.*/, namespace: 'stylesheet-text' }, async (args) => ({
                    contents: (
                        await transform(await fs.readFile(args.path, 'utf8'), {
                            loader: 'css',
                            minify: true,
                            target: ['chrome123', 'firefox120'],
                        })
                    ).code,
                    loader: 'text',
                }));
            },
        },
        {
            name: 'audited-codemirror-context-opt-in',
            setup(builder) {
                builder.onLoad(
                    { filter: /[\\/]@codemirror[\\/]view[\\/]dist[\\/]index\.js$/ },
                    async (args) => ({
                        contents: enableExplicitContext(await fs.readFile(args.path)),
                        loader: 'js',
                    }),
                );
            },
        },
    ],
};
// esbuild puts each module in the chunk of the entries that reach it, so the first view's code
// would fall into one small chunk for each set of lazy parts sharing it, each a request of the
// first load. Every lazy part therefore also imports what main.ts imports (loaded first in any
// case), which keeps the first view in one chunk; a first pass finds the parts and those imports.
const firstPass = (await build({ ...appOptions, write: false, sourcemap: false })).metafile;
// esbuild's metafile names a file relative to the working directory with forward slashes on every
// system; this build names it as an absolute path in the system's own form.
const input = (name) => path.resolve(process.cwd(), name);
const metafileKey = (file) => path.relative(process.cwd(), file).split(path.sep).join('/');
const lazyParts = new Set(
    Object.values(firstPass.outputs)
        .map((output) => output.entryPoint && input(output.entryPoint))
        .filter((entry) => entry && entry !== mainModule),
);
const imports = (file) =>
    (firstPass.inputs[file]?.imports ?? [])
        .filter((imported) => imported.kind === 'import-statement')
        .map((imported) => imported.path);
const firstView = imports(metafileKey(mainModule)).map(input);
// The editor's messages (docs/EDITOR_APP.md, Messages) load with what says them: the catalogue
// keeps those the first view's modules name, by key or by a numbered key's family, and each other
// module brings the rest of its own.
const messages = path.join(root, 'apps/editor/src/messages/catalogue.ts');
const inFirstView = new Set([metafileKey(mainModule)]);
for (const file of inFirstView) for (const imported of imports(file)) inFirstView.add(imported);
const named = (text) => {
    const found = (pattern) => new Set([...text.matchAll(pattern)].map(([, name]) => name));
    const keys = found(/['"]([a-z][a-z0-9.-]*)['"]/g),
        families = found(/`([a-z][a-z.-]*\.)\$\{/g);
    return Object.keys(MESSAGES).filter(
        (key) => keys.has(key) || families.has(key.replace(/[0-9]+$/, '')),
    );
};
const saidIn = new Map(
    await Promise.all(
        Object.keys(firstPass.inputs)
            .filter((file) => file.endsWith('.ts') && input(file) !== messages)
            .map(async (file) => [file, named(await fs.readFile(input(file), 'utf8'))]),
    ),
);
const saidFirst = new Set([...inFirstView].flatMap((file) => saidIn.get(file) ?? []));
const texts = (keys) => JSON.stringify(Object.fromEntries(keys.map((key) => [key, MESSAGES[key]])));
const ownTexts = new Map(
    [...saidIn].flatMap(([file, keys]) => {
        const own = keys.filter((key) => !saidFirst.has(key));
        return own.length ? [[input(file), texts(own)]] : [];
    }),
);
const app = await build({
    ...appOptions,
    plugins: [
        ...appOptions.plugins,
        {
            name: 'one-first-view-chunk',
            setup(builder) {
                builder.onResolve({ filter: /^litryn:first-view$/ }, () => ({
                    path: 'first-view',
                    namespace: 'litryn',
                }));
                builder.onLoad({ filter: /.*/, namespace: 'litryn' }, () => ({
                    contents: firstView.map((file) => `import ${JSON.stringify(file)};`).join('\n'),
                    loader: 'js',
                    resolveDir: root,
                }));
                // A module's own lines keep their numbers: its texts stand before its first one, and
                // the import, which is hoisted, after its last.
                builder.onLoad({ filter: /\.[cm]?[jt]s$/ }, async ({ path: file }) => {
                    if (file === messages)
                        return { contents: `export const MESSAGES = ${texts([...saidFirst])};` };
                    const own = ownTexts.get(file);
                    if (!own && !lazyParts.has(file)) return undefined;
                    const brought =
                        own &&
                        `import { MESSAGES as litrynTexts } from ${JSON.stringify(messages)};` +
                            `Object.assign(litrynTexts, ${own});`;
                    const parts = [brought, await fs.readFile(file, 'utf8')];
                    if (lazyParts.has(file)) parts.push("\nimport 'litryn:first-view';\n");
                    return {
                        contents: parts.join(''),
                        loader: file.endsWith('.ts') ? 'ts' : 'js',
                    };
                });
            },
        },
    ],
});
// The page fetches the first view's chunk with app.js, which would find it only once loaded.
const appOutput = Object.entries(app.metafile.outputs).find(([name]) =>
    /(^|\/)app\.js$/.test(name),
)[1];
const preloads = appOutput.imports
    .filter((imported) => imported.kind === 'import-statement')
    .map((imported) => `<link rel="modulepreload" href="${path.basename(imported.path)}" />`);
const page = await fs.readFile(path.join(root, 'apps/editor/src/index.html'), 'utf8');
const stylePreload = '<link rel="preload" href="style.css" as="style" />';
if (!page.includes(stylePreload)) throw Error('index.html does not preload its stylesheet');
await fs.writeFile(
    path.join(out, 'index.html'),
    page.replace(stylePreload, (line) => [line, ...preloads].join('\n    ')),
);
// The page's icon, named by the page (and the publishing page), so a browser asks for no other.
await fs.copyFile(path.join(root, 'apps/editor/src/icon.svg'), path.join(out, 'icon.svg'));
// The stylesheets main.ts imports (the legacy one, then each component's) bundle to app.css,
// served as the one style.css with its map beside it. A lazily loaded part's stylesheets must
// be among them (main.ts imports them too): loaded with the part, they would apply after it
// painted. esbuild still writes a chunk's stylesheet, which is then not an asset.
const sheets = Object.entries(app.metafile.outputs).filter(([name]) => name.endsWith('.css'));
const shell = new Set(
    Object.keys(sheets.find(([name]) => path.basename(name) === 'app.css')[1].inputs),
);
for (const [name, sheet] of sheets) {
    if (path.basename(name) === 'app.css') continue;
    const missing = Object.keys(sheet.inputs).filter((input) => !shell.has(input));
    if (missing.length)
        throw Error('Import from main.ts the stylesheets of lazily loaded parts: ' + missing);
    await fs.rm(path.join(out, path.basename(name)));
    await fs.rm(path.join(out, path.basename(name) + '.map'));
}
await fs.rename(path.join(out, 'app.css'), path.join(out, 'style.css'));
await fs.rename(path.join(out, 'app.css.map'), path.join(out, 'style.css.map'));
// Chunks of an earlier build in the same directory are not this build's assets.
const outputs = new Set(Object.keys(app.metafile.outputs).map((name) => path.basename(name)));
for (const name of await fs.readdir(out))
    if (/^chunk-/.test(name) && !outputs.has(name.replace(/\.map$/, '')))
        await fs.rm(path.join(out, name));
const lock = JSON.parse(
    await fs.readFile(path.join(root, 'apps/editor/package-lock.json'), 'utf8'),
);
const licenses = [],
    dependencies = [];
for (const [key, entry] of Object.entries(lock.packages).sort()) {
    if (!key) continue;
    const directory = path.join(root, 'apps/editor', key);
    let pkg;
    try {
        pkg = JSON.parse(await fs.readFile(path.join(directory, 'package.json'), 'utf8'));
    } catch (error) {
        if (error.code === 'ENOENT' && entry.optional) continue;
        throw error;
    }
    if (pkg.version !== entry.version)
        throw Error('Installed dependency differs from lockfile: ' + key);
    let license;
    for (const name of ['LICENSE', 'LICENSE.txt', 'LICENSE.md', 'LICENSE-MIT']) {
        try {
            license = await fs.readFile(path.join(directory, name), 'utf8');
            break;
        } catch (error) {
            if (error.code !== 'ENOENT') throw error;
        }
    }
    if (!license && pkg.name.startsWith('@esbuild/'))
        license = await fs.readFile(
            path.join(root, 'apps/editor/node_modules/esbuild/LICENSE.md'),
            'utf8',
        );
    if (!license) throw Error('Missing dependency license: ' + pkg.name);
    licenses.push(`${pkg.name} ${pkg.version} (${pkg.license})\n${license}`);
    dependencies.push({
        name: pkg.name,
        version: pkg.version,
        integrity: entry.integrity,
        license: pkg.license,
        licenseSha256: createHash('sha256').update(license).digest('hex'),
    });
}
// The vendored icons and interface faces (dependencies/lucide, inter, jetbrains-mono), checked
// against their manifests; the faces are served beside style.css under font-src 'self'.
if (
    (await fs.readFile(path.join(root, 'apps/editor/src/ui/kit/icon_data.ts'), 'utf8')) !==
    (await iconModule(root))
)
    throw Error(
        'icon_data.ts differs from dependencies/lucide: run node tools/editor_icons.mjs --write',
    );
for (const { name, manifest, files } of await vendoredAssets(root)) {
    const license = files.get('LICENSE').toString('utf8');
    licenses.push(`${manifest.package} ${manifest.version} (${manifest.license})\n${license}`);
    dependencies.push({
        name: manifest.package,
        version: manifest.version,
        integrity: manifest.integrity,
        license: manifest.license,
        licenseSha256: createHash('sha256').update(license).digest('hex'),
        vendored: 'dependencies/' + name,
    });
    for (const [file, bytes] of files)
        if (file.endsWith('.woff2')) await fs.writeFile(path.join(out, file), bytes);
}
await fs.writeFile(path.join(out, 'LICENSES.txt'), licenses.join('\n\n'));
await fs.writeFile(
    path.join(out, 'dependencies.json'),
    JSON.stringify(
        {
            dependencies,
            codemirrorContext: {
                upstreamSha256: viewHash,
                transform: 'explicit EDIT_CONTEXT=true opt-in only',
            },
        },
        null,
        2,
    ) + '\n',
);
if (browser) {
    if (nativeBuild?.providers?.luaProvider !== 'lua51')
        throw Error('Build the lua51 browser worker first');
    for (const name of ['litryn_editor_worker.mjs', 'litryn_editor_worker.wasm'])
        await fs.copyFile(path.join(path.dirname(worker), name), path.join(out, name));
    for (const name of ['mjs', 'wasm'])
        await fs.copyFile(
            path.join(inspector, 'litryn_inspection.' + name),
            path.join(out, 'inspection.' + name),
        );
    // New copies the blank starter: one explicit empty story on its flow.
    await fs.copyFile(
        path.join(root, 'examples/starters/blank.litryn'),
        path.join(out, 'starter.litryn'),
    );
    for (const [entry, name] of [
        ['start', 'browser-start'],
        ['engine', 'browser-engine'],
    ])
        await build({
            entryPoints: [path.join(root, 'apps/editor/browser', entry + '.mjs')],
            bundle: true,
            outfile: path.join(out, name + '.js'),
            format: 'esm',
            target: ['chrome123', 'firefox120'],
            external: ['./litryn_editor_worker.mjs', './app.js'],
            define: { LITRYN_ENGINE_SHA256: JSON.stringify(workerSha256) },
            legalComments: 'linked',
        });
    // The page shows its start mark alone until its start script keeps it (browser/start.mjs): one
    // that starts again at its own address first never lays out its shell, so it begins no load of
    // an interface face that its navigation would abort.
    const index = await fs.readFile(path.join(out, 'index.html'), 'utf8');
    if (!index.includes('<html lang="en" data-starting>'))
        throw Error('index.html starts unmarked');
    await fs.writeFile(
        path.join(out, 'index.html'),
        // Here app.js loads under its release's name (browser/start.mjs), and the first view's
        // chunk when app.js imports it: a page that starts again at its own address first would
        // abort a preload of it.
        index
            .replace('src="app.js"', 'src="browser-start.js"')
            .replace('<html lang="en" data-starting>', '<html lang="en" data-starting="held">')
            .replace(/\n *<link rel="modulepreload"[^>]*>/g, ''),
    );
    for (const name of [
        'dependencies/lua-5.1.5/COPYRIGHT',
        'dependencies/utf8proc/LICENSE.md',
        'dependencies/sheenbidi/LICENSE',
        'dependencies/libunibreak/LICENCE',
        'dependencies/harfbuzz/COPYING',
        'dependencies/harfbuzz/src/ms-use/COPYING',
        // Each hyphenation pack's notice and licence, and the licences they name: the browser
        // engine fetches the packs as files.
        ...[
            ...packs.flatMap((pack) => [pack.notice, pack.license_file]),
            ...Object.values(hyphenation.licences),
        ].map((name) => 'dependencies/hyphenation/' + name),
        // ICU's licence, the word lists' (dependencies/line-dictionaries).
        'dependencies/line-dictionaries/' + wordLists.license_file,
        'tests/unicode/data/LICENSE.txt',
        'dependencies/fonts/tinos/OFL.txt',
        // The release's maths face, which the browser engine embeds (cmake/NativeHosts.cmake).
        'dependencies/fonts/stix-two-math/OFL.txt',
        // Each catalogue and fallback family's licence: the engine fetches their faces as files.
        ...fontCatalogue.families.map(
            (family) => `dependencies/fonts/${family.directory}/${family.licenceFile.file}`,
        ),
        ...fallback.families.map(
            (family) => `${bundle}/${family.directory}/${family.licenceFile.file}`,
        ),
    ])
        await fs.appendFile(
            path.join(out, 'LICENSES.txt'),
            '\n\n' +
                (path.isAbsolute(name) ? path.relative(bundle, name) : name) +
                '\n' +
                (await fs.readFile(path.resolve(root, name), 'utf8')),
        );
}
// The pinned licensed static family, served as files: the browser engine's base faces, and what a
// portable project carries with the license. Native custom-font launches retain source editing
// but cannot claim this profile.
const served = async (from, name) => {
    const bytes = await fs.readFile(path.resolve(root, from));
    await fs.writeFile(path.join(out, name), bytes);
    return { name, sha256: createHash('sha256').update(bytes).digest('hex') };
};
const fonts = await Promise.all(
    ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) =>
        served(`dependencies/fonts/tinos/Tinos-${face}.ttf`, `Tinos-${face}.ttf`),
    ),
);
const fontLicense = await served('dependencies/fonts/tinos/OFL.txt', 'Tinos-OFL.txt');
// The release's maths face, which the browser engine fetches when a document first holds maths,
// with its family, version and licence, which a portable project carries with it.
const mathFont = {
    ...(await served(
        'dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf',
        'STIXTwoMath-Regular.otf',
    )),
    path: 'stix-two-math/STIXTwoMath-Regular.otf',
    family: 'STIX Two Math',
    version: '2.13',
    license: await served('dependencies/fonts/stix-two-math/OFL.txt', 'STIXTwoMath-OFL.txt'),
};
// The release's catalogue faces: each one's path under the catalogue's directory, as the engine
// asks for it, its digest, family, version and licence; the app serves each as `catalogue-FILE`
// and its family's licence as `catalogue-DIRECTORY-FILE`, which a portable project carries.
// The release fallback's faces follow, from the font bundle, a collection's file once.
const catalogue = (
    await Promise.all(
        [
            ...fontCatalogue.families.map((family) => [family, 'dependencies/fonts/']),
            ...fallback.families.map((family) => [family, bundle + '/']),
        ].map(async ([family, from]) => {
            const license = await served(
                `${from}${family.directory}/${family.licenceFile.file}`,
                `catalogue-${family.directory}-${family.licenceFile.file}`,
            );
            const files = [...new Map(family.faces.map((face) => [face.file, face])).values()];
            return Promise.all(
                files.map(async (face) => {
                    const at = `${family.directory}/${face.file}`;
                    const { name, sha256 } = await served(from + at, 'catalogue-' + face.file);
                    if (sha256 !== face.sha256)
                        throw Error(`${from + at} differs from its pinned bytes`);
                    return {
                        path: at,
                        name,
                        sha256,
                        family: family.family,
                        version: family.version,
                        license,
                    };
                }),
            );
        }),
    )
).flat();
// The release's hyphenation packs: each language's file (served by the browser app), its digest
// and licence. The browser app also serves each pack's source and the compiler that made it, which
// its licence may ask be offered with it; nothing fetches them.
const policies = {
    hyphenation: await Promise.all(
        packs.map(async ({ language, pack_file: file, license, sources }) => {
            const from = 'dependencies/hyphenation/' + file;
            const { name, sha256 } = browser
                ? await served(from, path.basename(file))
                : {
                      name: path.basename(file),
                      sha256: createHash('sha256')
                          .update(await fs.readFile(path.join(root, from)))
                          .digest('hex'),
                  };
            const tex = sources.find((source) => source.file.endsWith('.tex')).file;
            if (browser) await served('dependencies/hyphenation/' + tex, path.basename(tex));
            return { language, name, sha256, license, source: path.basename(tex) };
        }),
    ),
    // Each script's word list: its pack stem, the file served beside the hyphenation packs, its
    // digest and licence.
    words: await Promise.all(
        wordLists.packs.map(async ({ script, license }) => {
            const from = `dependencies/hyphenation/packs/${script}.words`;
            const { name, sha256 } = browser
                ? await served(from, path.basename(from))
                : {
                      name: path.basename(from),
                      sha256: createHash('sha256')
                          .update(await fs.readFile(path.join(root, from)))
                          .digest('hex'),
                  };
            return { script, name, sha256, license };
        }),
    ),
    // Every language the Language lists offer (TEXT_COMPOSITION "Language tags"): the tag they
    // write, its name, the pack its lookup finds (or null) and, for languages whose words need a
    // dictionary to break lines, `lines: 'dictionary'`.
    languages: hyphenation.languages,
    // The font catalogue's families the font lists offer, by name, with their kind and version.
    // The release fallback's families follow, of kind `fallback`.
    fonts: [
        ...fontCatalogue.families.map(({ family, kind, version }) => ({ family, kind, version })),
        ...fallback.families.map(({ family, version }) => ({ family, kind: 'fallback', version })),
    ],
};
if (browser) await served('tools/compile_hyphenation.py', 'compile_hyphenation.py');
if (browser) {
    await build({
        entryPoints: {
            'publishing-sdk': path.join(root, 'apps/publishing/browser.mjs'),
            'publishing-host': path.join(root, 'apps/publishing/host.mjs'),
        },
        bundle: true,
        format: 'esm',
        target: ['chrome123', 'firefox120'],
        nodePaths: [path.join(root, 'apps/editor/node_modules')],
        outdir: out,
        legalComments: 'linked',
    });
}
if (browser) {
    await fs.copyFile(
        path.join(root, 'apps/publishing/index.html'),
        path.join(out, 'publishing.html'),
    );
    await fs.copyFile(
        path.join(root, 'examples/publishing-blank.litryn'),
        path.join(out, 'publishing-blank.litryn'),
    );
}
// The browser app as a static host serves it (served_form.mjs): the page names hashed files.
if (browser) await nameHashedReferences(out);
const files = {};
for (const name of (await fs.readdir(out)).sort())
    if (manifestInput(name))
        files[name] = createHash('sha256')
            .update(await fs.readFile(path.join(out, name)))
            .digest('hex');
const commit = execFileSync('git', ['rev-parse', 'HEAD'], { cwd: root, encoding: 'utf8' }).trim();
const dirty =
    execFileSync('git', ['status', '--porcelain'], { cwd: root, encoding: 'utf8' }).trim().length >
    0;
await fs.writeFile(
    path.join(out, 'manifest.json'),
    JSON.stringify(
        {
            version: 13,
            workerProtocol: VERSION,
            execution: browser ? 'browser-lua51-v1' : 'native',
            workerModuleSha256,
            fonts,
            fontLicense,
            mathFont,
            catalogue,
            flow: 'story-flows-v1',
            update: 'native-sections-v2',
            presentation: 'owned-shell-v1',
            nativePaintReuse: 'current-metadata-v1',
            nativePlanReuse: 'selected-plan-v1',
            packetEncoding: 'base64-v1',
            commit,
            dirty,
            workerSha256,
            nativeBuild,
            packagingNode: process.version,
            inspection,
            policies,
            files,
        },
        null,
        2,
    ) + '\n',
);
if (browser) {
    const started = performance.now();
    const { compressed, reused } = await writeServedForm(
        out,
        root,
        { files },
        { earlier: compressedCaches },
    );
    const seconds = ((performance.now() - started) / 1000).toFixed(1);
    console.log(
        `Served form: ${compressed} files, ${reused} compressed copies reused, ${seconds} s`,
    );
}
console.log(`Editor assets: ${out} (${commit}${dirty ? ' dirty' : ''})`);
