import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { execFileSync, spawn } from 'node:child_process';
import { randomUUID } from 'node:crypto';
import {
    browserDiagnostics,
    chromeLogEntry,
    firefoxLoadLeft,
    redactBrowserText,
} from './editor_browser_diagnostics.mjs';
import { throttledCommand, withFirefoxIme } from './ime_platform_driver.mjs';
import { fieldControl, hook, hookKey, jsHook } from './editor_hooks.mjs';
import { browserEnvironment, temporaryDirectory } from './temporary_directory.mjs';

import {
    clicksBidi,
    clicksChrome,
    rightClickChrome,
    wheelBidi,
    wheelChrome,
} from './editor_pointer_actions.mjs';

export const pause = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
/** What `read` finds, waited for until it finds something. Read once more after a wait of its own,
 * what a page shows can be gone for a moment: a new publication's handles follow its pages. */
export async function found(b, read) {
    let value = null;
    await b.wait(async () => (value = await read()) !== null);
    return value;
}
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
// Controls inside closed menus, disclosure sections or tabs are opened through real clicks on
// what opens them, outermost first, as a person would; this grants no authority. A closed
// container is a `details` that is not open (opened by its summary), a hidden menu (`role=menu`,
// opened by the popup button whose ARIA controls reference names it: a menu bar's menu, a menu
// button's list), a hidden tab panel (opened by its tab) or a hidden disclosure body (opened by
// the collapsed button whose ARIA controls reference names it: a Properties section's head).
const CLOSED_OPENER = `(e)=>{const disclosure=(n)=>n.hidden&&n.id&&[...document.querySelectorAll('[aria-expanded=false][aria-controls]')].find((t)=>t.getAttribute('aria-controls')===n.id);let closed=null;for(let n=e?.parentElement;n;n=n.parentElement){if(n.matches('details')&&!n.open)closed=n;else if(n.matches('[role=menu]')&&(n.hidden||!n.getClientRects().length))closed=n;else if(n.matches('[role=tabpanel]')&&n.hidden)closed=n;else if(disclosure(n))closed=n;}if(!closed)return null;if(closed.matches('details'))return closed.querySelector(':scope>summary');const opener=closed.matches('[role=tabpanel]')?'[role=tab]':closed.matches('[role=menu]')?'[aria-haspopup]':'[aria-expanded=false]';return [...document.querySelectorAll(opener)].find((t)=>t.getAttribute('aria-controls')===closed.id);}`;
// The events an opener's click delivers, recorded from before it until it opens what it opens:
// what a reveal that never opens reports.
const REVEAL_RECORD = `(()=>{const d=(e)=>e instanceof Element?e.tagName.toLowerCase()+(e.id?'#'+e.id:'')+(e.dataset.test?'['+e.dataset.test+']':''):String(e);const log=[];const at=performance.now();const note=(e)=>log.push(Math.round(performance.now()-at)+' '+e.type+' '+d(e.target)+(e.detail!=null&&e.type==='click'?' detail '+e.detail:''));const types=['pointerdown','pointerup','mousedown','mouseup','click','focusin','keydown'];for(const t of types)window.addEventListener(t,note,true);const watch=new MutationObserver((ms)=>{for(const m of ms)log.push(Math.round(performance.now()-at)+' '+m.attributeName+' '+d(m.target)+' '+m.target.getAttribute(m.attributeName))});watch.observe(document.body,{subtree:true,attributes:true,attributeFilter:['hidden','aria-expanded']});window.__litrynReveal={log,stop(){for(const t of types)window.removeEventListener(t,note,true);watch.disconnect();return{log,active:d(document.activeElement),hasFocus:document.hasFocus()}}};})()`;
// Brings an element into view with room around it: one outside the window, or closer than M
// pixels to the edge of a panel scrolling it (where the panel's overlay scrollbar, a sticky row or
// the next reflow may take the press), is scrolled to the middle; one clear of them stays put.
const INTO_VIEW = `(e)=>{const M=32,r=e.getBoundingClientRect();let clear=r.top>=0&&r.bottom<=innerHeight&&r.left>=0&&r.right<=innerWidth;for(let n=e.parentElement;clear&&n&&n!==document.body;n=n.parentElement){const s=getComputedStyle(n);if(/auto|scroll/.test(s.overflowY+s.overflowX)){const c=n.getBoundingClientRect();clear=r.top>=c.top+M&&r.bottom<=c.bottom-M&&r.left>=c.left&&r.right<=c.right}}if(!clear)e.scrollIntoView({block:'center',inline:'nearest'})}`;
const revealer = (evaluate, click, wait) => async (selector) => {
    // A control a part still loading builds (a Properties scope, a lazily loaded section) is
    // waited for: revealing nothing would leave it closed when it comes.
    await wait(() => evaluate(`!!document.querySelector(${JSON.stringify(selector)})`));
    for (let depth = 0; depth < 8; depth++) {
        const p = await evaluate(
            `(()=>{const o=(${CLOSED_OPENER})(document.querySelector(${JSON.stringify(selector)}));if(!o)return null;(${INTO_VIEW})(o);const r=o.getBoundingClientRect();return{x:r.x+Math.min(20,r.width/2),y:r.y+r.height/2};})()`,
        );
        if (!p) return;
        await evaluate(REVEAL_RECORD);
        await click(p.x, p.y);
        try {
            await wait(
                async () =>
                    !(await evaluate(
                        `(()=>{const o=(${CLOSED_OPENER})(document.querySelector(${JSON.stringify(selector)}));return !!o&&o.contains(document.elementFromPoint(${p.x},${p.y}));})()`,
                    )),
            );
        } catch (error) {
            const record = await evaluate('window.__litrynReveal.stop()').catch(() => null);
            throw Error(
                `Clicking what opens ${selector} at ${p.x},${p.y} never opened it: ${JSON.stringify(record)}`,
                { cause: error },
            );
        }
        await evaluate('window.__litrynReveal.stop()');
    }
    throw Error('Could not reveal ' + selector);
};
// An element by its tag, id, test name and classes, as a failed click names what it hit.
const NAMED = `(e)=>e?e.tagName.toLowerCase()+(e.id?'#'+e.id:'')+(e.dataset?.test?'['+e.dataset.test+']':'')+(e.className&&typeof e.className==='string'?'.'+e.className.split(' ').join('.'):''):null`;
// A real click at the point `measure` names, once that point stands still: measured twice an
// animation frame apart (a render, a smooth scroll after a focus change, a reflow, or a scroll
// into view the editor applies at its next frame after a reveal or Undo may move it between a
// measurement and the click, which then lands beside it) and hit there. `measure` is the source
// of an in-page function `(first) => ({ x, y, within } | null)`: with `first` it may scroll its
// target into view first; `within` is the element the point must hit. A frame that does not come
// within 100 ms (Firefox pauses them while a download takes the window's focus) counts as one, so
// the measurement never waits on a paused page. A point that never stands still says how it was
// measured last: where (null: `measure` found nothing) and the element hit there.
const stablePointClicker = (evaluate, click, wait) => async (measure) => {
    let last = null;
    const still = async () => {
        last = await evaluate(
            `new Promise((done)=>{const m=(${measure});const frame=(next)=>{let ran=false;const go=()=>{if(!ran){ran=true;next()}};requestAnimationFrame(go);setTimeout(go,100)};const a=m(true);frame(()=>frame(()=>{const b=m(false),e=b&&document.elementFromPoint(b.x,b.y),at=(p)=>p&&{x:p.x,y:p.y};done({first:at(a),then:at(b),hit:(${NAMED})(e),still:!!(a&&b&&a.x===b.x&&a.y===b.y&&b.within.contains(e))})}))})`,
        );
        return last.still;
    };
    await wait(still).catch((cause) => {
        throw Error(`The point never stood still to be clicked: ${JSON.stringify(last)}`, {
            cause,
        });
    });
    await click(last.then.x, last.then.y);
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
            `(first)=>{const e=document.querySelector(${JSON.stringify(selector)}),o=${JSON.stringify(inset)};if(!e)return null;if(first)(${INTO_VIEW})(e);const r=e.getBoundingClientRect();if(!o)return{x:r.x+r.width/2,y:r.y+r.height/2,within:e};let l=Math.max(0,r.left),t=Math.max(0,r.top),R=Math.min(innerWidth,r.right),B=Math.min(innerHeight,r.bottom);for(let n=e;n&&n!==document.body;n=n.parentElement){const s=getComputedStyle(n);if(n!==e&&(s.overflowX!=='visible'||s.overflowY!=='visible')){const c=n.getBoundingClientRect();l=Math.max(l,c.left);t=Math.max(t,c.top);R=Math.min(R,c.right);B=Math.min(B,c.bottom)}if(s.position==='fixed')break}const w=R-l,h=B-t;return w>0&&h>0?{x:l+(o.x==null?w/2:Math.min(o.x,w/2)),y:t+(o.y==null?h/2:Math.min(o.y,h/2)),within:e}:null}`,
        ).catch(async (error) => {
            // What stood at the element's middle instead, and where it was.
            const seen = await evaluate(
                `(()=>{const d=${NAMED},e=document.querySelector(${JSON.stringify(selector)});if(!e)return'missing';const r=e.getBoundingClientRect(),x=r.x+r.width/2,y=r.y+r.height/2;return JSON.stringify({rect:[r.x,r.y,r.width,r.height].map(Math.round),view:[innerWidth,innerHeight],hit:d(document.elementFromPoint(x,y)),disabled:!!e.disabled,hidden:!!e.closest('[hidden]'),active:d(document.activeElement)})})()`,
            ).catch(() => 'unread');
            throw Error(`${selector} never stood still to be clicked: ${seen}`, { cause: error });
        });
    };
};
// A Source position by text, for `clickAt`: in the first Source line holding `text`, scrolled to
// the middle of the pane and sideways until the character `offset` into it stands clear of the
// gutter and the pane's edge, half a pixel inside that character at its left edge, or with
// `after` at its right edge. The text is the line's whole: a line just scrolled to is drawn plain
// and gets its colours a moment later, a number then standing in an element of its own.
export const sourceTextPoint = (text, offset = 0, after = false) =>
    `(first)=>{for(const line of document.querySelectorAll('.cm-line')){const at=line.textContent.indexOf(${JSON.stringify(text)});if(at<0)continue;const w=document.createTreeWalker(line,NodeFilter.SHOW_TEXT),r=document.createRange();let t=w.nextNode(),k=at+${offset};for(;k>=t.data.length;t=w.nextNode())k-=t.data.length;r.setStart(t,k);r.setEnd(t,k+1);if(first){line.scrollIntoView({block:'center'});const s=line.closest('.cm-scroller'),g=s.querySelector('.cm-gutters'),c=r.getBoundingClientRect(),from=(g?g.getBoundingClientRect().right:s.getBoundingClientRect().left)+16,to=s.getBoundingClientRect().left+s.clientWidth-16;if(c.left<from||c.right>to)s.scrollLeft+=c.left-from;}const c=r.getBoundingClientRect();return{x:${after}?c.right-0.5:c.x+0.5,y:c.y+c.height/2,within:line};}return null}`;
