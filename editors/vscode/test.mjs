// The packaged extension in VS Code itself, on Linux: installs litryn.vsix in a profile made for
// this run and has VS Code run test/index.cjs over a copy of examples/book.
//
//   node test.mjs <VS Code's folder> <litryn>
//
// VS Code opens its window where the environment says; it needs no network.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const [code, litryn] = process.argv.slice(2).map((file) => path.resolve(file));
assert(litryn, 'node test.mjs <VS Code’s folder> <litryn>');
const at = fs.mkdtempSync(path.join(os.tmpdir(), 'litryn-vscode-'));
try {
    const folder = path.join(at, 'work'),
        settings = path.join(at, 'data/User/settings.json'),
        profile = [
            '--user-data-dir',
            path.join(at, 'data'),
            '--extensions-dir',
            path.join(at, 'ext'),
        ];
    fs.cpSync(path.join(here, '../../examples/book'), folder, { recursive: true });
    fs.mkdirSync(path.dirname(settings), { recursive: true });
    fs.writeFileSync(
        settings,
        JSON.stringify({
            'litryn.path': litryn,
            'telemetry.telemetryLevel': 'off',
            'update.mode': 'none',
            'extensions.autoUpdate': false,
            'extensions.ignoreRecommendations': true,
            'workbench.enableExperiments': false,
            'chat.disableAIFeatures': true,
        }),
    );
    const run = (program, ...args) => {
        const { status, error } = spawnSync(path.join(code, program), [...args, ...profile], {
            stdio: 'inherit',
            env: { ...process.env, LITRYN: litryn },
            timeout: 120_000,
        });
        assert.equal(error, undefined);
        assert.equal(status, 0, `${program} ${args[0]}`);
    };
    run('bin/code', '--install-extension', path.join(here, 'litryn.vsix'));
    run(
        'code',
        `--extensionDevelopmentPath=${path.join(here, 'test')}`,
        `--extensionTestsPath=${path.join(here, 'test/index.cjs')}`,
        '--disable-workspace-trust',
        '--skip-welcome',
        '--skip-release-notes',
        '--disable-telemetry',
        '--disable-crash-reporter',
        folder,
    );
    console.log('PASS the extension in VS Code');
} finally {
    fs.rmSync(at, { recursive: true, force: true });
}
