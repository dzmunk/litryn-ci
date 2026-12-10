import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { browserDiagnostics, redactBrowserText } from './editor_browser_diagnostics.mjs';
import { withFirefoxIme } from './ime_platform_driver.mjs';

export const pause = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
export const check = (condition, message) => {
    if (!condition) throw Error(message);
};
// Page.navigate can return a successful protocol reply with a failed navigation.
export async function navigateChrome(call, url) {
    const result = await call('Page.navigate', { url });
    if (result.errorText)
        throw Error('Browser navigation failed: ' + redactBrowserText(result.errorText));
}
// Enter the drag origin before pressing, as the real Firefox action sequence
// does. Without that movement, the hyphenation control observed a native-frame
// press followed by a release delivered to the source pane. Keep real routing;
// do not synthesize DOM events or retry a missed gesture.
export async function dragChrome(call, a, b) {
    await call('Input.dispatchMouseEvent', { type: 'mouseMoved', ...a, buttons: 0 });
    await call('Input.dispatchMouseEvent', {
        type: 'mousePressed',
        ...a,
        button: 'left',
        clickCount: 1,
    });
    await call('Input.dispatchMouseEvent', {
        type: 'mouseMoved',
        ...b,
        button: 'left',
        buttons: 1,
    });
    await call('Input.dispatchMouseEvent', {
        type: 'mouseReleased',
        ...b,
        button: 'left',
        clickCount: 1,
    });
}
// Controls inside closed menus or disclosure sections are opened through real
// summary clicks, outermost first, as a person would; this grants no authority.
const revealer = (evaluate, click, wait) => async (selector) => {
    for (let depth = 0; depth < 8; depth++) {
        const p = await evaluate(
            `(()=>{const e=document.querySelector(${JSON.stringify(selector)});let closed=null;for(let n=e?.parentElement?.closest('details');n;n=n.parentElement?.closest('details'))if(!n.open)closed=n;if(!closed)return null;const s=closed.querySelector(':scope>summary');s.scrollIntoView({block:'nearest'});const r=s.getBoundingClientRect();return{x:r.x+Math.min(20,r.width/2),y:r.y+r.height/2};})()`,
        );
        if (!p) return;
        await click(p.x, p.y);
        await wait(
            async () =>
                !(await evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});for(let n=e?.parentElement?.closest('details');n;n=n.parentElement?.closest('details'))if(!n.open)return document.elementFromPoint(${p.x},${p.y})?.closest('summary')?.parentElement===n;return false;})()`,
                )),
        );
    }
    throw Error('Could not reveal ' + selector);
};
// A real click at the point `measure` names, once that point stands still: measured twice an
// animation frame apart (a render, a smooth scroll after a focus change, a reflow, or a scroll
// into view the editor applies at its next frame after a reveal or Undo may move it between a
// measurement and the click, which then lands beside it) and hit there. `measure` is the source
// of an in-page function `(first) => ({ x, y, within } | null)`: with `first` it may scroll its
// target into view first; `within` is the element the point must hit. A frame that does not come
// within 100 ms (Firefox pauses them while a download takes the window's focus) counts as one, so
// the measurement never waits on a paused page.
const stablePointClicker = (evaluate, click, wait) => async (measure) => {
    let p = null;
    await wait(async () => {
        p = await evaluate(
            `new Promise((done)=>{const m=(${measure});const frame=(next)=>{let ran=false;const go=()=>{if(!ran){ran=true;next()}};requestAnimationFrame(go);setTimeout(go,100)};const a=m(true);frame(()=>frame(()=>{const b=m(false);done(a&&b&&a.x===b.x&&a.y===b.y&&b.within.contains(document.elementFromPoint(b.x,b.y))?{x:b.x,y:b.y}:null)}))})`,
        );
        return p !== null;
    });
    await click(p.x, p.y);
};
// A real click on the element the selector names, once it stands still (as above). The point is
// the centre of its box unless `inset` = { x, y } gives it in pixels in from the left and top
// edges of the part of the element that can be seen (its box within the viewport and every
// ancestor clipping it), never past that part's middle; an axis left out stays at the middle.
const stableClicker = (evaluate, click, wait) => {
    const at = stablePointClicker(evaluate, click, wait);
    return async (selector, inset = null) => {
        if (inset && Object.keys(inset).some((k) => k !== 'x' && k !== 'y'))
            throw Error('A click inset has only x and y');
        await at(
            `(first)=>{const e=document.querySelector(${JSON.stringify(selector)}),o=${JSON.stringify(inset)};if(!e)return null;if(first)e.scrollIntoView({block:'nearest'});const r=e.getBoundingClientRect();if(!o)return{x:r.x+r.width/2,y:r.y+r.height/2,within:e};let l=Math.max(0,r.left),t=Math.max(0,r.top),R=Math.min(innerWidth,r.right),B=Math.min(innerHeight,r.bottom);for(let n=e;n&&n!==document.body;n=n.parentElement){const s=getComputedStyle(n);if(n!==e&&(s.overflowX!=='visible'||s.overflowY!=='visible')){const c=n.getBoundingClientRect();l=Math.max(l,c.left);t=Math.max(t,c.top);R=Math.min(R,c.right);B=Math.min(B,c.bottom)}if(s.position==='fixed')break}const w=R-l,h=B-t;return w>0&&h>0?{x:l+(o.x==null?w/2:Math.min(o.x,w/2)),y:t+(o.y==null?h/2:Math.min(o.y,h/2)),within:e}:null}`,
        );
    };
};
// A Source position by text, for `clickAt`: in the first Source line holding `text`, scrolled to
// the middle of the pane and sideways until the character `offset` into it stands clear of the
// gutter and the pane's edge, half a pixel inside that character at its left edge, or with
// `after` at its right edge.
export const sourceTextPoint = (text, offset = 0, after = false) =>
    `(first)=>{for(const line of document.querySelectorAll('.cm-line')){const w=document.createTreeWalker(line,NodeFilter.SHOW_TEXT);let t;while((t=w.nextNode())){const at=t.data.indexOf(${JSON.stringify(text)});if(at<0)continue;const k=at+${offset},r=document.createRange();r.setStart(t,k);r.setEnd(t,k+1);if(first){line.scrollIntoView({block:'center'});const s=line.closest('.cm-scroller'),g=s.querySelector('.cm-gutters'),c=r.getBoundingClientRect(),from=(g?g.getBoundingClientRect().right:s.getBoundingClientRect().left)+16,to=s.getBoundingClientRect().left+s.clientWidth-16;if(c.left<from||c.right>to)s.scrollLeft+=c.left-from;}const c=r.getBoundingClientRect();return{x:${after}?c.right-0.5:c.x+0.5,y:c.y+c.height/2,within:line};}}return null}`;
// Select the already requested value with a real keyboard change. Tests may
// stage a value without an event; native source mutation still goes through the
// control's change handler and checked session command.
export async function commitChoice(browser, selector) {
    await browser.reveal(selector);
    const direction = await browser.evaluate(
        `(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e||e.matches(':disabled')||!e.getBoundingClientRect().height)throw Error('Select unavailable');const at=e.selectedIndex;if(at<0||e.options.length<2)throw Error('Choice unavailable');e.selectedIndex=at===0?1:at-1;e.focus();return at===0?'ArrowUp':'ArrowDown';})()`,
    );
    await browser.key(direction);
}

export async function withEditorBrowser(executable, run) {
    if (/firefox/.test(executable) && process.env.LITRYN_EDITOR_HEADLESS !== '1')
        return withFirefoxIme(
            async (browser) => {
                const { call, context, errors } = browser;
                const evaluate = async (expression) => {
                    const r = await call('script.evaluate', {
                        expression: `(async()=>JSON.stringify(await (${expression})))()`,
                        target: { context },
                        awaitPromise: true,
                    });
                    if (r.type === 'exception') throw Error(JSON.stringify(r));
                    return r.result.type === 'undefined' ? undefined : JSON.parse(r.result.value);
                };
                const key = async (value, modifiers = []) => {
                    const names = {
                        Alt: '\uE00A',
                        Control: '\uE009',
                        Meta: '\uE03D',
                        Shift: '\uE008',
                        Enter: '\uE007',
                        Backspace: '\uE003',
                        Delete: '\uE017',
                        ArrowLeft: '\uE012',
                        ArrowRight: '\uE014',
                        ArrowDown: '\uE015',
                        ArrowUp: '\uE013',
                        Escape: '\uE00C',
                        End: '\uE010',
                        Home: '\uE011',
                        F6: '\uE036',
                        Tab: '\uE004',
                    };
                    await call('input.performActions', {
                        context,
                        actions: [
                            {
                                type: 'key',
                                id: 'keyboard',
                                actions: [
                                    ...modifiers.map((m) => ({ type: 'keyDown', value: names[m] })),
                                    { type: 'keyDown', value: names[value] || value },
                                    { type: 'keyUp', value: names[value] || value },
                                    ...modifiers
                                        .slice()
                                        .reverse()
                                        .map((m) => ({ type: 'keyUp', value: names[m] })),
                                ],
                            },
                        ],
                    });
                };
                const wait = async (predicate) => {
                    for (let i = 0; i < 300; i++) {
                        if (await predicate()) return;
                        await pause(25);
                    }
                    throw Error('Browser condition timed out');
                };
                // A pressed pointer held across steps, so a page can be read mid-gesture.
                const pointer = (...steps) =>
                    call('input.performActions', {
                        context,
                        actions: [
                            {
                                type: 'pointer',
                                id: 'mouse',
                                parameters: { pointerType: 'mouse' },
                                actions: steps,
                            },
                        ],
                    });
                const heldMove = (at) => ({
                    type: 'pointerMove',
                    x: Math.round(at.x),
                    y: Math.round(at.y),
                    duration: 50,
                });
                const hold = (at) => pointer(heldMove(at), { type: 'pointerDown', button: 0 });
                const holdMove = (at) => pointer(heldMove(at));
                const release = (at) => pointer(heldMove(at), { type: 'pointerUp', button: 0 });
                const drag = (a, b) =>
                    call('input.performActions', {
                        context,
                        actions: [
                            {
                                type: 'pointer',
                                id: 'mouse',
                                parameters: { pointerType: 'mouse' },
                                actions: [
                                    {
                                        type: 'pointerMove',
                                        x: Math.round(a.x),
                                        y: Math.round(a.y),
                                        duration: 0,
                                    },
                                    { type: 'pointerDown', button: 0 },
                                    {
                                        type: 'pointerMove',
                                        x: Math.round(b.x),
                                        y: Math.round(b.y),
                                        duration: 150,
                                    },
                                    { type: 'pointerUp', button: 0 },
                                ],
                            },
                        ],
                    });
                const screenshot = async (filename) => {
                    const result = await call('browsingContext.captureScreenshot', {
                        context,
                        origin: 'viewport',
                    });
                    await fs.writeFile(filename, Buffer.from(result.data, 'base64'));
                };
                const files = async (selector, paths) => {
                    const r = await call('script.evaluate', {
                        expression: `document.querySelector(${JSON.stringify(selector)})`,
                        target: { context },
                        awaitPromise: false,
                    });
                    await call('input.setFiles', {
                        context,
                        element: { sharedId: r.result.sharedId },
                        files: paths,
                    });
                };
                await run({
                    call,
                    evaluate,
                    key,
                    type: browser.type,
                    files,
                    downloadDir: browser.downloadDir,
                    click: (x, y) => browser.click({ x, y }),
                    reveal: revealer(evaluate, (x, y) => browser.click({ x, y }), wait),
                    clickElement: stableClicker(evaluate, (x, y) => browser.click({ x, y }), wait),
                    clickAt: stablePointClicker(evaluate, (x, y) => browser.click({ x, y }), wait),
                    move: (x, y) =>
                        call('input.performActions', {
                            context,
                            actions: [
                                {
                                    type: 'pointer',
                                    id: 'mouse',
                                    parameters: { pointerType: 'mouse' },
                                    actions: [
                                        {
                                            type: 'pointerMove',
                                            x: Math.round(x),
                                            y: Math.round(y),
                                            duration: 0,
                                        },
                                    ],
                                },
                            ],
                        }),
                    drag,
                    hold,
                    holdMove,
                    release,
                    wait,
                    screenshot,
                    errors,
                    version: browser.platform.browser,
                    firefox: true,
                    activate: async () => {
                        await call('browsingContext.activate', { context });
                        browser.focus(await evaluate('document.title'));
                    },
                    navigate: async (url) => {
                        await browser.navigate(url);
                        // The app updates its title to the filename while startup completes.
                        // Match the current title in this isolated display, not a transient probe
                        // title. Retry only window discovery; never change the keyboard engine.
                        for (let attempt = 0; ; attempt++) {
                            try {
                                browser.focus(await evaluate('document.title'));
                                break;
                            } catch (error) {
                                if (
                                    attempt === 19 ||
                                    !String(error).includes('Expected exactly one probe window')
                                )
                                    throw error;
                                await pause(25);
                            }
                        }
                    },
                    viewport: browser.viewport,
                });
            },
            { desktopIme: false },
        );
    const firefox = /firefox/.test(executable),
        profile = await fs.mkdtemp(path.join(os.tmpdir(), 'litryn-editor-browser-'));
    const child = spawn(
        executable,
        firefox
            ? [
                  '--headless',
                  '--no-remote',
                  '--profile',
                  profile,
                  '--remote-debugging-port',
                  '0',
                  'about:blank',
              ]
            : [
                  '--headless=new',
                  '--disable-gpu',
                  '--disable-background-networking',
                  '--disable-component-update',
                  '--no-first-run',
                  '--remote-debugging-port=0',
                  `--user-data-dir=${profile}`,
                  'about:blank',
              ],
        { stdio: ['ignore', 'ignore', 'pipe'] },
    );
    let socket, failure;
    const diagnostics = browserDiagnostics(child, profile);
    try {
        const endpoint = await new Promise((resolve, reject) => {
            let text = '';
            const timer = setTimeout(
                () => reject(Error('Browser startup timeout ' + redactBrowserText(text))),
                15000,
            );
            child.once('error', reject);
            child.stderr.on('data', (chunk) => {
                text = (text + chunk).slice(-32768);
                const match = text.match(/(?:DevTools|WebDriver BiDi) listening on (ws:\/\/\S+)/);
                if (match) {
                    clearTimeout(timer);
                    resolve(match[1]);
                }
            });
        });
        let context;
        if (firefox) socket = new WebSocket(endpoint + '/session');
        else {
            const pages = await (
                await fetch(`http://127.0.0.1:${new URL(endpoint).port}/json`)
            ).json();
            const target = pages.find((p) => p.type === 'page');
            diagnostics.endpoint(endpoint, target);
            socket = new WebSocket(target.webSocketDebuggerUrl);
        }
        await new Promise((resolve, reject) => {
            socket.addEventListener('open', resolve, { once: true });
            socket.addEventListener('error', reject, { once: true });
        });
        socket.addEventListener('close', (event) =>
            diagnostics.note('socket-close', { code: event.code }),
        );
        socket.addEventListener('error', () => diagnostics.note('socket-error'));
        let serial = 0,
            acceptBeforeUnload = false,
            dialogCompletion = null;
        const pending = new Map(),
            errors = [];
        socket.addEventListener('message', (event) => {
            const m = JSON.parse(event.data),
                p = pending.get(m.id);
            diagnostics.event(m);
            if (
                acceptBeforeUnload &&
                m.method === 'Page.javascriptDialogOpening' &&
                m.params.type === 'beforeunload'
            ) {
                console.log(JSON.stringify({ reloadPrompt: m.params.type, accepted: true }));
                dialogCompletion = call('Page.handleJavaScriptDialog', { accept: true });
            }
            if (m.id)
                diagnostics.note('reply', {
                    id: m.id,
                    error: !!m.error,
                    errorText: m.result?.errorText
                        ? redactBrowserText(m.result.errorText)
                        : undefined,
                });
            if (p) {
                clearTimeout(p.timer);
                pending.delete(m.id);
                if (m.error) p.reject(Error(redactBrowserText(JSON.stringify(m))));
                else p.resolve(m.result);
            } else if (
                m.method === 'Runtime.exceptionThrown' ||
                (m.method === 'log.entryAdded' && m.params.level === 'error')
            )
                errors.push(m);
        });
        const call = (method, params = {}) =>
            new Promise((resolve, reject) => {
                const id = ++serial,
                    timer = setTimeout(() => {
                        pending.delete(id);
                        const error = Error('Browser command timeout ' + method);
                        diagnostics.note('timeout', { id, method });
                        void diagnostics.report(error, socket);
                        reject(error);
                    }, 30000);
                pending.set(id, { resolve, reject, timer });
                diagnostics.note('send', { id, method });
                socket.send(JSON.stringify({ id, method, params }));
            });
        let version;
        if (firefox) {
            const session = await call('session.new', { capabilities: {} });
            version = 'Firefox/' + session.capabilities.browserVersion;
            context = (await call('browsingContext.getTree')).contexts[0].context;
            await call('session.subscribe', { events: ['log.entryAdded'] });
        } else {
            await call('Runtime.enable');
            await call('Page.enable');
            version = (await call('Browser.getVersion')).product;
        }
        const evaluate = async (expression) => {
            const result = await call(
                firefox ? 'script.evaluate' : 'Runtime.evaluate',
                firefox
                    ? {
                          expression: `(async()=>JSON.stringify(await (${expression})))()`,
                          target: { context },
                          awaitPromise: true,
                      }
                    : { expression, returnByValue: true, awaitPromise: true },
            );
            if (result.exceptionDetails || result.type === 'exception')
                throw Error(JSON.stringify(result));
            return firefox
                ? result.result.type === 'undefined'
                    ? undefined
                    : JSON.parse(result.result.value)
                : result.result.value;
        };
        const actions = (actions) =>
            call('input.performActions', {
                context,
                actions: [{ type: 'key', id: 'keyboard', actions }],
            });
        const key = async (value, modifiers = []) => {
            if (firefox) {
                const names = {
                    Alt: '\uE00A',
                    Control: '\uE009',
                    Meta: '\uE03D',
                    Shift: '\uE008',
                    Enter: '\uE007',
                    Backspace: '\uE003',
                    Delete: '\uE017',
                    ArrowLeft: '\uE012',
                    ArrowRight: '\uE014',
                    ArrowDown: '\uE015',
                    ArrowUp: '\uE013',
                    Escape: '\uE00C',
                    End: '\uE010',
                    Home: '\uE011',
                    F6: '\uE036',
                    Tab: '\uE004',
                };
                await actions([
                    ...modifiers.map((m) => ({ type: 'keyDown', value: names[m] })),
                    { type: 'keyDown', value: names[value] || value },
                    { type: 'keyUp', value: names[value] || value },
                    ...modifiers
                        .slice()
                        .reverse()
                        .map((m) => ({ type: 'keyUp', value: names[m] })),
                ]);
            } else {
                const mask = modifiers.reduce(
                    (n, m) => n + ({ Control: 2, Meta: 4, Shift: 8, Alt: 1 }[m] || 0),
                    0,
                );
                const params = {
                    key: value,
                    modifiers: mask,
                    windowsVirtualKeyCode:
                        value.length === 1
                            ? value.toUpperCase().charCodeAt(0)
                            : {
                                  Enter: 13,
                                  Backspace: 8,
                                  Delete: 46,
                                  Escape: 27,
                                  End: 35,
                                  Home: 36,
                                  ArrowLeft: 37,
                                  ArrowUp: 38,
                                  ArrowRight: 39,
                                  ArrowDown: 40,
                                  F6: 117,
                              }[value] || 0,
                };
                await call('Input.dispatchKeyEvent', { type: 'keyDown', ...params });
                await call('Input.dispatchKeyEvent', { type: 'keyUp', ...params });
            }
        };
        const type = async (text) => {
            if (firefox) {
                // One bounded burst per command, as the deadline is per command.
                const characters = Array.from(text);
                for (let start = 0; start < characters.length; start += 64)
                    await actions(
                        characters.slice(start, start + 64).flatMap((value) => [
                            { type: 'keyDown', value },
                            { type: 'keyUp', value },
                        ]),
                    );
            } else await call('Input.insertText', { text });
        };
        const click = async (x, y) => {
            if (firefox)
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
                                    x: Math.round(x),
                                    y: Math.round(y),
                                    duration: 0,
                                },
                                { type: 'pointerDown', button: 0 },
                                { type: 'pointerUp', button: 0 },
                            ],
                        },
                    ],
                });
            else {
                await call('Input.dispatchMouseEvent', {
                    type: 'mousePressed',
                    x,
                    y,
                    button: 'left',
                    clickCount: 1,
                });
                await call('Input.dispatchMouseEvent', {
                    type: 'mouseReleased',
                    x,
                    y,
                    button: 'left',
                    clickCount: 1,
                });
            }
        };
        // A pressed pointer held across steps, so a page can be read mid-gesture.
        const heldStep = (at) => ({
            type: 'pointerMove',
            x: Math.round(at.x),
            y: Math.round(at.y),
            duration: 50,
        });
        const pointer = (...steps) =>
            call('input.performActions', {
                context,
                actions: [
                    {
                        type: 'pointer',
                        id: 'mouse',
                        parameters: { pointerType: 'mouse' },
                        actions: steps,
                    },
                ],
            });
        const hold = async (at) => {
            if (firefox) return pointer(heldStep(at), { type: 'pointerDown', button: 0 });
            await call('Input.dispatchMouseEvent', { type: 'mouseMoved', ...at, buttons: 0 });
            await call('Input.dispatchMouseEvent', {
                type: 'mousePressed',
                ...at,
                button: 'left',
                clickCount: 1,
            });
        };
        const holdMove = (at) =>
            firefox
                ? pointer(heldStep(at))
                : call('Input.dispatchMouseEvent', {
                      type: 'mouseMoved',
                      ...at,
                      button: 'left',
                      buttons: 1,
                  });
        const release = async (at) => {
            if (firefox) return pointer(heldStep(at), { type: 'pointerUp', button: 0 });
            await holdMove(at);
            await call('Input.dispatchMouseEvent', {
                type: 'mouseReleased',
                ...at,
                button: 'left',
                clickCount: 1,
            });
        };
        const drag = async (a, b) => {
            if (firefox)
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
                                    x: Math.round(a.x),
                                    y: Math.round(a.y),
                                    duration: 0,
                                },
                                { type: 'pointerDown', button: 0 },
                                {
                                    type: 'pointerMove',
                                    x: Math.round(b.x),
                                    y: Math.round(b.y),
                                    duration: 150,
                                },
                                { type: 'pointerUp', button: 0 },
                            ],
                        },
                    ],
                });
            else await dragChrome(call, a, b);
        };
        // About 7.5 s by default; a step that waits for work bounded by design can ask for more.
        const wait = async (predicate, attempts = 300) => {
            for (let i = 0; i < attempts; i++) {
                if (await predicate()) return;
                await pause(25);
            }
            throw Error('Browser condition timed out');
        };
        const navigate = async (url, options = {}) => {
            diagnostics.navigation(url);
            acceptBeforeUnload = options.acceptBeforeUnload === true;
            dialogCompletion = null;
            try {
                if (firefox) {
                    await call('browsingContext.navigate', { context, url, wait: 'complete' });
                    await call('browsingContext.activate', { context });
                } else await navigateChrome(call, url);
                await dialogCompletion;
            } finally {
                acceptBeforeUnload = false;
            }
        };
        const downloadDir = path.join(profile, 'downloads');
        await fs.mkdir(downloadDir);
        if (!firefox)
            await call('Browser.setDownloadBehavior', {
                behavior: 'allow',
                downloadPath: downloadDir,
            });
        const files = async (selector, paths) => {
            if (firefox) {
                const r = await call('script.evaluate', {
                    expression: `document.querySelector(${JSON.stringify(selector)})`,
                    target: { context },
                    awaitPromise: false,
                });
                await call('input.setFiles', {
                    context,
                    element: { sharedId: r.result.sharedId },
                    files: paths,
                });
            } else {
                await call('DOM.enable');
                const root = await call('DOM.getDocument');
                const node = await call('DOM.querySelector', {
                    nodeId: root.root.nodeId,
                    selector,
                });
                await call('DOM.setFileInputFiles', { nodeId: node.nodeId, files: paths });
            }
        };
        const viewport = (width, height) =>
            call(
                firefox ? 'browsingContext.setViewport' : 'Emulation.setDeviceMetricsOverride',
                firefox
                    ? { context, viewport: { width, height }, devicePixelRatio: 1 }
                    : { width, height, deviceScaleFactor: 1, mobile: false },
            );
        const screenshot = async (filename) => {
            const result = await call(
                firefox ? 'browsingContext.captureScreenshot' : 'Page.captureScreenshot',
                firefox ? { context, origin: 'viewport' } : { format: 'png' },
            );
            await fs.writeFile(filename, Buffer.from(result.data, 'base64'));
        };
        return await run({
            call,
            evaluate,
            key,
            type,
            click,
            reveal: revealer(evaluate, click, wait),
            clickElement: stableClicker(evaluate, click, wait),
            clickAt: stablePointClicker(evaluate, click, wait),
            move: (x, y) =>
                call(
                    firefox ? 'input.performActions' : 'Input.dispatchMouseEvent',
                    firefox
                        ? {
                              context,
                              actions: [
                                  {
                                      type: 'pointer',
                                      id: 'mouse',
                                      parameters: { pointerType: 'mouse' },
                                      actions: [
                                          {
                                              type: 'pointerMove',
                                              x: Math.round(x),
                                              y: Math.round(y),
                                              duration: 0,
                                          },
                                      ],
                                  },
                              ],
                          }
                        : { type: 'mouseMoved', x, y },
                ),
            drag,
            hold,
            holdMove,
            release,
            wait,
            navigate,
            activate: () =>
                firefox ? call('browsingContext.activate', { context }) : call('Page.bringToFront'),
            viewport,
            screenshot,
            errors,
            version,
            firefox,
            files,
            downloadDir,
        });
    } catch (error) {
        failure = error;
        await diagnostics.report(error, socket);
        throw error;
    } finally {
        try {
            socket?.close();
            const exited =
                child.exitCode !== null || child.signalCode !== null
                    ? Promise.resolve()
                    : new Promise((resolve) => child.once('exit', resolve));
            child.kill();
            await exited;
            await fs.rm(profile, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 });
        } catch (error) {
            if (!failure) throw error;
            console.error('Browser cleanup failed: ' + redactBrowserText(error.message));
        }
    }
}