// Select the already requested value with a real keyboard change. Tests may
// stage a value without an event; native source mutation still goes through the
// control's change handler and checked session command. A kit dropdown opens on
// its staged value with Arrow Down and chooses it with Enter.
// A kit dropdown chosen with the keyboard, as a person does: ArrowDown opens its menu, Home goes
// to the first choice it offers, ArrowDown steps to the one asked, and Enter chooses it.
// Answers the editor's Ask dialog (the one value an insert needs: Link…'s address, Table…'s size, a
// figure's label) with `value` each time it opens, through its own field and action button: for
// journeys whose subject is what the insert writes. Evaluate it in the page before the insert.
export const answerAsks = (value) =>
    `(()=>{window.litrynAskAnswer=${JSON.stringify(value)};if(window.litrynAskWatch)return;const answer=()=>{const d=document.querySelector(${jsHook('ask.dialog')});if(!d)return;if(!d.open){delete d.dataset.answered;return}if(d.dataset.answered)return;d.dataset.answered='1';const i=d.querySelector(${JSON.stringify(fieldControl('ask.value'))});i.value=window.litrynAskAnswer;i.dispatchEvent(new Event('input',{bubbles:true}));d.querySelector(${jsHook('ask.confirm')}).click()};window.litrynAskWatch=new MutationObserver(answer);window.litrynAskWatch.observe(document.body,{subtree:true,childList:true,attributes:true,attributeFilter:['open']})})()`;

export async function chooseFromMenu(browser, selector, value) {
    await browser.reveal(selector);
    const at = `(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e||e.matches(':disabled'))return -1;return e.choices.filter(c=>!c.disabled).findIndex(c=>c.value===${JSON.stringify(value)})})()`;
    await browser.wait(async () => (await browser.evaluate(at)) >= 0);
    const index = await browser.evaluate(at);
    await browser.evaluate(`document.querySelector(${JSON.stringify(selector)}).focus()`);
    await browser.key('ArrowDown');
    await browser.key('Home');
    for (let i = 0; i < index; i++) await browser.key('ArrowDown');
    await browser.key('Enter');
}

/** Chooses `value` in a kit dropdown or a select with the keyboard, once the control is enabled
 * and offers it, and waits until the control holds it. A select's value with no option counts as
 * before its first. */
export async function chooseValue(browser, selector, value) {
    await browser.reveal(selector);
    const offered = `(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e||e.matches(':disabled'))return -1;const list=e.choices??[...e.options];return list.filter(c=>!c.disabled).findIndex(c=>c.value===${JSON.stringify(value)})})()`;
    await browser.wait(async () => (await browser.evaluate(offered)) >= 0);
    if (await browser.evaluate(`!!document.querySelector(${JSON.stringify(selector)}).choices`))
        await chooseFromMenu(browser, selector, value);
    else {
        // A select changes at each key: only the keys from its value to the one asked are pressed.
        const [from, to] = await browser.evaluate(
            `(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.focus();const o=[...e.options].filter(o=>!o.disabled);return [o.findIndex(o=>o.value===e.value),o.findIndex(o=>o.value===${JSON.stringify(value)})]})()`,
        );
        if (from < 0) await browser.key('Home');
        for (let i = Math.max(from, 0); i < to; i++) await browser.key('ArrowDown');
        for (let i = from; i > to; i--) await browser.key('ArrowUp');
        await browser.key('Tab');
    }
    await browser.wait(() =>
        browser.evaluate(
            `document.querySelector(${JSON.stringify(selector)}).value===${JSON.stringify(value)}`,
        ),
    );
}

