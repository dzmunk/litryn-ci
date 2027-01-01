// The layout the editor's scripts read while it is out of date, for the journey that checks an
// installation forces none (EDITOR_APP "Adoption and presentation"). Installed into the editor's
// window and the page frame's from the editor's realm, it wraps every property and method that
// reads layout (boxes, sizes, scroll offsets, screen matrices, hit tests, focus, computed style).
// A read is forced when its document changed since the last read or since the frame's last layout:
// nodes in or out, text, or an attribute given another value (a MutationObserver's records), the
// layout being known done when a ResizeObserver, started afresh in each frame, reports. Reads in
// the frame's own steps, its animation frame and resize observer callbacks and its scroll and
// resize handlers, are the frame's and never forced: the frame lays the page out there anyway.
// elementFromPoint, elementsFromPoint and focus are kept whether forced or not, so a check finds
// any call of them at all. Each read kept names the event it was made in, if any, and a forced one
// the first change that left its layout out of date.

/** Installed into window `w` as the document `tag` ('editor' or 'frame'); the log is the editor's.
 * Its source is sent to the page: it uses nothing from this module. */
function layoutReadsInstall(w, tag) {
    if (w.litrynLayoutReadsWatched) return false;
    const top = window;
    const log = (top.litrynLayoutReads ??= { armed: false, reads: [] });
    Error.stackTraceLimit = 40;
    const doc = w.document;
    let stale = false,
        inside = 0,
        frame = false,
        // What first made the document's layout out of date, for a forced read's message.
        why = '';
    const firstChange = (records) =>
        records.find((r) =>
            r.type === 'childList'
                ? true
                : r.type === 'characterData'
                  ? r.target.data !== r.oldValue
                  : r.target.getAttribute(r.attributeName) !== r.oldValue,
        );
    const what = (r) =>
        `${r.type === 'attributes' ? `${r.attributeName} of` : r.type === 'childList' ? 'children of' : 'text in'} ${r.target.nodeName.toLowerCase()}${r.target.id ? `#${r.target.id}` : ''}`;
    const mutations = new w.MutationObserver((records) => {
        const change = firstChange(records);
        if (!change) return;
        stale = true;
        why ||= what(change);
    });
    mutations.observe(doc, {
        subtree: true,
        childList: true,
        characterData: true,
        characterDataOldValue: true,
        attributes: true,
        attributeOldValue: true,
    });
    // The frame's layout done: what changed before it is laid out, and the frame's steps end.
    const laidOut = new w.ResizeObserver(() => {
        if (!firstChange(mutations.takeRecords())) [stale, why] = [false, ''];
        frame = false;
    });
    const next = w.requestAnimationFrame.bind(w);
    const step = () => {
        frame = true;
        laidOut.unobserve(doc.documentElement);
        laidOut.observe(doc.documentElement);
        next(step);
    };
    next(step);
    // Callbacks run in the order they were asked for, so one can come before `step`.
    w.requestAnimationFrame = (callback) =>
        next((time) => {
            frame = true;
            callback(time);
        });
    const note = (name, kept) => {
        if (inside) return;
        const change = firstChange(mutations.takeRecords());
        const out = stale || !!change;
        const after = why || (change ? what(change) : '');
        [stale, why] = [false, ''];
        const event = (w.event || top.event)?.type;
        const theFrames = frame || event === 'scroll' || event === 'resize';
        const forced = out && !theFrames;
        if (log.armed && (forced || kept))
            log.reads.push({
                document: tag,
                name,
                forced,
                after: forced ? after : '',
                event: event ?? '',
                at: performance.now(),
                stack: String(new Error().stack),
            });
    };
    const wrap = (target, name, kept = false) => {
        const d = target && Object.getOwnPropertyDescriptor(target, name);
        if (!d) return;
        const call = (f, self, args) => {
            note(name, kept);
            inside++;
            try {
                return f.apply(self, args);
            } finally {
                inside--;
            }
        };
        if (typeof d.value === 'function') {
            const f = d.value;
            Object.defineProperty(target, name, {
                ...d,
                value: function (...args) {
                    return call(f, this, args);
                },
            });
        } else if (d.get)
            Object.defineProperty(target, name, {
                ...d,
                get() {
                    return call(d.get, this, []);
                },
                ...(d.set
                    ? {
                          set(value) {
                              return call(d.set, this, [value]);
                          },
                      }
                    : {}),
            });
    };
    const each = (target, names, kept) => names.forEach((name) => wrap(target, name, kept));
    each(w.Element.prototype, [
        'getBoundingClientRect',
        'getClientRects',
        'scrollIntoView',
        'scrollIntoViewIfNeeded',
        'scrollBy',
        'scrollTo',
        'scroll',
        'checkVisibility',
        'computedStyleMap',
        'clientTop',
        'clientLeft',
        'clientWidth',
        'clientHeight',
        'scrollTop',
        'scrollLeft',
        'scrollWidth',
        'scrollHeight',
    ]);
    each(w.HTMLElement.prototype, [
        'offsetTop',
        'offsetLeft',
        'offsetWidth',
        'offsetHeight',
        'offsetParent',
        'innerText',
    ]);
    each(w.HTMLElement.prototype, ['focus'], true);
    each(w.SVGElement.prototype, ['focus'], true);
    each(w.SVGGraphicsElement.prototype, ['getBBox', 'getCTM', 'getScreenCTM']);
    each(w.SVGTextContentElement.prototype, [
        'getComputedTextLength',
        'getSubStringLength',
        'getStartPositionOfChar',
        'getEndPositionOfChar',
        'getExtentOfChar',
        'getRotationOfChar',
        'getCharNumAtPosition',
        'getNumberOfChars',
    ]);
    each(w.SVGGeometryElement.prototype, ['isPointInFill', 'isPointInStroke']);
    each(w.Range.prototype, ['getBoundingClientRect', 'getClientRects']);
    each(w.Document.prototype, ['elementFromPoint', 'elementsFromPoint'], true);
    each(w.Document.prototype, [
        'caretPositionFromPoint',
        'caretRangeFromPoint',
        'queryCommandEnabled',
        'queryCommandState',
        'queryCommandValue',
    ]);
    for (const name of [
        'getComputedStyle',
        'scrollTo',
        'scrollBy',
        'scroll',
        'scrollX',
        'scrollY',
        'pageXOffset',
        'pageYOffset',
        'innerWidth',
        'innerHeight',
    ])
        wrap(Object.getOwnPropertyDescriptor(w, name) ? w : w.Window.prototype, name);
    w.litrynLayoutReadsWatched = true;
    return true;
}