// Every accepted edit composes the one final layout. Wait for that publication to
// be installed and idle; never issue a user intention to obtain it.
export async function awaitPublication(browser, app, exhausted = 0) {
    if (exhausted) {
        await browser.wait(
            () =>
                app.snapshot().preview === 'outdated' &&
                app.snapshot().usage.exhausted === exhausted,
        );
        await browser.wait(() =>
            browser.evaluate(
                'document.querySelector("#document-pane").getAttribute("aria-busy")==="false"',
            ),
        );
        return;
    }
    await browser.wait(() => app.snapshot().preview === 'current');
    await browser.wait(() =>
        browser.evaluate(
            `(()=>{const p=document.querySelector('#native-frame')?.contentWindow?.litrynPreview;return p?.isActive()&&p.identity.publication===${JSON.stringify(app.snapshot().artifact?.publication)}&&document.querySelector('#document-pane').getAttribute('aria-busy')==='false';})()`,
        ),
    );
}

// New and Open start on the canvas. Journeys that use the source pane choose Split
// through the real view control, as a person does.
export async function chooseSplit(browser) {
    await browser.wait(() =>
        browser.evaluate(
            '!!document.querySelector("[data-mode=split]")&&!!document.querySelector(".cm-content")',
        ),
    );
    // Narrow layouts hide Split and present Source in its place.
    await browser.clickElement(
        (await browser.evaluate(
            `document.querySelector('[data-mode=split]').getBoundingClientRect().width>0`,
        ))
            ? '[data-mode=split]'
            : '[data-mode=source]',
    );
    await browser.wait(() =>
        browser.evaluate(
            '["split","source"].includes(document.querySelector("#workspace").dataset.mode)',
        ),
    );
}

