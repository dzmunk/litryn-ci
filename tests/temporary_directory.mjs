// A test's own temporary directory under os.tmpdir(), removed when the process exits however it
// ends: success, a thrown error or rejection, process.exit, or SIGINT, SIGTERM or SIGHUP (what
// `timeout` and ctest send). Only SIGKILL can leave one behind. A lane fails when its TMPDIR keeps
// a `litryn-*` directory, a browser's `com.google.Chrome.*` or a Firefox `tmp-*.xpi`
// (docs/VALIDATION.md "Temporary directories").
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

const owned = new Set();
let installed = false;

function removeAll() {
    for (const directory of owned) {
        try {
            fs.rmSync(directory, { recursive: true, force: true, maxRetries: 3 });
        } catch {
            // Exiting anyway: the gate's leak check names what is left.
        }
    }
    owned.clear();
}

function install() {
    if (installed) return;
    installed = true;
    process.on('exit', removeAll);
    for (const signal of ['SIGINT', 'SIGTERM', 'SIGHUP']) {
        process.on(signal, () => {
            removeAll();
            process.exit(128 + os.constants.signals[signal]);
        });
    }
}

// A new directory named `prefix` and six random characters, removed at exit.
export function temporaryDirectory(prefix) {
    install();
    const directory = fs.mkdtempSync(path.join(os.tmpdir(), prefix));
    owned.add(directory);
    return directory;
}

// The environment a browser is launched with: its TMPDIR is a directory of its own, removed at
// exit, so what Chrome (com.google.Chrome.*) and Firefox (tmp-*.xpi) leave there goes with it. The
// name stays short: Chrome's socket path under it must fit 107 bytes.
export function browserEnvironment(env = process.env) {
    return { ...env, TMPDIR: temporaryDirectory('litryn-b-') };
}
