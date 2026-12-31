// Real OS IME input, normal Chrome sandbox, disposable isolated display/profile.
import { spawn, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { pause, requireDesktopIme } from './ime_platform_driver.mjs';
import { browserEnvironment, temporaryDirectory } from './temporary_directory.mjs';
export async function withChromeIme(run) {
    requireDesktopIme();
    const helper = fileURLToPath(new URL('./ime_platform_keys.py', import.meta.url));
    const python = (args, env = process.env) => {
        const r = spawnSync('python3', [helper, ...args], {
            env,
            encoding: 'utf8',
            timeout: 15000,
        });
        if (r.status !== 0) throw Error(r.stderr || 'OS IME failure');
        return r.stdout.trim();
    };
    const info = JSON.parse(python(['info'])),
        profile = temporaryDirectory('litryn-chrome-ime-'),
        title = `Litryn IME ${path.basename(profile)}`;
    let server, browser, socket;
    const output = (child, stream, pattern) =>
        new Promise((resolve, reject) => {
            let text = '';
            const timer = setTimeout(() => reject(Error('Startup timeout')), 15000);
            child.once('error', (e) => {
                clearTimeout(timer);
                reject(e);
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
        const done = new Promise((r) => child.once('exit', r));
        child.kill();
        const t = setTimeout(() => child.kill('SIGKILL'), 3000);
        await done;
        clearTimeout(t);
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
        server.stderr.resume();
        const display = await output(server, server.stdio[3], /^(\d+)\n/),
            env = { ...process.env, DISPLAY: `:${display}`, IBUS_ADDRESS: info.address };
        browser = spawn(
            'google-chrome',
            [
                '--ozone-platform=x11',
                '--no-first-run',
                '--no-default-browser-check',
                '--remote-debugging-port=0',
                `--user-data-dir=${profile}`,
                'about:blank',
            ],
            { env: browserEnvironment(env), stdio: ['ignore', 'ignore', 'pipe'] },
        );
        const endpoint = await output(
                browser,
                browser.stderr,
                /DevTools listening on (ws:\/\/\S+)/,
            ),
            port = new URL(endpoint).port;
        const pages = await (await fetch(`http://127.0.0.1:${port}/json`)).json();
        socket = new WebSocket(pages.find((p) => p.type === 'page').webSocketDebuggerUrl);
        await new Promise((resolve, reject) => {
            socket.addEventListener('open', resolve, { once: true });
            socket.addEventListener('error', reject, { once: true });
        });
        let serial = 0;
        const pending = new Map();
        socket.addEventListener('message', (event) => {
            const m = JSON.parse(event.data),
                p = pending.get(m.id);
            if (!p) return;
            pending.delete(m.id);
            clearTimeout(p.timer);
            m.error ? p.reject(Error(JSON.stringify(m.error))) : p.resolve(m.result);
        });
        const call = (method, params = {}) =>
            new Promise((resolve, reject) => {
                const id = ++serial,
                    timer = setTimeout(() => {
                        pending.delete(id);
                        reject(Error('CDP timeout ' + method));
                    }, 15000);
                pending.set(id, { resolve, reject, timer });
                socket.send(JSON.stringify({ id, method, params }));
            });
        const evaluate = async (expression) => {
            const r = await call('Runtime.evaluate', {
                expression,
                returnByValue: true,
                awaitPromise: true,
            });
            if (r.exceptionDetails) throw Error(JSON.stringify(r.exceptionDetails));
            return r.result.value;
        };
        const version = await call('Browser.getVersion');
        return await run({
            call,
            evaluate,
            navigate: async (url) => {
                await call('Page.navigate', { url });
                for (let i = 0; i < 200; i++) {
                    if (
                        await evaluate(
                            'document.readyState==="complete"&&location.href===' +
                                JSON.stringify(url),
                        )
                    )
                        break;
                    await pause(25);
                }
                await evaluate(`document.title=${JSON.stringify(title)}`);
                await pause(200);
            },
            focus: () => python(['focus', title, info.engine], env),
            originalEngine: info.engine,
            engine: (value) => python(['engine', value], env),
            keys: async (engine, ...values) => {
                await evaluate(`document.title=${JSON.stringify(title)}`);
                python(['keys', title, engine, ...values], env);
            },
            click: async (p, shift = false) => {
                await call('Input.dispatchMouseEvent', {
                    type: 'mousePressed',
                    x: p.x,
                    y: p.y,
                    button: 'left',
                    clickCount: 1,
                    modifiers: shift ? 8 : 0,
                });
                await call('Input.dispatchMouseEvent', {
                    type: 'mouseReleased',
                    x: p.x,
                    y: p.y,
                    button: 'left',
                    clickCount: 1,
                    modifiers: shift ? 8 : 0,
                });
            },
            type: async (text) => {
                await call('Input.dispatchKeyEvent', { type: 'keyDown', key: text });
                await call('Input.insertText', { text });
                await call('Input.dispatchKeyEvent', { type: 'keyUp', key: text });
            },
            platform: {
                ...version,
                ibus: info.version,
                engine: 'anthy',
                os: os.release(),
                display: 'nested Xwayland (X11)',
                sandbox: true,
            },
        });
    } finally {
        try {
            python(['engine', info.engine]);
        } finally {
            socket?.close();
            await stop(browser);
            await stop(server);
            fs.rmSync(profile, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 });
        }
    }
}
