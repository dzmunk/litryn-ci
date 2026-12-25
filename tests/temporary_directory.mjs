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

// The file at `from` under the name `to` too, for a test that serves a built app's files again: a
// link, or a copy where the build and the temporary directory are on different file systems.
export async function linkOrCopy(from, to) {
    try {
        await fs.promises.link(from, to);
    } catch (error) {
        if (error.code !== 'EXDEV') throw error;
        await fs.promises.copyFile(from, to);
    }
}

// The environment a browser is launched with: its TMPDIR is a directory of its own, removed at
// exit, so what Chrome (com.google.Chrome.*) and Firefox (tmp-*.xpi) leave there goes with it. The
// name stays short: Chrome's socket path under it must fit 107 bytes. Its HOME and XDG config,
// cache and data folders are in that directory too and Firefox's crash reporter is off, so a test's
// browser reads and writes nothing of the user's: no crash reports, pings or profile groups in
// ~/.config/mozilla, no fonts or settings of theirs.
export function browserEnvironment(env = process.env) {
    const own = temporaryDirectory('litryn-b-'),
        home = path.join(own, 'home');
    const folders = {
        HOME: home,
        XDG_CONFIG_HOME: path.join(home, '.config'),
        XDG_CACHE_HOME: path.join(home, '.cache'),
        XDG_DATA_HOME: path.join(home, '.local', 'share'),
    };
    for (const folder of Object.values(folders)) fs.mkdirSync(folder, { recursive: true });
    return { ...env, ...folders, TMPDIR: own, MOZ_CRASHREPORTER_DISABLE: '1' };
}