/** Watches the editor's window and the page frame's (`frame`, an expression for the iframe), again
 * after the frame was replaced, and starts the log afresh. */
export async function armLayoutReads(browser, frame) {
    const install = layoutReadsInstall.toString();
    await browser.evaluate(
        `(()=>{const f=${frame};(${install})(window,'editor');if(f&&f.contentWindow)(${install})(f.contentWindow,'frame');window.litrynLayoutReads.reads=[];window.litrynLayoutReads.armed=true;return true})()`,
    );
}

/** The reads kept since `armLayoutReads`, the log stopped. */
export async function layoutReads(browser) {
    return browser.evaluate(
        `(()=>{const l=window.litrynLayoutReads;l.armed=false;return l.reads.map(r=>({...r}))})()`,
    );
}

/** A read for a failure's message: its document, name, whether forced and after what change, the
 * event it was made in, and the stack's first frames that are the editor's or the page's (the
 * watch's own left out). */
export const readText = (read) =>
    `${read.document} ${read.name}${read.forced ? ` (forced, after ${read.after})` : ''}${read.event ? ` in ${read.event}` : ''}: ${read.stack
        .split('\n')
        .map((line) => line.trim())
        .filter(
            (line) => /\.(js|html)[:?]|\/artifact\//.test(line) && !/layoutReadsInstall/.test(line),
        )
        .slice(0, 4)
        .join(' < ')}`;
