// Platform-dependent diagnostic gate. No Litryn adapter/source/host is loaded.
// XTEST -> stock IBus/Anthy -> headed Chrome; CDP only observes the OS lane.
// Exit 2 means no verified trusted terminal event, not a passing IME gate.
import { spawn, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { chromeSurfaceMatrix } from './ime_surface_probe.mjs';
import { requireDesktopIme } from './ime_platform_driver.mjs';
import { browserEnvironment, temporaryDirectory } from './temporary_directory.mjs';
requireDesktopIme();

const outputPath = process.argv[2];
if (!outputPath) throw Error('usage: node tests/ime_platform_probe.mjs EVIDENCE.json');
const helper = fileURLToPath(new URL('./ime_platform_keys.py', import.meta.url));
const python = (args, env = process.env) => {
    const result = spawnSync('python3', [helper, ...args], {
        encoding: 'utf8',
        env,
        timeout: 15000,
    });
    if (result.status !== 0)
        throw Error(`OS IME driver failed: ${result.stderr || result.error || result.status}`);
    return result.stdout.trim();
};
let info;
const profile = temporaryDirectory('litryn-ime-platform-');
const title = `Litryn IME probe ${path.basename(profile)}`;
const result = {
    status: 'UNRUN',
    platform: {
        os: os.platform(),
        release: os.release(),
        session: process.env.XDG_SESSION_TYPE,
        engine: 'anthy',
        packages: spawnSync(
            'rpm',
            ['-q', 'ibus-anthy', 'anthy-unicode', 'xorg-x11-server-Xwayland'],
            { encoding: 'utf8' },
        ).stdout?.trim(),
    },
    histories: [],
};
let server, browser, socket;
const pause = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
const waitOutput = (child, stream, pattern) =>
    new Promise((resolve, reject) => {
        let text = '';
        const timer = setTimeout(() => reject(Error('Platform startup timeout')), 15000);
        child.once('error', (error) => {
            clearTimeout(timer);
            reject(error);
        });
        stream.on('data', (part) => {
            text += part;
            if (text.length > 65536) text = text.slice(-65536);
            const m = text.match(pattern);
            if (m) {
                clearTimeout(timer);
                resolve(m[1]);
            }
        });
    });
const stop = async (child) => {
    if (!child?.pid || child.exitCode !== null || child.signalCode !== null) return;
    const ended = new Promise((resolve) => child.once('exit', resolve));
    child.kill();
    const timer = setTimeout(() => child.kill('SIGKILL'), 3000);
    await ended;
    clearTimeout(timer);
};
try {
    info = JSON.parse(python(['info']));
    result.platform.ibus = info.version;
    // A separate rootful server avoids routing automation into the user's windows
    // and avoids the desktop rootless Xwayland's XTEST/portal transport restriction.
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
            '1000x700',
            '-glamor',
            'off',
        ],
        { stdio: ['ignore', 'ignore', 'pipe', 'pipe'] },
    );
    server.stderr.resume();
    const display = await waitOutput(server, server.stdio[3], /^(\d+)\n/);
    const env = { ...process.env, DISPLAY: `:${display}`, IBUS_ADDRESS: info.address };
    browser = spawn(
        'google-chrome',
        [
            '--ozone-platform=x11',
            '--disable-gpu',
            '--no-first-run',
            '--no-default-browser-check',
            '--remote-debugging-port=0',
            `--user-data-dir=${profile}`,
            'about:blank',
        ],
        { env: browserEnvironment(env), stdio: ['ignore', 'ignore', 'pipe'] },
    );
    const endpoint = await waitOutput(
        browser,
        browser.stderr,
        /DevTools listening on (ws:\/\/\S+)/,
    );
    const port = new URL(endpoint).port;
    result.browser = (await (await fetch(`http://127.0.0.1:${port}/json/version`)).json()).Browser;
    const pages = await (await fetch(`http://127.0.0.1:${port}/json`)).json();
    socket = new WebSocket(pages.find((p) => p.type === 'page').webSocketDebuggerUrl);
    await new Promise((resolve, reject) => {
        socket.addEventListener('open', resolve, { once: true });
        socket.addEventListener('error', reject, { once: true });
    });
    let serial = 0;
    const pending = new Map();
    socket.addEventListener('message', (event) => {
        const message = JSON.parse(event.data),
            call = pending.get(message.id);
        if (!call) return;
        pending.delete(message.id);
        clearTimeout(call.timer);
        message.error
            ? call.reject(Error(JSON.stringify(message.error)))
            : call.resolve(message.result);
    });
    const call = (method, params = {}) =>
        new Promise((resolve, reject) => {
            const id = ++serial,
                timer = setTimeout(() => {
                    pending.delete(id);
                    reject(Error(`CDP timeout: ${method}`));
                }, 15000);
            pending.set(id, { resolve, reject, timer });
            socket.send(JSON.stringify({ id, method, params }));
        });
    result.browserVersion = await call('Browser.getVersion');
    const evaluate = async (expression) => {
        const response = await call('Runtime.evaluate', { expression, returnByValue: true });
        if (response.exceptionDetails) throw Error(JSON.stringify(response.exceptionDetails));
        return response.result.value;
    };
    const prepare = async () => {
        await evaluate(`window.probeListeners?.abort();window.probeListeners=new AbortController();
            document.title=${JSON.stringify(title)};
            document.body.innerHTML='<textarea id="sink" style="width:90vw;height:80vh"></textarea>';
            window.trace=[];window.overflow=false;
            for(const type of ['compositionstart','compositionupdate','compositionend','beforeinput','input','keydown','keyup'])
                document.addEventListener(type,event=>{
                    if(trace.length===256){overflow=true;return;}
                    const field=value=>typeof value==='string'?value.slice(0,64):value??null;
                    trace.push({order:trace.length,type:event.type,isTrusted:event.isTrusted,
                        isComposing:event.isComposing??null,inputType:event.inputType??null,
                        data:field(event.data),key:field(event.key),cancelable:event.cancelable,
                        defaultPrevented:event.defaultPrevented,focus:document.hasFocus(),
                        sinkFocused:document.activeElement===sink,selection:[sink.selectionStart,sink.selectionEnd],
                        value:sink.value.slice(0,64)});
                },{capture:true,signal:probeListeners.signal});sink.focus();`);
        await call('Page.bringToFront');
        await pause(500);
        python(['focus', title, info.engine], env);
    };
    const snapshot = () =>
        evaluate(
            '({events:trace,overflow,focus:document.hasFocus(),sinkFocused:document.activeElement===sink,value:sink.value,selection:[sink.selectionStart,sink.selectionEnd]})',
        );
    const keys = (engine, ...values) => python(['keys', title, engine, ...values], env);
    if (process.argv.includes('--surfaces')) {
        await evaluate(`document.title=${JSON.stringify(title)}`);
        await chromeSurfaceMatrix({
            call,
            evaluate,
            keys,
            originalEngine: info.engine,
            pause,
            result,
            focus: async () => {
                await call('Page.bringToFront');
                await pause(200);
                python(['focus', title, info.engine], env);
            },
        });
        process.exitCode = 2;
    } else {
        const histories = [
            {
                name: 'os-commit',
                keys: ['n', 'i', 'h', 'o', 'n', 'BackSpace', 'n', 'space', 'Return'],
                expected: '日本',
            },
            {
                name: 'os-escape-cancel',
                keys: ['n', 'i', 'h', 'o', 'n', 'Escape', 'Escape'],
                expected: '',
            },
            {
                name: 'os-empty-preedit',
                keys: ['n', 'i', 'h', 'o', 'n', 'BackSpace', 'BackSpace', 'BackSpace'],
                expected: '',
            },
        ];
        for (const history of histories) {
            await prepare();
            keys('anthy', ...history.keys);
            await pause(100);
            const end = await snapshot();
            if (
                end.overflow ||
                end.value !== history.expected ||
                !end.events.some((e) => e.type === 'compositionstart' && e.isTrusted)
            )
                throw Error(
                    `Real IME/default action witness failed: ${history.name} ${JSON.stringify(end)}`,
                );
            // Ordinary X11 typing after changing back to the original engine is a
            // separate gesture, never used as a guessed composition-final payload.
            keys(info.engine, 'x');
            await pause(100);
            const continuation = await snapshot();
            if (continuation.value !== history.expected + 'x')
                throw Error(`Independent typing failed: ${history.name}`);
            result.histories.push({ ...history, end, continuation });
        }
        for (const text of ['日本', '']) {
            await prepare();
            python(['engine', info.engine], env);
            for (const candidate of ['に', 'にほ', '日本'])
                await call('Input.imeSetComposition', {
                    text: candidate,
                    selectionStart: candidate.length,
                    selectionEnd: candidate.length,
                });
            if (text) await call('Input.insertText', { text });
            else
                await call('Input.imeSetComposition', {
                    text: '',
                    selectionStart: 0,
                    selectionEnd: 0,
                });
            result.histories.push({
                name: text ? 'cdp-final-insertion' : 'cdp-empty-cancel',
                end: await snapshot(),
            });
        }
        const events = result.histories[0].end.events;
        const terminal = events.some(
            (e) =>
                e.isTrusted &&
                ((e.type === 'beforeinput' &&
                    !e.isComposing &&
                    ['insertText', 'insertFromComposition'].includes(e.inputType)) ||
                    e.type === 'compositionend'),
        );
        // A trusted event is necessary but not sufficient: its commit/cancel contract
        // still requires review against these traces before enabling a source adapter.
        result.status = terminal
            ? 'REVIEW_REQUIRED: trusted terminal candidate observed'
            : 'BLOCKED: no verified trusted terminal IME event';
        process.exitCode = terminal ? 0 : 2;
    }
} catch (error) {
    result.status = `BLOCKED: ${error.message}`;
    process.exitCode = 2;
} finally {
    try {
        if (info) {
            python(['engine', info.engine]);
            result.engineRestored = true;
        }
    } catch (error) {
        result.engineRestored = false;
        result.restoreError = error.message;
        process.exitCode = 2;
    }
    socket?.close();
    await stop(browser);
    await stop(server);
    fs.rmSync(profile, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 });
    fs.writeFileSync(outputPath, JSON.stringify(result, null, 2) + '\n');
}
console.log(result.status);
console.log(`Evidence: ${outputPath}`);
