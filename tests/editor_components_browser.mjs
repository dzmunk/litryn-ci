// Component tests of the editor app in the real browsers: every apps/editor/src/**/
// *.browser-test.ts, bundled with the in-page harness (src/testing/browser_harness.ts) and the
// stylesheets they import, served from a local static server and run through the journeys'
// browser driver (docs/EDITOR_APP.md, Testing). Props in; DOM, hooks, accessible names,
// keyboard behaviour and states out. Fails when a test fails or none ran.
//
//   node tests/editor_components_browser.mjs <worker> <browser> [filter]
// (the worker argument is unused; a filter runs only the test files whose path contains it)
import assert from 'node:assert/strict';
import fs from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { withEditorBrowser } from './editor_browser_driver.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const app = path.join(root, 'apps/editor');
const [, browser = 'google-chrome', filter = ''] = process.argv.slice(2);
const { build } = await import(
    pathToFileURL(path.join(app, 'node_modules/esbuild/lib/main.js')).href
);
const files = [];
const walk = (dir) => {
    for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
        const full = path.join(dir, entry.name);
        if (entry.isDirectory()) walk(full);
        else if (entry.name.endsWith('.browser-test.ts') && full.includes(filter)) files.push(full);
    }
};
walk(path.join(app, 'src'));
files.sort();
assert(files.length > 0, 'Component test files found');
const out = temporaryDirectory('litryn-editor-components-');
let server;
try {
    const imports = files.map((file) => `import ${JSON.stringify(file)};`).join('\n');
    await build({
        absWorkingDir: app,
        stdin: {
            contents: `${imports}\nimport { run } from './testing/browser_harness';\nwindow.componentResults = run();\n`,
            resolveDir: path.join(app, 'src'),
            loader: 'ts',
        },
        outfile: path.join(out, 'tests.js'),
        bundle: true,
        format: 'esm',
        target: ['chrome120', 'firefox120'],
        external: ['*.woff2'],
        // The page itself, for what it writes and a part only fills in: a dialog, the shell.
        loader: { '.html': 'text' },
        logLevel: 'warning',
        // A lazily loaded part's own stylesheet, its text, as the app's build gives it.
        plugins: [
            {
                name: 'stylesheet-text',
                setup(builder) {
                    builder.onResolve({ filter: /\.css\?text$/ }, (args) => ({
                        path: path.join(args.resolveDir, args.path.slice(0, -'?text'.length)),
                        namespace: 'stylesheet-text',
                    }));
                    builder.onLoad({ filter: /.*/, namespace: 'stylesheet-text' }, (args) => ({
                        contents: fs.readFileSync(args.path, 'utf8'),
                        loader: 'text',
                    }));
                },
            },
            // The data the app's build loads as text or base64 (build.mjs), as the example
            // catalogue's sources and assets: no component test reads their bytes, so each is
            // an empty text here, and the tests' bundle stays small.
            {
                name: 'data-empty',
                setup(builder) {
                    builder.onLoad(
                        { filter: /\.(litryn|png|jpg|tif|pdf|svg|icc|ttf|ttc)$/ },
                        () => ({
                            contents: '',
                            loader: 'text',
                        }),
                    );
                },
            },
        ],
    });
    // The interface faces tokens.css names, beside the stylesheet as the app serves them.
    for (const face of ['inter', 'jetbrains-mono'])
        for (const name of fs.readdirSync(path.join(root, 'dependencies', face)))
            if (name.endsWith('.woff2'))
                fs.copyFileSync(path.join(root, 'dependencies', face, name), path.join(out, name));
    const styles = ['tests.css'];
    fs.writeFileSync(
        path.join(out, 'index.html'),
        `<!doctype html><html lang="en"><head><meta charset="utf-8"><title>Litryn component tests</title>${styles.map((s) => `<link rel="stylesheet" href="${s}">`).join('')}</head><body><script type="module" src="tests.js"></script></body></html>\n`,
    );
    const types = {
        html: 'text/html',
        js: 'text/javascript',
        css: 'text/css',
        woff2: 'font/woff2',
    };
    server = http.createServer((request, response) => {
        const name = path.basename(new URL(request.url, 'http://x').pathname) || 'index.html';
        const file = path.join(out, name);
        if (!fs.existsSync(file)) return response.writeHead(404).end();
        response.writeHead(200, {
            'content-type': types[path.extname(name).slice(1)] ?? 'text/plain',
        });
        response.end(fs.readFileSync(file));
    });
    await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
    const url = `http://127.0.0.1:${server.address().port}/index.html`;
    let results;
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1280, 800);
        await b.navigate(url);
        // Together they take longer than one call to the browser may: they are waited for as long as
        // one after another finishes.
        let at = { finished: -1 };
        const further = async () => {
            const now = await b.evaluate(
                '(r=>r?{finished:r.passed.length+r.failed.length,running:r.running,done:r.done}:null)(window.componentResults)',
            );
            if (!now || (!now.done && now.finished <= at.finished)) return false;
            at = now;
            return true;
        };
        while (!at.done)
            await b.wait(further, 1200).catch((cause) => {
                throw Error(`Component tests go on: ${JSON.stringify(at)}`, { cause });
            });
        results = await b.evaluate('window.componentResults');
    });
    for (const name of results.passed) console.log(`ok - ${name}`);
    for (const failure of results.failed)
        console.log(`not ok - ${failure.name}\n${failure.message}`);
    assert.deepEqual(results.failed, [], 'Component tests pass');
    assert(results.passed.length > 0, 'Component tests ran');
    console.log(JSON.stringify({ browser, files: files.length, passed: results.passed.length }));
} finally {
    server?.close();
    fs.rmSync(out, { recursive: true });
}