/** Opens Advanced publication (the story list, its composer, Show all pages and Refresh) from the
 * Properties menu, unless it is open. */
export async function openAdvanced(browser) {
    const open = `document.querySelector(${jsHook('properties.advanced')}).open`;
    if (await browser.evaluate(open)) return;
    await browser.reveal(hook('dock.menu'));
    await browser.evaluate(`document.querySelector(${jsHook('dock.menu')}).focus()`);
    await browser.key('ArrowDown');
    await browser.key('Enter');
    await browser.wait(() => browser.evaluate(open));
}

export async function commitChoice(browser, selector) {
    await browser.reveal(selector);
    const direction = await browser.evaluate(
        `(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e||e.matches(':disabled')||!e.getBoundingClientRect().height)throw Error('Select unavailable');if(e.matches('.kit-dropdown__trigger')){e.focus();return 'menu';}const at=e.selectedIndex;if(at<0||e.options.length<2)throw Error('Choice unavailable');e.selectedIndex=at===0?1:at-1;e.focus();return at===0?'ArrowUp':'ArrowDown';})()`,
    );
    if (direction !== 'menu') return browser.key(direction);
    await browser.key('ArrowDown');
    await browser.key('Enter');
}

// `options.cpuQuota` holds the browser's processes to that share of one CPU (see
// ime_platform_driver.mjs, throttledCommand).
// A key held down `count` presses long, one every `interval` ms, as a keyboard's autorepeat
// sends it (each press after the first a repeat), then let go: WebDriver BiDi's actions.
const repeatBidi = async (call, context, value, count, interval) => {
    const code = { Backspace: '\uE003', Delete: '\uE017', Enter: '\uE007' }[value] ?? value;
    // BiDi pauses start after dispatch. Bound each command independently so
    // dispatch delays on thousands of presses cannot exhaust one deadline.
    // The device stays down across commands, including the intervening pause.
    for (let start = 0; start < count; start += 128) {
        const end = Math.min(start + 128, count);
        const actions = [];
        for (let i = start; i < end; i++) {
            if (i) actions.push({ type: 'pause', duration: interval });
            actions.push({ type: 'keyDown', value: code });
        }
        if (end === count) actions.push({ type: 'keyUp', value: code });
        await call(
            'input.performActions',
            { context, actions: [{ type: 'key', id: 'keyboard', actions }] },
            30000 + (end - start) * interval,
        );
    }
};

// Every page keeps a ring of its last 64 requests to the worker (transport.ts `litrynRequestRing`),
// read into the failure record: what the page asked, when, and whether it was answered.
const REQUEST_RING = '()=>{globalThis.litrynRequestRing=[]}';

// Every page counts the wheel turns any of its frames hears, on its top window: a wheel the driver
// turns resolves once the page has heard it (`heardWheel`), so a scroll read while the page was too
// busy to take it is never one the wheel left alone (`stillScroll`).
const WHEEL_HEARD =
    "()=>{addEventListener('wheel',()=>{try{top.litrynWheels=(top.litrynWheels??0)+1}catch{}},{capture:true,passive:true})}";
const wheelsHeard = (evaluate) => evaluate('globalThis.litrynWheels ?? 0', 2000);
/** Turns the wheel (`turn`), then waits, up to two seconds, until the page has heard it. */
async function heardWheel(evaluate, turn) {
    const before = await wheelsHeard(evaluate).catch(() => null);
    await turn();
    if (before === null) return;
    for (let i = 0; i < 80; ++i) {
        if ((await wheelsHeard(evaluate).catch(() => Infinity)) > before) return;
        await pause(25);
    }
}
const requestsOf = async (evaluate) => {
    try {
        return await evaluate('globalThis.litrynRequestRing ?? null', 2000);
    } catch (error) {
        return { unavailable: redactBrowserText(error.message) };
    }
};