// The browser-owned route redirects once to its tokenized page during load, so an evaluation
// can land during that navigation. Only this readiness probe tolerates it.
export async function awaitEditorLoaded(browser) {
    await browser.wait(async () => {
        try {
            return await browser.evaluate('!!document.querySelector(".cm-content")');
        } catch {
            return false;
        }
    });
}

// A publication's outline, graph, format and location queries follow its adoption, one after
// another. While one runs, object handles are inert and query-gated controls are disabled, so
// a gesture landing then does nothing. Wait for a short window with no request in flight.
export const queriesQuiet = (browser) =>
    browser.wait(() =>
        browser.evaluate(
            `(async()=>{if(!window.litrynTestFetches){const c=window.litrynTestFetches={active:0},o=window.fetch;window.fetch=async(...a)=>{c.active++;try{return await o(...a);}finally{c.active--;}};}for(let i=0;i<8;i++){if(window.litrynTestFetches.active)return false;await new Promise(r=>setTimeout(r,25));}return true;})()`,
        ),
    );

// Gallery order is presentation, not fixture identity. Deliver a real gesture to
// the one visible named example; never call its handler or bypass Open/trust.
export async function clickExample(browser, name) {
    const point = await browser.evaluate(
        `(()=>{const matches=[...document.querySelectorAll('#example-list button')].filter(e=>e.textContent===${JSON.stringify(name)});if(matches.length!==1)throw Error('Expected one named example');const e=matches[0];if(e.matches(':disabled'))throw Error('Example disabled');e.scrollIntoView({block:'nearest'});const r=e.getBoundingClientRect(),x=r.x+r.width/2,y=r.y+r.height/2;if(r.width<=0||r.height<=0||!e.contains(document.elementFromPoint(x,y)))throw Error('Example not available for input');return{x,y};})()`,
    );
    await browser.click(point.x, point.y);
}
