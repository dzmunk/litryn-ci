// Unit tests of the editor app in Node: every apps/editor/src/**/*.test.ts (store, selectors,
// commands, keymap, edits; docs/EDITOR_APP.md, Testing), each bundled by esbuild and run
// with node:test. No DOM is needed and none is faked. Fails when a test fails or none ran.
// Usage: node tests/editor_units.mjs [worker] [filter] (the worker argument is unused; a filter
// runs only the test files whose path contains it).
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { temporaryDirectory } from './temporary_directory.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const app = path.join(root, 'apps/editor');
const { build } = await import(
    pathToFileURL(path.join(app, 'node_modules/esbuild/lib/main.js')).href
);
const filter = process.argv[3] ?? '';

function testFiles(suffix) {
    const out = [];
    const walk = (dir) => {
        for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
            const full = path.join(dir, entry.name);
            if (entry.isDirectory()) walk(full);
            else if (entry.name.endsWith(suffix)) out.push(full);
        }
    };
    walk(path.join(app, 'src'));
    return out.sort();
}

const files = testFiles('.test.ts').filter((file) => file.includes(filter));
assert(files.length > 0, 'Unit test files found');
const out = temporaryDirectory('litryn-editor-units-');
try {
    await build({
        absWorkingDir: app,
        entryPoints: files,
        outbase: path.join(app, 'src'),
        outdir: out,
        outExtension: { '.js': '.mjs' },
        bundle: true,
        platform: 'node',
        format: 'esm',
        target: 'node22',
        sourcemap: 'inline',
        logLevel: 'warning',
        loader: {
            '.litryn': 'text',
            '.png': 'base64',
            '.svg': 'text',
            '.css': 'empty',
            // The native tests' fixtures and the language's tables a unit test compares with.
            '.inc': 'text',
            '.md': 'text',
        },
    });
    const bundles = files.map((file) =>
        path.join(out, path.relative(path.join(app, 'src'), file).replace(/\.ts$/, '.mjs')),
    );
    const result = spawnSync(
        process.execPath,
        ['--test', '--test-reporter=tap', '--test-concurrency=1', ...bundles],
        { encoding: 'utf8', cwd: out },
    );
    process.stdout.write(result.stdout);
    process.stderr.write(result.stderr);
    const count = (name) => Number(new RegExp(`^# ${name} (\\d+)$`, 'm').exec(result.stdout)?.[1]);
    const passed = count('pass'),
        failed = count('fail');
    assert.equal(result.status, 0, 'Unit tests pass');
    assert.equal(failed, 0, 'No unit test failed');
    assert(passed > 0, 'Unit tests ran');
    console.log(JSON.stringify({ files: files.length, passed }));
} finally {
    fs.rmSync(out, { recursive: true });
}
