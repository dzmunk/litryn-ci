// Where the page's caret layer (app/native_caret.js, EDITOR_APP "The caret") draws the caret the
// reader places, on a synthetic page with a manual clock and frames: typing glides it along its
// line and holds a step back against the typing while the edit lands, drawing that step once the
// hold ends; an edit that replaced a selection moves it from the range's end at once, whichever
// way it goes. Text of several characters sent at once hides it until the page places it anew, or
// the hold ends with no place. The browser journeys editor_selection_delete_browser.mjs and
// editor_paste_caret_browser.mjs prove it on real pages.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

let now = 0;
let frames = [];
let timers = [];
const element = () => ({
    dataset: {},
    style: {},
    hidden: false,
    isConnected: false,
    classList: { toggle() {}, add() {}, remove() {} },
    setAttribute() {},
});
const page = { dataset: {}, append: (el) => (el.isConnected = true) };
const sandbox = {
    document: {
        documentElement: page,
        createElement: () => element(),
        getElementById: () => ({ dataset: { inputFocused: 'true' } }),
        addEventListener() {},
    },
    matchMedia: () => ({ matches: false }),
    addEventListener() {},
    devicePixelRatio: 1,
    scrollX: 0,
    scrollY: 0,
    performance: { now: () => now },
    requestAnimationFrame: (f) => frames.push(f),
    setTimeout: (f, ms) => timers.push({ f, at: now + ms }) && timers.length,
    clearTimeout: (id) => id && (timers[id - 1].f = null),
    MutationObserver: class {
        observe() {}
    },
    DOMPoint: class {
        constructor(x, y) {
            this.x = x;
            this.y = y;
        }
        matrixTransform() {
            return this;
        }
    },
};
sandbox.window = sandbox;
sandbox.parent = sandbox;
vm.runInNewContext(fs.readFileSync('app/native_caret.js', 'utf8'), sandbox);
const caret = sandbox.litrynCaret;

// The reader's caret line at x on the line at y 100, 14 high.
const line = (x) => ({
    isConnected: true,
    getScreenCTM: () => ({}),
    x1: { baseVal: { value: x } },
    y1: { baseVal: { value: 100 } },
    x2: { baseVal: { value: x } },
    y2: { baseVal: { value: 114 } },
    ownerSVGElement: { querySelector: () => null },
});
const frame = () => {
    const due = frames;
    frames = [];
    for (const f of due) f();
};
const elapse = (ms) => {
    now += ms;
    for (const t of timers)
        if (t.f && t.at <= now) {
            const f = t.f;
            t.f = null;
            f();
        }
    frame();
};
const drawn = () => caret.state()?.x;

// Typing moves it along its line: it glides.
caret.place(line(100));
frame();
assert.equal(drawn(), 100);
caret.typed('insert');
caret.place(line(107));
frame();
assert.equal(drawn(), 107, 'typed text moves the caret');
elapse(500);
caret.rested();

// A deletion whose caret lands right of the drawn one while the edit lands (a justified line set
// again) is held there, then drawn once the hold ends.
caret.place(line(120));
frame();
caret.typed('delete');
caret.place(line(123));
frame();
assert.equal(drawn(), 120, 'a step against the deletion is held while the edit lands');
elapse(999);
assert.equal(drawn(), 120);
elapse(1);
assert.equal(drawn(), 123, 'the held step is drawn once the hold ends');
elapse(500);
caret.rested();

// A selection's end, then Backspace: the edit's caret, at the range's start, is drawn at once,
// whether it stands left of the range's end (a word selected forward) or right of it (a word
// selected backward in a justified line set again).
for (const [end, start] of [
    [150, 130],
    [130, 133],
]) {
    caret.place(line(end), true);
    frame();
    assert.equal(drawn(), end);
    caret.typed('delete');
    caret.place(line(start));
    frame();
    assert.equal(drawn(), start, `the caret leaves the selection's end at ${end} at once`);
    elapse(500);
    caret.rested();
}

// Then typing goes on as typing: a step back against it is held again.
caret.typed('insert');
caret.place(line(131));
frame();
assert.equal(drawn(), 133, 'typing after the deletion holds a step back');
elapse(1000);
assert.equal(drawn(), 131);
elapse(500);
caret.rested();

// A paste: hidden from its dispatch, through the page's own redraw of the same line and a page
// retired meanwhile, then drawn at once where the page places it, with no glide from the start.
caret.place(line(140));
frame();
assert.equal(drawn(), 140);
caret.inserted('a');
assert.equal(drawn(), 140, 'one letter keeps the caret drawn');
caret.inserted('e\u0301');
assert.equal(drawn(), 140, 'one character of two code points keeps it drawn');
caret.inserted('a paragraph');
assert.equal(drawn(), undefined, 'hidden from the dispatch');
frame();
elapse(200);
assert.equal(drawn(), undefined, 'still hidden while the edit lands');
caret.place(null);
frame();
assert.equal(drawn(), undefined, 'a page retired meanwhile keeps it hidden');
caret.place(line(300));
frame();
assert.equal(drawn(), 300, "drawn at the paste's end in the frame the page places it");
elapse(2000);
assert.equal(drawn(), 300);

// A paste that is never placed anew (refused, or its reply lost): drawn again where the page has
// it once the hold ends, never hidden for good.
const kept = line(300);
caret.place(kept);
frame();
caret.inserted('pasted');
elapse(999);
assert.equal(drawn(), undefined);
elapse(1);
assert.equal(drawn(), 300, 'the hold ends: drawn where the page has it');
console.log(
    "PASS the caret glides with typing, holds a step back only while the edit lands, leaves a selection at once, and waits hidden for a paste's end",
);