// The view follows the caret an edit, an Undo or a reveal places only in the next frame (EDITOR_APP
// "The caret"), which takes back a scroll a journey made before it. So an evaluation that scrolls
// waits until the shown page has drawn that frame and the one after, which settles the view; a page
// whose frames are paused (Firefox's, while a download takes the window's focus) has half a second
// for each.
const OWN_SCROLL = /scrollIntoView|scrollTo\(|scrollBy\(/;
const SETTLED = `(()=>{const w=document.querySelector(${jsHook('preview.frame')})?.contentWindow;if(!w?.litrynPreview)return;const drawn=()=>new Promise((done)=>{w.requestAnimationFrame(done);setTimeout(done,500)});return drawn().then(drawn).then(()=>{})})()`;
const settledScroll = (evaluate) => async (expression, deadline) => {
    if (OWN_SCROLL.test(expression)) await evaluate(SETTLED, deadline);
    return evaluate(expression, deadline);
};

export async function withEditorBrowser(executable, run, { cpuQuota } = {}) {
    if (/firefox/.test(executable) && process.env.LITRYN_EDITOR_HEADLESS !== '1')
        return withFirefoxIme(
            async (browser) => {
                const { call, context, errors } = browser;
                // `deadline` (ms) lengthens one evaluation's wait, for observations of a large page.
                const evaluate = async (expression, deadline) => {
                    const r = await call(
                        'script.evaluate',
                        {
                            expression: `(async()=>JSON.stringify(await (${expression})))()`,
                            target: { context },
                            awaitPromise: true,
                        },
                        deadline,
                    );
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
                        PageUp: '\uE00E',
                        PageDown: '\uE00F',
                        F6: '\uE036',
                        F10: '\uE03A',
                        Tab: '\uE004',
                        NumpadAdd: '\uE025',
                        NumpadSubtract: '\uE027',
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
                const wait = async (predicate, attempts = 300) => {
                    for (let i = 0; i < attempts; i++) {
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
                // The second press of a double click (`count`) stands where the first did: Firefox
                // counts the clicks anew after any move.
                const hold = (at, count = 1) =>
                    pointer(...(count > 1 ? [] : [heldMove(at)]), {
                        type: 'pointerDown',
                        button: 0,
                    });
                const holdMove = (at) => pointer(heldMove(at));
                // Lets go where the pointer stands, as release() above; `move` moves to `at` first.
                const release = (at, move = false) =>
                    pointer(...(move ? [heldMove(at)] : []), { type: 'pointerUp', button: 0 });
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
                await call('script.addPreloadScript', { functionDeclaration: REQUEST_RING });
                await call('script.addPreloadScript', { functionDeclaration: WHEEL_HEARD });
                try {
                    await journey();
                } catch (error) {
                    const pageRequests = await requestsOf(evaluate);
                    console.error(
                        redactBrowserText(JSON.stringify({ pageRequests, failed: error.message })),
                    );
                    throw error;
                }
                async function journey() {
                    await run({
                        call,
                        evaluate: settledScroll(evaluate),
                        key,
                        repeat: (value, count, interval) =>
                            repeatBidi(call, context, value, count, interval),
                        type: browser.type,
                        files,
                        downloadDir: browser.downloadDir,
                        click: (x, y, options) =>
                            options?.modifiers?.length
                                ? clicksBidi(call, context, x, y, options)
                                : browser.click({ x, y }),
                        rightClick: (x, y) => clicksBidi(call, context, x, y, { button: 2 }),
                        clicks: (x, y, options) => clicksBidi(call, context, x, y, options),
                        wheel: (x, y, deltaY, modifiers) =>
                            heardWheel(evaluate, () =>
                                wheelBidi(call, context, x, y, deltaY, modifiers),
                            ),
                        reveal: revealer(evaluate, (x, y) => browser.click({ x, y }), wait),
                        clickElement: stableClicker(
                            evaluate,
                            (x, y) => browser.click({ x, y }),
                            wait,
                        ),
                        clickAt: stablePointClicker(
                            evaluate,
                            (x, y) => browser.click({ x, y }),
                            wait,
                        ),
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
                            await browser.focus(await evaluate('document.title'));
                        },
                        navigate: async (url) => {
                            // The window takes the keyboard through the helper's real click. On a
                            // browser's first, blank page it is given before the navigation and kept
                            // through it: a click on the page starting would be a person's gesture
                            // there, which dismisses a refusal its start shows. Later, the page's own
                            // title names the window once it has loaded. Retry only window discovery
                            // while the title settles; never change the keyboard engine.
                            const blank = (await evaluate('location.href')) === 'about:blank';
                            if (!blank) await browser.navigate(url);
                            const title = blank ? `Litryn blank ${randomUUID()}` : null;
                            if (title) await evaluate(`document.title=${JSON.stringify(title)}`);
                            for (let attempt = 0; ; attempt++) {
                                try {
                                    await browser.focus(
                                        title ?? (await evaluate('document.title')),
                                    );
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
                            if (blank) await browser.navigate(url);
                        },
                        viewport: browser.viewport,
                    });
                }
            },
            { desktopIme: false, cpuQuota },
        );
    const firefox = /firefox/.test(executable),
        profile = temporaryDirectory('litryn-editor-browser-');
    const downloadDir = path.join(profile, 'downloads');
    await fs.mkdir(downloadDir);
    // Firefox saves a download in the folder its profile names, not its own default one (a snap's
    // ~/snap/firefox/common/Downloads included), where downloadCheck looks for it.
    if (firefox)
        await fs.writeFile(
            path.join(profile, 'user.js'),
            `user_pref("browser.download.folderList", 2);\nuser_pref("browser.download.dir", ${JSON.stringify(downloadDir)});\nuser_pref("browser.download.useDownloadDir", true);\n`,
        );
    const child = spawn(
        ...throttledCommand(
            executable,
            cpuQuota,
            firefox
                ? [
                      // A window of its own on $DISPLAY (an Xvfb one), for a page that must hold
                      // real focus; the browser's input settings stay as they are.
                      ...(process.env.LITRYN_FIREFOX_WINDOWED === '1' ? [] : ['--headless']),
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
        ),
        { env: browserEnvironment(), stdio: ['ignore', 'ignore', 'pipe'] },
    );
    let socket, failure;
    let pageRequests = async () => null;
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
        // A windowed Firefox holds the keyboard as a window a person clicked does: one click on
        // its blank first page (xdotool, on the window manager's display).
        if (firefox && process.env.LITRYN_FIREFOX_WINDOWED === '1')
            execFileSync(
                'sh',
                [
                    '-c',
                    'W=$(xdotool search --sync --onlyvisible --class firefox | tail -1) && xdotool windowactivate --sync "$W" && eval "$(xdotool getwindowgeometry --shell "$W")" && xdotool mousemove $((X + WIDTH / 2)) $((Y + HEIGHT / 2)) click 1',
                ],
                { stdio: 'ignore', timeout: 15000 },
            );
        socket.addEventListener('close', (event) =>
            diagnostics.note('socket-close', { code: event.code }),
        );
        socket.addEventListener('error', () => diagnostics.note('socket-error'));
        let serial = 0,
            acceptBeforeUnload = false,
            dialogCompletion = null;
        // Every error the page reports, in Firefox's log entry form (chromeLogEntry); Chrome's
        // attached frames and workers by session.
        const pending = new Map(),
            errors = [],
            targets = new Map(),
            // A protocol event's listeners, by method (`on`): a measurement's trace chunks.
            listeners = new Map();
        socket.addEventListener('message', (event) => {
            const m = JSON.parse(event.data),
                p = pending.get(m.id);
            diagnostics.event(m);
            if (m.method) listeners.get(m.method)?.(m.params);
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
            } else if (firefox) {
                if (
                    m.method === 'log.entryAdded' &&
                    m.params.level === 'error' &&
                    !firefoxLoadLeft(m)
                )
                    errors.push(m);
            } else {
                if (m.method === 'Target.attachedToTarget') watch(m.params, m.sessionId);
                else if (m.method === 'Target.detachedFromTarget')
                    targets.delete(m.params.sessionId);
                const entry = chromeLogEntry(m, m.sessionId ? targets.get(m.sessionId) : 'page');
                if (entry) errors.push(entry);
            }
        });
        // `sessionId` addresses a Chrome target attached to the page (a frame or a worker).
        const call = (method, params = {}, deadline = 30000, sessionId) =>
            new Promise((resolve, reject) => {
                const id = ++serial,
                    timer = setTimeout(() => {
                        pending.delete(id);
                        const error = Error('Browser command timeout ' + method);
                        diagnostics.note('timeout', { id, method });
                        void diagnostics.report(error, socket);
                        reject(error);
                    }, deadline);
                pending.set(id, { resolve, reject, timer });
                diagnostics.note('send', { id, method });
                socket.send(
                    JSON.stringify({ id, method, params, ...(sessionId && { sessionId }) }),
                );
            });
        // Chrome reports a worker's and an out-of-process frame's console and exceptions only on
        // their own sessions, which Firefox's one subscription covers: each starts paused, is
        // watched as the page is (its own frames and workers too), then runs, so nothing it logs
        // first is missed. Any other target (a service worker), whose errors Firefox does not
        // record, runs and is let go: attached, each restart would wait for this driver again.
        const autoAttach = (sessionId) =>
            call(
                'Target.setAutoAttach',
                { autoAttach: true, waitForDebuggerOnStart: true, flatten: true },
                30000,
                sessionId,
            );
        function watch({ sessionId, targetInfo }, parent) {
            const type = targetInfo.type,
                watched = type === 'worker' || type === 'iframe';
            if (watched) targets.set(sessionId, type);
            const run = () => call('Runtime.runIfWaitingForDebugger', {}, 30000, sessionId);
            void (async () => {
                try {
                    if (watched)
                        await Promise.all([
                            call('Runtime.enable', {}, 30000, sessionId),
                            call('Log.enable', {}, 30000, sessionId),
                            type === 'iframe' && autoAttach(sessionId),
                        ]);
                } finally {
                    await run();
                    if (!watched)
                        await call('Target.detachFromTarget', { sessionId }, 30000, parent);
                }
            })().catch((error) => {
                // A target that closed while it was attached (-32001, no such session) has nothing
                // more to report; any other failure leaves it unwatched, which fails the journey.
                diagnostics.note('target-watch', { type, error: redactBrowserText(error.message) });
                if (watched && !error.message.includes('-32001'))
                    errors.push({
                        type: 'event',
                        method: 'log.entryAdded',
                        params: {
                            type: 'driver',
                            level: 'error',
                            text: `Unwatched ${type}: ${redactBrowserText(error.message)}`,
                            source: { target: type },
                        },
                    });
            });
        }
        let version;
        if (firefox) {
            const session = await call('session.new', { capabilities: {} });
            version = 'Firefox/' + session.capabilities.browserVersion;
            context = (await call('browsingContext.getTree')).contexts[0].context;
            await call('session.subscribe', { events: ['log.entryAdded'] });
            await call('script.addPreloadScript', { functionDeclaration: REQUEST_RING });
            await call('script.addPreloadScript', { functionDeclaration: WHEEL_HEARD });
        } else {
            await call('Runtime.enable');
            await call('Log.enable');
            await autoAttach();
            await call('Page.enable');
            await call('Page.addScriptToEvaluateOnNewDocument', { source: `(${REQUEST_RING})()` });
            await call('Page.addScriptToEvaluateOnNewDocument', { source: `(${WHEEL_HEARD})()` });
            version = (await call('Browser.getVersion')).product;
        }
        const evaluate = async (expression, deadline) => {
            const result = await call(
                firefox ? 'script.evaluate' : 'Runtime.evaluate',
                firefox
                    ? {
                          expression: `(async()=>JSON.stringify(await (${expression})))()`,
                          target: { context },
                          awaitPromise: true,
                      }
                    : { expression, returnByValue: true, awaitPromise: true },
                deadline,
            );
            if (result.exceptionDetails || result.type === 'exception')
                throw Error(JSON.stringify(result));
            return firefox
                ? result.result.type === 'undefined'
                    ? undefined
                    : JSON.parse(result.result.value)
                : result.result.value;
        };
        pageRequests = () => requestsOf(evaluate);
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
                    PageUp: '\uE00E',
                    PageDown: '\uE00F',
                    F6: '\uE036',
                    F10: '\uE03A',
                    Tab: '\uE004',
                    NumpadAdd: '\uE025',
                    NumpadSubtract: '\uE027',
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
                // The physical key as a keyboard reports it: a chord bound by its code (Ctrl+Alt+1)
                // matches on it.
                const code =
                    value.length > 1
                        ? value
                        : /^[0-9]$/.test(value)
                          ? `Digit${value}`
                          : /^[a-z]$/i.test(value)
                            ? `Key${value.toUpperCase()}`
                            : '';
                const params = {
                    key: value,
                    code,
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
                                  F10: 121,
                                  Tab: 9,
                              }[value] || 0,
                };
                // The keypad's + and - print their character.
                const pad = { NumpadAdd: ['+', 107], NumpadSubtract: ['-', 109] }[value];
                if (pad)
                    Object.assign(params, {
                        key: pad[0],
                        windowsVirtualKeyCode: pad[1],
                        location: 3,
                    });
                await call('Input.dispatchKeyEvent', { type: 'keyDown', ...params });
                await call('Input.dispatchKeyEvent', { type: 'keyUp', ...params });
            }
        };
        // Holds a key down `count` presses long, one every `interval` ms, as the keyboard's
        // autorepeat does (the presses after the first are repeats), then lets it go.
        const repeat = async (value, count, interval) => {
            if (firefox) return repeatBidi(call, context, value, count, interval);
            const named = {
                Backspace: ['\uE003', 8],
                Delete: ['\uE017', 46],
                Enter: ['\uE007', 13],
            }[value];
            const params = {
                key: value,
                code: named ? value : `Key${value.toUpperCase()}`,
                windowsVirtualKeyCode: named ? named[1] : value.toUpperCase().charCodeAt(0),
            };
            let next = performance.now();
            for (let i = 0; i < count; i++) {
                await call('Input.dispatchKeyEvent', {
                    type: 'rawKeyDown',
                    autoRepeat: i > 0,
                    ...params,
                });
                // A letter's text as the keyboard's input delivers it (EditContext's textupdate).
                if (!named) await call('Input.insertText', { text: value });
                next += interval;
                const wait = next - performance.now();
                if (wait > 0) await new Promise((resolve) => setTimeout(resolve, wait));
            }
            await call('Input.dispatchKeyEvent', { type: 'keyUp', ...params });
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
        // `modifiers` (Alt, Control, Shift) are held through the press, as a hand holds them.
        const click = async (x, y, { modifiers = [] } = {}) => {
            const keys = { Alt: '\uE00A', Control: '\uE009', Shift: '\uE008' };
            if (firefox)
                await call('input.performActions', {
                    context,
                    actions: [
                        ...(modifiers.length
                            ? [
                                  {
                                      type: 'key',
                                      id: 'keyboard',
                                      actions: [
                                          ...modifiers.map((m) => ({
                                              type: 'keyDown',
                                              value: keys[m],
                                          })),
                                          { type: 'pause' },
                                          { type: 'pause' },
                                          { type: 'pause' },
                                          ...modifiers.map((m) => ({
                                              type: 'keyUp',
                                              value: keys[m],
                                          })),
                                      ],
                                  },
                              ]
                            : []),
                        {
                            type: 'pointer',
                            id: 'mouse',
                            parameters: { pointerType: 'mouse' },
                            // It waits while the keys go down (a tick each), then moves and presses.
                            actions: [
                                ...modifiers.map(() => ({ type: 'pause' })),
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
                const mask = modifiers.reduce(
                    (n, m) => n + ({ Alt: 1, Control: 2, Shift: 8 }[m] || 0),
                    0,
                );
                // The pointer moves there first, as Firefox's action and a person's hand do: a
                // press must not start from where an element that has since gone (a closed menu's
                // item) last left Chrome's pointer.
                await call('Input.dispatchMouseEvent', {
                    type: 'mouseMoved',
                    x,
                    y,
                    buttons: 0,
                    modifiers: mask,
                });
                await call('Input.dispatchMouseEvent', {
                    type: 'mousePressed',
                    x,
                    y,
                    button: 'left',
                    clickCount: 1,
                    modifiers: mask,
                });
                await call('Input.dispatchMouseEvent', {
                    type: 'mouseReleased',
                    x,
                    y,
                    button: 'left',
                    clickCount: 1,
                    modifiers: mask,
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
        // A press's `count` is its click count, 2 for a double click's second, made where the
        // first was: Chrome takes the count as given; Firefox counts it itself, from the first
        // click, unless the pointer moves between them.
        const hold = async (at, count = 1) => {
            const down = { type: 'pointerDown', button: 0 };
            if (firefox) return count > 1 ? pointer(down) : pointer(heldStep(at), down);
            await call('Input.dispatchMouseEvent', { type: 'mouseMoved', ...at, buttons: 0 });
            await call('Input.dispatchMouseEvent', {
                type: 'mousePressed',
                ...at,
                button: 'left',
                clickCount: count,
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
        // A hand lets go where the pointer stands, with no move first: a gesture is not helped by a
        // last move it did not make. `move` moves to `at` first, for a journey that says why.
        const release = async (at, move = false, count = 1) => {
            if (firefox)
                return pointer(...(move ? [heldStep(at)] : []), { type: 'pointerUp', button: 0 });
            if (move) await holdMove(at);
            await call('Input.dispatchMouseEvent', {
                type: 'mouseReleased',
                ...at,
                button: 'left',
                clickCount: count,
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
            // The interface faces load after the page (font-display: swap): measure geometry
            // only once they have, so a swap cannot move a control after it was found.
            for (let i = 0; i < 200; i++) {
                try {
                    if (
                        await evaluate(
                            "document.readyState==='complete'&&(!document.fonts||document.fonts.status==='loaded')",
                        )
                    )
                        break;
                } catch {
                    // A redirect during load (the browser-owned route) lands here; try again.
                }
                await pause(25);
            }
        };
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
            on: (method, listener) => {
                if (listener) listeners.set(method, listener);
                else listeners.delete(method);
            },
            evaluate: settledScroll(evaluate),
            key,
            type,
            repeat,
            click,
            clicks: (x, y, options) =>
                firefox
                    ? clicksBidi(call, context, x, y, options)
                    : clicksChrome(call, x, y, options),
            rightClick: (x, y, options) =>
                firefox
                    ? clicksBidi(call, context, x, y, { button: 2 })
                    : rightClickChrome(call, x, y, options),
            // `made`, Chrome's alone (BiDi's actions name no time): when the event says it was made.
            wheel: (x, y, deltaY, modifiers, made) =>
                heardWheel(evaluate, () => {
                    if (firefox && made !== undefined)
                        throw Error('Firefox makes no wheel event at a time of its own');
                    return firefox
                        ? wheelBidi(call, context, x, y, deltaY, modifiers)
                        : wheelChrome(call, x, y, deltaY, modifiers, made);
                }),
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
        await diagnostics.report(error, socket, { pageRequests: await pageRequests() });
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

/** A check for the download ending in `suffix` that `before` (the folder's names before it began)
 * did not hold: its path once it is whole, else null. A browser writes a download under other
 * names first (Firefox a `.part` beside it, renamed into place), so a name read once may be gone
 * at the next look: the download is whole when no partial file stands beside it and the same
 * name holds `bytes` bytes at two looks running. */
export function downloadCheck(dir, before, suffix, bytes) {
    let last = '';
    return async () => {
        const names = await fs.readdir(dir);
        const name = names.find((n) => n.endsWith(suffix) && !before.has(n));
        const size =
            name && !names.some((n) => n.endsWith('.part') || n.endsWith('.crdownload'))
                ? (await fs.stat(path.join(dir, name)).catch(() => null))?.size
                : undefined;
        const seen = size === bytes ? name : '';
        const whole = !!seen && seen === last;
        last = seen;
        return whole ? path.join(dir, name) : null;
    };
}

/** Removes the downloads in `dir` whose names end in `suffix`. One the browser itself renames or
 * removes once listed (a `.crdownload` it finishes) is gone, as asked. */
export async function clearDownloads(dir, suffix = '') {
    for (const name of await fs.readdir(dir))
        if (name.endsWith(suffix)) await fs.rm(path.join(dir, name), { force: true });
}

/** A check for a whole PDF download whose name ends in `suffix`: its path and bytes once one ends
 * in `%%EOF` with no partial file beside it, else null. A name the browser renames meanwhile
 * (Firefox writes under a temporary one) is not yet the download. */
export function pdfCheck(dir, suffix = '.pdf') {
    return async () => {
        const names = await fs.readdir(dir);
        if (names.some((n) => n.endsWith('.part') || n.endsWith('.crdownload'))) return null;
        for (const name of names.filter((n) => n.endsWith(suffix))) {
            const at = path.join(dir, name);
            const bytes = await fs
                .readFile(at)
                .catch((error) => (error.code === 'ENOENT' ? null : Promise.reject(error)));
            if (bytes?.subarray(-32).toString().trimEnd().endsWith('%%EOF')) return { at, bytes };
        }
        return null;
    };
}

// The page of the session's current publication: the session's state current, the page shown
// and active with that state's revision and publication, the pane idle. A page that is merely
// active may be the one an edit is replacing, with no caret: a key pressed there is not the
// page's. Journeys wait for their page through this (tests/journeys.mjs check).
export async function awaitPublication(browser) {
    await browser.wait(() =>
        browser
            .evaluate(
                `(async()=>{const s=await(await fetch('state')).json(),p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return s.preview==='current'&&!!p?.isActive()&&p.identity.revision===s.revision&&p.identity.publication===s.artifact?.publication&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
            )
            .catch(() => false),
    );
}

// The first page shown and idle, before a document is opened: the start page, whose state a
// browser-owned route answers only once its engine is up.
export async function awaitShownPage(browser) {
    await browser.wait(() =>
        browser.evaluate(
            `(()=>{const p=document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview;return !!p?.isActive()&&document.querySelector(${jsHook('preview.pane')}).getAttribute('aria-busy')==='false'})()`,
        ),
    );
}

// New and Open start on the canvas. Journeys that use the source pane open it through the
// menu bar's source pane toggle, as a person does; in a narrow window the open pane fills the
// centre. Closing it shows the page alone.
async function setSourcePane(browser, open) {
    await browser.wait(() =>
        browser.evaluate(
            `!!document.querySelector(${jsHook('view.source-pane')})&&!!document.querySelector(".cm-content")`,
        ),
    );
    const pressed = () =>
        browser.evaluate(
            `document.querySelector(${jsHook('view.source-pane')}).getAttribute("aria-pressed")==="true"`,
        );
    if ((await pressed()) !== open) await browser.clickElement(hook('view.source-pane'));
    await browser.wait(
        async () =>
            (await pressed()) === open &&
            (await browser.evaluate(
                `document.querySelector(${jsHook('workspace.main')}).dataset.sourcePane===${JSON.stringify(open ? 'open' : 'closed')}`,
            )),
    );
}
export const openSourcePane = (browser) => setSourcePane(browser, true);
export const closeSourcePane = (browser) => setSourcePane(browser, false);

// Layers, shown by its tab until it has loaded: it loads once a frame has drawn it shown, and a
// step that opens another tab of its panel at once (a page's row) may leave it never drawn.
export async function openLayers(browser) {
    await browser.reveal(hook('left.layers'));
    await browser.clickElement(hook('left.layers'));
    await browser.wait(() =>
        browser.evaluate(`!document.querySelector(${jsHook('layers.panel')}).inert`),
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
// a gesture landing then does nothing. Wait for a short window with no request in flight and
// no page left pending (PUBLISHING "Pending pages"), whose completion, once the session is quiet,
// is a new publication and reads its queries again; a long document's pages take more `attempts`.
export const queriesQuiet = (browser, attempts) =>
    browser.wait(
        () =>
            browser.evaluate(
                `(async()=>{if(!window.litrynTestFetches){const c=window.litrynTestFetches={active:0},o=window.fetch;window.fetch=async(...a)=>{c.active++;try{return await o(...a);}finally{c.active--;}};}const pending=()=>!!document.querySelector(${jsHook('preview.frame')})?.contentWindow?.litrynPreview?.pendingPages?.();for(let i=0;i<8;i++){if(window.litrynTestFetches.active||pending())return false;await new Promise(r=>setTimeout(r,25));}return true;})()`,
            ),
        attempts,
    );

// An expression to await before reading a caret just placed: the page's own next frame, whose
// callbacks bring the view to it and run after those of the editor's window, and one more if another
// publication took the page's place meanwhile.
export const pageDrawn = `(async()=>{const f=document.querySelector(${jsHook('preview.frame')});for(let p;p!==f.contentWindow.litrynPreview;){p=f.contentWindow.litrynPreview;await new Promise((r)=>f.contentWindow.requestAnimationFrame(r));}})()`;

// Holds the page's reads of `route` (`publishing-state`, `text-objects`) as a slow reading would,
// so that one arrives while a person goes on typing: `held()` counts the reads waiting, and
// `release()` lets them go. `when`, an expression the page works out as each read starts, holds
// only those it is true for.
export async function holdReads(browser, route, when = 'true') {
    await browser.evaluate(
        `(()=>{const send=window.fetch;let release;const held=new Promise((r)=>(release=r));window.litrynHeldReads=0;window.litrynReleaseReads=()=>{window.fetch=send;release();};window.fetch=async(...args)=>{if(String(args[0])===${JSON.stringify(route)}&&(${when})){window.litrynHeldReads++;await held;}return send(...args);};})()`,
    );
    return {
        held: () => browser.evaluate('window.litrynHeldReads'),
        release: () => browser.evaluate('window.litrynReleaseReads()'),
    };
}

// The Examples dialog opens once its list, which loads on first use, is in it.
export const examplesShown = (browser) =>
    browser.wait(() =>
        browser.evaluate(`document.querySelector(${jsHook('examples.dialog')})?.open===true`),
    );

/** Two quiet polls in a row at an accepted position. The page hearing the wheel
 * (heardWheel) can precede its first scroll by several frames. */
export async function stillScroll(read, accepted = () => true) {
    let at = await read(),
        quiet = 0;
    for (let i = 0; i < 20; ++i) {
        await pause(100);
        const now = await read();
        quiet = now === at && accepted(now) ? quiet + 1 : 0;
        if (quiet === 2) return now;
        at = now;
    }
    throw Error(`Scroll did not settle at an accepted position (last ${at})`);
}

// Gallery order is presentation, not fixture identity. Deliver a real gesture to
// the one visible named example; never call its handler or bypass Open/trust.
export async function clickExample(browser, name) {
    await examplesShown(browser);
    const find = `()=>{const matches=[...document.querySelectorAll(${jsHook('examples.list', ' button')})].filter(e=>e.textContent===${JSON.stringify(name)});if(matches.length!==1)throw Error('Expected one named example');if(matches[0].matches(':disabled'))throw Error('Example disabled');return matches[0];}`;
    await browser.evaluate(`(${find})(),true`);
    // Clicked once its middle stands still and is its own: the gallery may still be laid out or
    // scrolled when it is first shown.
    await browser.clickAt(
        `(first)=>{const e=(${find})();if(first)e.scrollIntoView({block:'nearest'});const r=e.getBoundingClientRect();return r.width>0&&r.height>0?{x:r.x+r.width/2,y:r.y+r.height/2,within:e}:null}`,
    );
}

/** Selects a placed object as a person does: the Select tool, then a click on the canvas (scrolled
 * into view) at its centre, or at the share `x`, `y` of its box, until its Properties show it. */
export async function selectObject(browser, id, { x = 0.5, y = 0.5 } = {}) {
    const at = `(()=>{const f=document.querySelector(${jsHook('preview.frame')}),g=f.contentDocument.querySelector(${JSON.stringify(`[data-publishing-object=${JSON.stringify(id)}] rect`)});if(!g)return null;const centre=()=>{const r=g.getBoundingClientRect();return{x:r.x+r.width*${x},y:r.y+r.height*${y}};};let c=centre();const h=f.clientHeight,w=f.clientWidth;if(c.y<40||c.y>h-40||c.x<20||c.x>w-20){f.contentWindow.scrollBy(c.x<20||c.x>w-20?c.x-w/2:0,c.y-h/2);c=centre();}const fr=f.getBoundingClientRect();return{x:fr.x+c.x,y:fr.y+c.y};})()`;
    // Properties for its kind: a text frame's, a drawn shape's or a picture's, keyed by it.
    const own = [
        hookKey('properties.object', id),
        hookKey('properties.graphic', id),
        hookKey('properties.image', id),
    ].join(',');
    const shown = `[...document.querySelectorAll(${JSON.stringify(own)})].some(e=>!e.hidden)`;
    await browser.clickElement(hook('tool.select'));
    await browser.wait(async () => {
        const point = await browser.evaluate(at);
        if (point) await browser.click(point.x, point.y);
        return point !== null && (await browser.evaluate(shown));
    });
}

// Properties › Composition: File › Document Settings selects nothing, so Properties shows the
// document's sections.
export async function openComposition(browser) {
    await browser.clickElement(hook('menu.file'));
    await browser.clickElement(hook('file.document-settings'));
    await browser.wait(() =>
        browser.evaluate(
            `(()=>{const e=document.querySelector(${jsHook('composition.form')});return !!e&&e.getBoundingClientRect().height>0})()`,
        ),
    );
}
/** Properties › Composition shows, with `control` in use: on the last reading, which is of the
 * current revision only once `compositionAt` says so. A caret the person places in text makes text
 * the subject, so File › Document Settings shows the section again whenever it is hidden. */
export async function compositionReady(browser, control) {
    const shown = `(()=>{const e=document.querySelector(${jsHook('composition.form')});return !!e&&e.getBoundingClientRect().height>0})()`;
    for (let tries = 0; tries < 3; tries++) {
        if (!(await browser.evaluate(shown))) await openComposition(browser);
        await browser.wait(() =>
            browser.evaluate(
                `!${shown}||(()=>{const e=document.querySelector(${JSON.stringify(control)});return !!e&&!e.disabled})()`,
            ),
        );
        if (await browser.evaluate(shown)) return;
    }
    throw Error('Properties › Composition does not stay shown');
}
/** The section shows the settings read at `document:revision`. */
export const compositionAt = (browser, at) =>
    browser.wait(() =>
        browser.evaluate(
            `document.querySelector(${jsHook('composition.form')})?.dataset.revision===${JSON.stringify(at)}`,
        ),
    );
/** Types a value into a composition field (its control's selector, `fieldControl`) once it can
 * be edited, and commits it with Enter. */
export async function enterField(browser, control, value) {
    const selector = JSON.stringify(control);
    await compositionReady(browser, control);
    await browser.reveal(control);
    await browser.evaluate(
        `(()=>{const e=document.querySelector(${selector});e.focus();e.value=${JSON.stringify(value)}})()`,
    );
    await browser.key('Enter');
}
/** Commits what a composition field holds, as Enter in it does. */
export async function commitField(browser, control) {
    await compositionReady(browser, control);
    await browser.reveal(control);
    await browser.evaluate(`document.querySelector(${JSON.stringify(control)}).focus()`);
    await browser.key('Enter');
}
/** What the editor said about a setting that did not land: the section's refusal lines, the
 * status notice and the subject Properties shows, for a failure's report. */
export const settingFeedback = (browser) =>
    browser.evaluate(
        `(()=>{const t=(h)=>document.querySelector('[data-test="'+h+'"]')?.textContent??null;return {field:t('typography.setting-error'),action:t('typography.action-error'),reading:t('typography.error'),notice:t('status.notice'),title:t('properties.title'),shown:document.querySelector('[data-test="composition.form"]')?.getBoundingClientRect().height,active:document.activeElement?.outerHTML.slice(0,120)}})()`,
    );
/** Right-click › Show in Source on the Composition section, from the keyboard (Shift+F10). */
export async function showCompositionSource(browser) {
    await compositionReady(browser, hook('composition.starting-sets'));
    const head = hook('composition.form') + ' .kit-section__head';
    await browser.reveal(head);
    await browser.evaluate(`document.querySelector(${JSON.stringify(head)}).focus()`);
    await browser.key('F10', ['Shift']);
    await browser.clickElement(hook('composition.show-source'));
}

/** The Styles dock's row of `style` ('' is No style), shown through Window › Styles when the
 * Properties column is hidden and listed once the document's styles are read. */
export async function styleRow(browser, style) {
    const row = hookKey('styles.row', style);
    const shown = `(()=>{const e=document.querySelector(${JSON.stringify(row)});return !!e&&!e.closest('[hidden]')})()`;
    if (
        await browser.evaluate(
            `!!document.querySelector(${jsHook('styles.dock')})?.closest('[hidden]')`,
        )
    ) {
        await browser.clickElement(hook('menu.window'));
        await browser.clickElement(hook('menu.styles'));
    }
    await browser.wait(() => browser.evaluate(shown));
    return row;
}
/** Gives `style` ('' is No style) from the Styles dock's row menu (Shift+F10 on the chosen
 * row): `where` is paragraph, selection, story or element. */
export async function applyStyle(browser, style, where) {
    await browser.clickElement(await styleRow(browser, style));
    await browser.key('F10', ['Shift']);
    const items = {
        paragraph: hook('style.apply-paragraph'),
        selection: hook('style.apply-selection'),
        story: hook('style.apply-story'),
        element: hook('style.apply-element'),
    };
    await browser.clickElement(items[where]);
}
/** The labels of the Styles dock's rows, No style first. */
export const dockStyleLabels = (browser) =>
    browser.evaluate(
        `[...document.querySelectorAll(${jsHook('styles.row', ' .kit-list__label')})].map((e)=>e.textContent)`,
    );

/** The control of the Edit Style dialog's field for option `name`. */
export const styleField = (name) =>
    `${hookKey('edit-style.field', name)} :is(input, select, .kit-dropdown__trigger)`;
/** Type › Edit Style… showing `style`, its options read at the current revision. */
export async function openEditStyle(browser, style) {
    const open = `document.querySelector(${jsHook('edit-style.dialog')})?.open===true`;
    // Each change the dialog shows from here (its reading, whether open, the style chosen and
    // how many there are to choose), timed: what a failure reports.
    await browser.evaluate(
        `(()=>{window.__litrynStyleObserver?.disconnect();const log=[],t0=performance.now(),d=()=>document.querySelector(${jsHook('edit-style.dialog')}),c=()=>document.querySelector(${JSON.stringify(fieldControl('edit-style.style'))}),note=(why)=>log.push([Math.round(performance.now()-t0),why,d()?.dataset.revision,d()?.open,c()?.value,c()?.choices.length,document.activeElement===c()]);window.__litrynStyleLog=note;window.__litrynStyleLog.entries=log;const o=new MutationObserver(()=>note('dom'));o.observe(document.body,{subtree:true,childList:true,attributes:true,attributeFilter:['data-revision','open']});window.__litrynStyleObserver=o;note('start')})()`,
    );
    if (!(await browser.evaluate(open))) {
        await browser.clickElement(hook('menu.type'));
        await browser.clickElement(hook('menu.style-edit'));
        await browser.wait(() => browser.evaluate(open));
    }
    const chooser = JSON.stringify(fieldControl('edit-style.style'));
    await browser.wait(() =>
        browser.evaluate(
            `[...(document.querySelector(${chooser})?.choices??[])].some(o=>o.value===${JSON.stringify(style)})`,
        ),
    );
    await browser.evaluate(
        `(()=>{const e=document.querySelector(${chooser});window.__litrynStyleLog?.('choose');if(e.value===${JSON.stringify(style)})return;e.value=${JSON.stringify(style)};e.dispatchEvent(new Event('change',{bubbles:true}));window.__litrynStyleLog?.('chosen')})()`,
    );
    await styleReady(browser, style);
    await browser.evaluate('window.__litrynStyleObserver?.disconnect()');
}
/** Edit Style shows `style`, read at the current revision (its last reading stands until then). */
export async function styleReady(browser, style) {
    try {
        await browser.wait(() =>
            browser.evaluate(
                `(()=>{const d=document.querySelector(${jsHook('edit-style.dialog')}),s=JSON.parse(document.querySelector(${jsHook('problems.diagnostics')}).textContent);return !!d&&d.open&&d.dataset.revision===[s.document,s.revision,${JSON.stringify(style)}].join(':')})()`,
            ),
        );
    } catch (error) {
        // What the dialog shows instead: the reading it holds and its note.
        const shown = await browser.evaluate(
            `JSON.stringify({revision:document.querySelector(${jsHook('edit-style.dialog')})?.dataset.revision,note:document.querySelector(${jsHook('edit-style.state')})?.textContent,chosen:document.querySelector(${JSON.stringify(fieldControl('edit-style.style'))})?.value,seen:window.__litrynStyleLog?.entries})`,
        );
        throw Error(`${error.message}: Edit Style for ${style} shows ${shown}`);
    }
}
/** Sets option `name` of the style Edit Style shows: a choice is chosen, any other value typed
 * and committed with Enter. */
export async function setStyleField(browser, name, value) {
    const control = JSON.stringify(styleField(name));
    await browser.wait(() => browser.evaluate(`!document.querySelector(${control}).disabled`));
    await browser.reveal(styleField(name));
    const select = await browser.evaluate(
        `document.querySelector(${control}).matches('select, .kit-dropdown__trigger')`,
    );
    if (select) {
        await browser.evaluate(
            `(()=>{const e=document.querySelector(${control});e.value=${JSON.stringify(value)};e.dispatchEvent(new Event('change',{bubbles:true}));})()`,
        );
        return;
    }
    await browser.evaluate(
        `(()=>{const e=document.querySelector(${control});e.focus();e.value=${JSON.stringify(value)}})()`,
    );
    await browser.key('Enter');
}
/** Edit Style › option `name`'s mark › Reset. */
export async function resetStyleField(browser, name) {
    await browser.wait(() =>
        browser.evaluate(`!document.querySelector(${JSON.stringify(styleField(name))}).disabled`),
    );
    await browser.reveal(hookKey('edit-style.origin', name));
    await browser.clickElement(hookKey('edit-style.origin', name));
    await browser.clickElement(hook('edit-style.reset'));
}
/** Where option `name`'s value comes from, as its mark says it. */
export const styleOrigin = (browser, name) =>
    browser.evaluate(
        `document.querySelector(${JSON.stringify(hookKey('edit-style.origin', name))})?.dataset.tooltip??''`,
    );
/** Edit Style's refusal line, when it is shown. */
export const styleRefusal = (browser) =>
    browser.evaluate(
        `[...document.querySelectorAll(${jsHook('edit-style.error')})].map(e=>e.hidden?'':e.textContent).join('')`,
    );
/** Closes Edit Style. */
export async function closeEditStyle(browser) {
    await browser.clickElement(hook('edit-style.close'));
    await browser.wait(() =>
        browser.evaluate(`document.querySelector(${jsHook('edit-style.dialog')})?.open!==true`),
    );
}
