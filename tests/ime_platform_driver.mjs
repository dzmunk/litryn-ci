// Test-only platform owner: native OS keys enter a stock IME, never a DOM event shim.
import { spawn, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { firefoxLoadLeft } from './editor_browser_diagnostics.mjs';
import { browserEnvironment, temporaryDirectory } from './temporary_directory.mjs';
export const pause = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
// Keep capability paths, queries and encoded error-page URLs out of shared logs.
export function redactNavigation(value) {
    return String(value)
        .replace(/https?:\/\/[^\s"<>]+/g, (value) => {
            try {
                return new URL(value).origin + '/<redacted>';
            } catch {
                return '<redacted-url>';
            }
        })
        .replace(/[a-f0-9]{48}/gi, '<capability>');
}
export async function navigationFailure(error, diagnostic, probe) {
    // Probe only the current page; no second navigation, network retry or input.
    try {
        diagnostic.page = await probe();
    } catch (probeError) {
        diagnostic.pageError = String(probeError);
    }
    error.message =
        redactNavigation(error.message) +
        '\nNavigation diagnostics: ' +
        redactNavigation(JSON.stringify(diagnostic));
    return error;
}
// Failure-only observation: never resize, navigate or retry to gather evidence.
export async function viewportFailure(error, diagnostic, probe) {
    let timer;
    try {
        diagnostic.page = await Promise.race([
            probe(),
            new Promise((_, reject) => {
                timer = setTimeout(() => reject(Error('Viewport diagnostic deadline')), 1000);
            }),
        ]);
    } catch (probeError) {
        diagnostic.pageError = String(probeError);
    } finally {
        clearTimeout(timer);
    }
    error.viewport = JSON.parse(
        JSON.stringify(diagnostic, (_key, value) =>
            typeof value === 'string' ? redactNavigation(value) : value,
        ),
    );
    error.message =
        redactNavigation(error.message) +
        '\nViewport diagnostics: ' +
        JSON.stringify(error.viewport);
    return error;
}
export function requireDesktopIme() {
    if (process.env.LITRYN_ALLOW_DESKTOP_IME !== '1')
        throw Error(
            'BLOCKED: desktop IME tests change the shared keyboard language. Explicit operator consent and LITRYN_ALLOW_DESKTOP_IME=1 are required.',
        );
}
// A browser command, held by a user scope to `cpuQuota` of one CPU when one is given. The scope
// runs the browser itself (same process), so stopping the child stops the browser.
export const throttledCommand = (executable, cpuQuota, args) =>
    cpuQuota
        ? [
              'systemd-run',
              ['--user', '--scope', '-q', '-p', `CPUQuota=${cpuQuota}`, executable, ...args],
          ]
        : [executable, args];

// What a Firefox profile says of its downloads: each is saved in `downloadDir`, not in the
// browser's own default folder (a snap's ~/snap/firefox/common/Downloads included), and a PDF is
// only saved. Firefox otherwise shows it in a new tab in front and slows the timers of the
// editor's, hidden behind that one, to one a second and less.
export const firefoxDownloads = (downloadDir) =>
    [
        ['browser.download.folderList', 2],
        ['browser.download.dir', downloadDir],
        ['browser.download.useDownloadDir', true],
        ['pdfjs.disabled', true],
    ]
        .map(([name, value]) => `user_pref("${name}", ${JSON.stringify(value)});\n`)
        .join('');

// `cpuQuota` (as systemd's CPUQuota=, e.g. '25%') runs the browser in a user scope holding its
// processes to that share of one CPU, for load measurements on a slow machine's profile.
export async function withFirefoxIme(run, { desktopIme = true, cpuQuota } = {}) {
    if (desktopIme) requireDesktopIme();
    const helper = fileURLToPath(new URL('./ime_platform_keys.py', import.meta.url));
    const python = (args, env = process.env) => {
        const r = spawnSync('python3', [helper, ...args], {
            encoding: 'utf8',
            env,
            timeout: 15000,
        });
        if (r.status !== 0) throw Error(r.stderr || 'OS IME driver failed');
        return r.stdout.trim();
    };
    // The same, without holding this process: an editor host the test runs here (tools/editor.mjs)
    // goes on serving the page while the helper finds its window.
    const pythonLater = (args, env) =>
        new Promise((resolve, reject) => {
            const child = spawn('python3', [helper, ...args], {
                env,
                stdio: ['ignore', 'pipe', 'pipe'],
                timeout: 15000,
            });
            let stdout = '',
                stderr = '';
            child.stdout.setEncoding('utf8').on('data', (part) => (stdout += part));
            child.stderr.setEncoding('utf8').on('data', (part) => (stderr += part));
            child.once('error', reject);
            child.once('close', (status) =>
                status === 0
                    ? resolve(stdout.trim())
                    : reject(Error(stderr || 'OS IME driver failed')),
            );
        });
    const info = JSON.parse(python(['info'])),
        profile = temporaryDirectory('litryn-firefox-ime-');
    const title = `Litryn IME ${path.basename(profile)}`;
    const downloadDir = path.join(profile, 'downloads');
    fs.mkdirSync(downloadDir);
    let server,
        browser,
        socket,
        browserStderr = '',
        displayStderr = '';
    const output = (child, stream, pattern) =>
        new Promise((resolve, reject) => {
            let text = '';
            const timer = setTimeout(() => reject(Error('Platform startup timeout')), 15000);
            child.once('error', (error) => {
                clearTimeout(timer);
                reject(error);
            });
            stream.on('data', (part) => {
                text = (text + part).slice(-65536);
                const m = text.match(pattern);
                if (m) {
                    clearTimeout(timer);
                    resolve(m[1]);
                }
            });
        });
    const stop = async (child) => {
        if (!child?.pid || child.exitCode !== null || child.signalCode !== null) return;
        const done = new Promise((resolve) => child.once('exit', resolve));
        child.kill();
        const timer = setTimeout(() => child.kill('SIGKILL'), 3000);
        await done;
        clearTimeout(timer);
    };
    try {
        server = spawn(
            'Xwayland',
            [
                '-displayfd',
                '3',
                '-ac',
                '-nolisten',
                'tcp',
                '-noreset',
                '-geometry',
                '1200x850',
                '-glamor',
                'off',
            ],
            { stdio: ['ignore', 'ignore', 'pipe', 'pipe'] },
        );
        server.stderr.on('data', (part) => {
            displayStderr = (displayStderr + part).slice(-8192);
        });
        const display = await output(server, server.stdio[3], /^(\d+)\n/);
        const env = {
            ...process.env,
            DISPLAY: `:${display}`,
            IBUS_ADDRESS: info.address,
            MOZ_ENABLE_WAYLAND: '0',
        };
        fs.writeFileSync(
            path.join(profile, 'user.js'),
            'user_pref("browser.shell.checkDefaultBrowser", false);\nuser_pref("browser.aboutwelcome.enabled", false);\n' +
                firefoxDownloads(downloadDir),
        );
        browser = spawn(
            ...throttledCommand('firefox', cpuQuota, [
                '--no-remote',
                '--profile',
                profile,
                '--remote-debugging-port',
                '0',
                'about:blank',
            ]),
            { env: browserEnvironment(env), stdio: ['ignore', 'ignore', 'pipe'] },
        );
        browser.stderr.on('data', (part) => {
            browserStderr = (browserStderr + part).slice(-8192);
        });
        const endpoint = await output(
            browser,
            browser.stderr,
            /WebDriver BiDi listening on (ws:\/\/\S+)/,
        );
        socket = new WebSocket(endpoint + '/session');
        await new Promise((resolve, reject) => {
            socket.addEventListener('open', resolve, { once: true });
            socket.addEventListener('error', reject, { once: true });
        });
        let serial = 0;
        const pending = new Map(),
            errors = [],
            commands = [];
        socket.addEventListener('message', (event) => {
            const message = JSON.parse(event.data),
                p = pending.get(message.id);
            if (!p) {
                if (
                    message.method === 'log.entryAdded' &&
                    message.params.level === 'error' &&
                    !firefoxLoadLeft(message) &&
                    errors.length < 100
                )
                    errors.push(message);
                return;
            }
            pending.delete(message.id);
            clearTimeout(p.timer);
            p.record.completed = performance.now();
            p.record.outcome = message.type;
            if (message.type === 'error') {
                const error = Error(JSON.stringify(message));
                error.command = { id: message.id, method: p.method };
                p.reject(error);
            } else p.resolve(message.result);
        });
        const call = (method, params = {}, deadline = 15000) =>
            new Promise((resolve, reject) => {
                const id = ++serial,
                    record = { id, method, started: performance.now() };
                commands.push(record);
                if (commands.length > 8) commands.shift();
                const timer = setTimeout(() => {
                    pending.delete(id);
                    record.completed = performance.now();
                    record.outcome = 'timeout';
                    const error = Error(
                        `BiDi timeout ${method}${params.expression ? ' ' + params.expression.slice(0, 160) : ''}`,
                    );
                    error.command = { id, method };
                    reject(error);
                }, deadline);
                pending.set(id, { resolve, reject, timer, method, record });
                socket.send(JSON.stringify({ id, method, params }));
            });
        const session = await call('session.new', { capabilities: {} }),
            context = (await call('browsingContext.getTree')).contexts[0].context;
        await call('session.subscribe', { events: ['log.entryAdded'] });
        const evaluate = async (expression) => {
            const r = await call('script.evaluate', {
                expression: 'JSON.stringify((0,eval)(' + JSON.stringify(expression) + '))',
                target: { context },
                awaitPromise: true,
            });
            if (r.type === 'exception') throw Error(JSON.stringify(r.exceptionDetails));
            return r.result.type === 'undefined' ? undefined : JSON.parse(r.result.value);
        };
        const keys = async (engine, ...values) => {
            await evaluate(`document.title=${JSON.stringify(title)}`);
            await pause(50);
            python(['keys', title, engine, ...values], env);
        };
        const click = async (point, shift = false) => {
            if (shift)
                await call('input.performActions', {
                    context,
                    actions: [
                        {
                            type: 'key',
                            id: 'keyboard',
                            actions: [{ type: 'keyDown', value: '\uE008' }],
                        },
                    ],
                });
            await call('input.performActions', {
                context,
                actions: [
                    {
                        type: 'pointer',
                        id: 'mouse',
                        parameters: { pointerType: 'mouse' },
                        actions: [
                            {
                                type: 'pointerMove',
                                x: Math.round(point.x),
                                y: Math.round(point.y),
                                duration: 0,
                            },
                            { type: 'pointerDown', button: 0 },
                            { type: 'pointerUp', button: 0 },
                        ],
                    },
                ],
            });
            if (shift)
                await call('input.performActions', {
                    context,
                    actions: [
                        {
                            type: 'key',
                            id: 'keyboard',
                            actions: [{ type: 'keyUp', value: '\uE008' }],
                        },
                    ],
                });
        };
        // Each command has its own deadline, so a long text is sent as bounded bursts: the deadline
        // then measures a stuck browser and not the length of the text on a busy machine.
        const type = async (text) => {
            const characters = [...text];
            for (let start = 0; start < characters.length; start += 64)
                await call('input.performActions', {
                    context,
                    actions: [
                        {
                            type: 'key',
                            id: 'keyboard',
                            actions: characters.slice(start, start + 64).flatMap((value) => [
                                { type: 'keyDown', value },
                                { type: 'keyUp', value },
                            ]),
                        },
                    ],
                });
        };
        return await run({
            call,
            context,
            errors,
            downloadDir,
            evaluate,
            click,
            type,
            keys,
            focus: (windowTitle = title) => pythonLater(['focus', windowTitle, info.engine], env),
            originalEngine: info.engine,
            engine: (value) => python(['engine', value], env),
            viewport: async (width, height) => {
                const requested = { context, viewport: { width, height }, devicePixelRatio: 1 };
                try {
                    await call('browsingContext.setViewport', requested);
                } catch (error) {
                    const diagnostic = {
                        requested,
                        command: error.command,
                        session: session.sessionId,
                        commands: commands.map((x) => ({ ...x })),
                        socket: {
                            state: socket.readyState,
                            buffered: socket.bufferedAmount,
                            pending: [...pending.keys()],
                        },
                        browser: {
                            version: session.capabilities.browserVersion,
                            pid: browser.pid,
                            exit: browser.exitCode,
                            signal: browser.signalCode,
                            stderr: browserStderr,
                        },
                        display: {
                            name: env.DISPLAY,
                            pid: server.pid,
                            exit: server.exitCode,
                            signal: server.signalCode,
                            stderr: displayStderr,
                        },
                        compositor:
                            'Owned session log retained by caller; not observed through BiDi',
                    };
                    throw await viewportFailure(error, diagnostic, async () => {
                        const r = await call(
                            'script.evaluate',
                            {
                                expression:
                                    'JSON.stringify({url:location.href,readyState:document.readyState,visibility:document.visibilityState,innerWidth,innerHeight,outerWidth,outerHeight,devicePixelRatio,screenX,screenY,screen:{width:screen.width,height:screen.height,availWidth:screen.availWidth,availHeight:screen.availHeight}})',
                                target: { context },
                                awaitPromise: false,
                            },
                            1000,
                        );
                        if (r.type === 'exception') throw Error(JSON.stringify(r.exceptionDetails));
                        return JSON.parse(r.result.value);
                    });
                }
            },
            navigate: async (url) => {
                try {
                    await call('browsingContext.navigate', { context, url, wait: 'complete' });
                } catch (error) {
                    // Capture before teardown. Never retry navigation or let a failed
                    // diagnostic probe replace the original browser failure.
                    const diagnostic = {
                        requested: url,
                        context,
                        session: session.sessionId,
                        command: error.command,
                        display: env.DISPLAY,
                        xwaylandPid: server.pid,
                        xwaylandExit: server.exitCode,
                        browser: session.capabilities.browserVersion,
                        pid: browser.pid,
                        exit: browser.exitCode,
                        signal: browser.signalCode,
                        stderr: browserStderr,
                    };
                    throw await navigationFailure(error, diagnostic, () =>
                        evaluate(
                            '({url:location.href.slice(0,2048),documentURI:document.documentURI.slice(0,2048),readyState:document.readyState})',
                        ),
                    );
                }
                await evaluate(`document.title=${JSON.stringify(title)}`);
            },
            platform: {
                browser: 'Firefox/' + session.capabilities.browserVersion,
                ibus: info.version,
                engine: 'anthy',
                os: os.release(),
                display: 'nested Xwayland (X11)',
            },
        });
    } finally {
        try {
            if (desktopIme) python(['engine', info.engine]);
        } finally {
            socket?.close();
            await stop(browser);
            await stop(server);
            fs.rmSync(profile, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 });
        }
    }
}
