import { build } from 'esbuild';
import { VERSION } from './host/protocol_constants.mjs';
import { enableExplicitContext, viewHash } from './codemirror-context.mjs';
import fs from 'node:fs/promises';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const out = path.resolve(process.argv[2] || path.join(root, 'build-editor-app'));
const worker = path.resolve(
    process.argv[3] || path.join(root, 'build-native-edit/litryn_editor_worker'),
);
const inspector = path.resolve(process.argv[4] || path.join(root, 'build-native-inspection-wasm'));
const browser = process.argv.includes('--browser');
const workerBytes = await fs.readFile(browser ? worker.replace(/\.mjs$/, '.wasm') : worker);
const workerModuleSha256 = browser
    ? createHash('sha256')
          .update(await fs.readFile(worker))
          .digest('hex')
    : null;
// Capability markers are exact bytes of the Prettier-formatted cli/evaluated_preview.js.
if (
    !workerBytes.includes(Buffer.from('visualMetadata: 1')) ||
    !workerBytes.includes(Buffer.from('window.litrynPreviewInstallation'))
)
    throw Error('Build the native owned-shell-v1 preview before editor assets');
if (
    !workerBytes.includes(Buffer.from('LITRYNU2')) ||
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
if (inspection.packet !== 16 || inspection.bridge !== 13)
    throw Error('Build matching packet16/ABI13 inspection assets first');
await fs.mkdir(out, { recursive: true });
await build({
    entryPoints: [path.join(root, 'apps/editor/src/app.ts')],
    bundle: true,
    loader: {
        '.litryn': 'text',
        '.png': 'base64',
        '.jpg': 'base64',
        '.tif': 'base64',
        '.pdf': 'base64',
        '.svg': 'base64',
        '.icc': 'base64',
        '.ttf': 'base64',
    },
    outfile: path.join(out, 'app.js'),
    format: 'esm',
    target: ['chrome120', 'firefox120'],
    sourcemap: true,
    legalComments: 'linked',
    plugins: [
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
});
for (const name of ['index.html', 'style.css'])
    await fs.copyFile(path.join(root, 'apps/editor/src', name), path.join(out, name));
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
        ['service', 'browser-service'],
        ['engine', 'browser-engine'],
    ])
        await build({
            entryPoints: [path.join(root, 'apps/editor/browser', entry + '.mjs')],
            bundle: true,
            outfile: path.join(out, name + '.js'),
            format: 'esm',
            target: ['chrome120', 'firefox120'],
            external: ['./litryn_editor_worker.mjs', './app.js'],
            define: { LITRYN_ENGINE_SHA256: JSON.stringify(workerSha256) },
            legalComments: 'linked',
        });
    const index = await fs.readFile(path.join(out, 'index.html'), 'utf8');
    await fs.writeFile(
        path.join(out, 'index.html'),
        index.replace('src="app.js"', 'src="browser-start.js"'),
    );
    for (const name of [
        'dependencies/lua-5.1.5/COPYRIGHT',
        'dependencies/utf8proc/LICENSE.md',
        'dependencies/sheenbidi/LICENSE',
        'dependencies/libunibreak/LICENCE',
        'dependencies/harfbuzz/COPYING',
        'dependencies/harfbuzz/src/ms-use/COPYING',
        'dependencies/hyphenation/en-us/PROVENANCE.md',
        'dependencies/hyphenation/da/PROVENANCE.md',
        'tests/unicode/data/LICENSE.txt',
        'tests/fonts/tinos/OFL.txt',
        // The release's maths face, which the browser engine embeds (cmake/NativeHosts.cmake).
        'tests/fonts/stix-two-math/OFL.txt',
    ])
        await fs.appendFile(
            path.join(out, 'LICENSES.txt'),
            '\n\n' + name + '\n' + (await fs.readFile(path.join(root, name), 'utf8')),
        );
}
// Only the pinned licensed static family is bundled for portable projects.
// Native custom-font launches retain source editing but cannot claim this profile.
const projectFonts = await Promise.all(
    ['Regular', 'Bold', 'Italic', 'BoldItalic'].map(async (face) => {
        const name = `Tinos-${face}.ttf`;
        const bytes = await fs.readFile(path.join(root, 'tests/fonts/tinos', name));
        return {
            name,
            sha256: createHash('sha256').update(bytes).digest('hex'),
            bytes: bytes.toString('base64'),
        };
    }),
);
const projectLicense = await fs.readFile(path.join(root, 'tests/fonts/tinos/OFL.txt'));
await fs.writeFile(
    path.join(out, 'project-assets.json'),
    JSON.stringify({
        version: 1,
        fonts: projectFonts,
        license: {
            sha256: createHash('sha256').update(projectLicense).digest('hex'),
            bytes: projectLicense.toString('base64'),
        },
    }) + '\n',
);
if (browser) {
    await build({
        entryPoints: {
            'publishing-sdk': path.join(root, 'apps/publishing/browser.mjs'),
            'publishing-host': path.join(root, 'apps/publishing/host.mjs'),
        },
        bundle: true,
        format: 'esm',
        target: ['chrome120', 'firefox120'],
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
const fonts = browser
    ? await Promise.all(
          ['Regular', 'Bold', 'Italic', 'BoldItalic'].map(async (face) => {
              const name = 'Tinos-' + face + '.ttf';
              return {
                  name,
                  sha256: createHash('sha256')
                      .update(await fs.readFile(path.join(root, 'tests/fonts/tinos', name)))
                      .digest('hex'),
              };
          }),
      )
    : undefined;
const files = {};
for (const name of (await fs.readdir(out)).sort())
    if (name !== 'manifest.json')
        files[name] = createHash('sha256')
            .update(await fs.readFile(path.join(out, name)))
            .digest('hex');
const commit = execFileSync('git', ['rev-parse', 'HEAD'], { cwd: root, encoding: 'utf8' }).trim();
const dirty =
    execFileSync('git', ['status', '--porcelain'], { cwd: root, encoding: 'utf8' }).trim().length >
    0;
const policies = {
    composition: ['score-only', 'fit-first'],
    hyphenation: await Promise.all(
        ['en-us', 'da'].map(async (language) => ({
            language,
            generatedSha256: createHash('sha256')
                .update(
                    await fs.readFile(
                        path.join(root, `dependencies/hyphenation/${language}/generated.inc`),
                    ),
                )
                .digest('hex'),
        })),
    ),
};
await fs.writeFile(
    path.join(out, 'manifest.json'),
    JSON.stringify(
        {
            version: 8,
            workerProtocol: VERSION,
            execution: browser ? 'browser-lua51-v1' : 'native',
            workerModuleSha256,
            fonts,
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
console.log(`Editor assets: ${out} (${commit}${dirty ? ' dirty' : ''})`);
