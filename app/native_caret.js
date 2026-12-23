'use strict';
// The page's caret (EDITOR_APP "The caret"). The reader places the native caret as a
// line in the page's SVG ([data-native-edit=caret]): that line stays the caret's geometry and what
// scrolls into view, but is not painted. The caret is drawn on its own layer over the pages: snapped to
// device pixels, about one CSS pixel wide and never thinner than one device pixel, as tall as the
// line the reader gives, in a colour that stands out from the paper under it.
//
// It blinks with a soft fade (a 1060 ms cycle: shown 503 ms, faded out, hidden, faded in). Typing
// holds it solid until the editor's typing rests (core/typing_rest.ts tells it: `typed`, then
// `rested`), and the cycle then starts again, shown; a move shows it from the cycle's start. With
// reduced motion, or the editor's View › Animate Caret off, it blinks without a fade and never
// glides; View › Steady Caret holds it steady (`data-caret="steady"` and
// `data-caret-motion="off"` on the editor's root, announced by a `litryn-caret` event). Typing
// that moves it along its line glides it there (60 ms, easing out); a click, an arrow or a new
// line moves it at once, and so does an edit that replaced a selection, whose caret stood at the
// range's end. While an edit lands it stands where it was: it never steps back against the
// typing, flickers or hides until the page shows its next place (or a second passes with none).
// A step back it held is drawn once that second ends. Text of more than one character inserted
// at once (a paste, a keyboard's correction, a composition's words) puts the caret at its end, a
// line or a page away: it is hidden from the edit's dispatch until the page places it there,
// then drawn at once (or, if no place comes within that second, where the page has it). The
// editor scaling the pages without a
// scroll (a pinch, `litryn-view`) moves it with them at once, never gliding.
const litrynCaret = (() => {
    const HOLD_MS = 1000; // The longest the caret stands at its last place while an edit lands.
    let element = null,
        line = null,
        // Whether the line placed is a selection's end, not a caret's: the move from it is no
        // step of typing.
        range = false,
        shown = null,
        burst = null, // What the typing does, until it rests: 'insert' or 'delete'.
        holdUntil = -Infinity,
        motion = true,
        phase = false,
        observer = null,
        queued = 0,
        hideTimer = 0,
        holdTimer = 0,
        // The line it stood at when text of several characters was sent (`inserted`), until
        // `insertedUntil`: hidden until the page places another.
        inserting = null,
        insertedUntil = -Infinity,
        insertTimer = 0,
        viewing = false; // The view moved under it: it follows at once.
    const layer = () => {
        if (element?.isConnected) return element;
        element = document.createElement('div');
        element.id = 'litryn-caret';
        element.dataset.nativeEdit = 'caret-layer';
        element.setAttribute('aria-hidden', 'true');
        element.hidden = true;
        document.documentElement.append(element);
        return element;
    };
    const reduced = matchMedia('(prefers-reduced-motion: reduce)');
    const graphemes = new Intl.Segmenter(undefined, { granularity: 'grapheme' });
    // View › Steady Caret and Animate Caret, on the editor that holds this page.
    const settings = () => {
        let root = document.documentElement;
        try {
            if (parent !== window) root = parent.document.documentElement;
        } catch {
            /* A page shown alone blinks and glides. */
        }
        motion = root.dataset.caretMotion !== 'off' && !reduced.matches;
        layer().classList.toggle('steady', root.dataset.caret === 'steady');
        layer().classList.toggle('still', !motion);
    };
    // The blink starts again at its shown phase: two identical animations, alternated.
    const restart = () => {
        phase = !phase;
        layer().style.animationName = phase ? 'litryn-caret-a' : 'litryn-caret-b';
    };
    // The paper's relative luminance (WCAG) under the line, from the page's paper rectangle; a
    // page with no paper colour shows white paper.
    const luminance = (colour) => {
        const probe = document.createElement('canvas').getContext('2d');
        if (!probe) return 1;
        probe.fillStyle = '#ffffff';
        probe.fillStyle = colour;
        const hex = /^#([0-9a-f]{6})$/i.exec(probe.fillStyle);
        if (!hex) return 1;
        const n = parseInt(hex[1], 16);
        const channel = (c) => {
            const s = c / 255;
            return s <= 0.03928 ? s / 12.92 : ((s + 0.055) / 1.055) ** 2.4;
        };
        return (
            0.2126 * channel(n >> 16) + 0.7152 * channel((n >> 8) & 255) + 0.0722 * channel(n & 255)
        );
    };
    const papers = new WeakMap();
    const darkPaper = (svg) => {
        if (!svg) return false;
        if (!papers.has(svg)) {
            const fill = svg.querySelector('rect.paper')?.getAttribute('fill');
            papers.set(svg, !!fill && luminance(fill) < 0.25);
        }
        return papers.get(svg);
    };
    const focused = () => document.getElementById('document')?.dataset.inputFocused !== 'false';
    // The line's two ends on the screen, in the page's document coordinates.
    const measure = () => {
        if (!line?.isConnected) return null;
        const m = line.getScreenCTM();
        if (!m) return null;
        const at = (x, y) => new DOMPoint(x, y).matrixTransform(m);
        const a = at(line.x1.baseVal.value, line.y1.baseVal.value),
            b = at(line.x2.baseVal.value, line.y2.baseVal.value);
        const top = a.y <= b.y ? a : b,
            bottom = a.y <= b.y ? b : a;
        return {
            x: top.x + scrollX,
            y: top.y + scrollY,
            height: Math.hypot(bottom.x - top.x, bottom.y - top.y),
            // Turned with its glyph on a turned line: degrees from upright.
            angle: (Math.atan2(top.x - bottom.x, bottom.y - top.y) * 180) / Math.PI,
            dark: darkPaper(line.ownerSVGElement),
        };
    };
    const snap = (v, ratio) => Math.round(v * ratio) / ratio;
    const draw = (to, glide) => {
        const el = layer(),
            ratio = devicePixelRatio || 1;
        const width = Math.max(1, Math.round(ratio)) / ratio;
        const upright = Math.abs(to.angle) < 0.01;
        const x = upright ? snap(to.x - width / 2, ratio) : to.x - width / 2;
        const y = upright ? snap(to.y, ratio) : to.y;
        const height = upright ? Math.max(1 / ratio, snap(to.height, ratio)) : to.height;
        el.style.transition = glide ? 'transform 60ms cubic-bezier(0, 0, 0.2, 1)' : 'none';
        el.style.width = `${width}px`;
        el.style.height = `${height}px`;
        el.style.transform = `translate(${x}px, ${y}px)${upright ? '' : ` rotate(${to.angle}deg)`}`;
        el.dataset.paper = to.dark ? 'dark' : 'light';
        settings();
        el.hidden = false;
        shown = { ...to, range };
    };
    const hide = () => {
        if (element) element.hidden = true;
        shown = null;
    };
    const sync = () => {
        queued = 0;
        const now = performance.now();
        if (inserting) {
            if ((!line || line === inserting) && now < insertedUntil) return hide();
            inserting = null;
            clearTimeout(insertTimer);
        }
        const to = measure();
        // Keys held while an edit lands go to the editor's own field: the caret stays.
        if (!focused() && !(now < holdUntil)) return hide();
        if (!to) {
            // Retired with the page it stood on: it stands while an edit lands.
            if (now >= holdUntil) hide();
            else if (!hideTimer)
                hideTimer = setTimeout(() => {
                    hideTimer = 0;
                    sync();
                }, holdUntil - now);
            return;
        }
        if (
            shown &&
            Math.abs(to.x - shown.x) < 0.01 &&
            Math.abs(to.y - shown.y) < 0.01 &&
            Math.abs(to.height - shown.height) < 0.01 &&
            to.angle === shown.angle &&
            to.dark === shown.dark &&
            !element.hidden
        ) {
            shown.range = range;
            return;
        }
        // From a selection's end the caret moves at once: the edit that replaced the range is no
        // step along the line.
        const typing = !!burst && !shown?.range;
        const along =
            shown &&
            Math.abs(to.y - shown.y) < 0.5 &&
            Math.abs(to.height - shown.height) < 0.5 &&
            to.angle === shown.angle;
        const dx = shown ? to.x - shown.x : 0;
        // Typing moves it its own way along the line: a step back meanwhile is a place an edit
        // in flight has not reached yet.
        if (
            !viewing &&
            typing &&
            along &&
            (burst === 'insert' ? dx < 0 : dx > 0) &&
            now < holdUntil
        ) {
            // Held only while the edit lands: once the hold ends the place shown is the caret's.
            clearTimeout(holdTimer);
            holdTimer = setTimeout(request, holdUntil - now);
            return;
        }
        const glide =
            !viewing &&
            motion &&
            typing &&
            along &&
            Math.abs(dx) < to.height * 6 &&
            (burst === 'insert') === dx > 0;
        draw(to, !!glide);
        if (!glide) restart();
    };
    const request = () => {
        if (!queued) queued = requestAnimationFrame(sync);
    };
    addEventListener('resize', request);
    addEventListener('litryn-view', () => {
        viewing = true;
        try {
            sync();
        } finally {
            viewing = false;
        }
    });
    try {
        if (parent !== window) parent.addEventListener('litryn-caret', settings);
    } catch {
        /* A page shown alone. */
    }
    document.addEventListener('scroll', request, { capture: true, passive: true });
    // A press anywhere on the page ends the typing: what follows is a move.
    document.addEventListener('pointerdown', () => (burst = null), { capture: true });
    // The keyboard leaving the page's text (a handle pressed, a panel's field) hides it at once, and
    // its coming back shows it: the page's pane says which (`data-input-focused`).
    new MutationObserver(request).observe(document.documentElement, {
        subtree: true,
        attributeFilter: ['data-input-focused'],
    });
    return Object.freeze({
        /** The reader drew the native caret `l` (an SVG line), or none (null); `selection` when
         * it is the end of a selected range. */
        place(l, selection = false) {
            line = l;
            range = !!l && selection;
            if (l) {
                if (!observer && typeof ResizeObserver === 'function')
                    observer = new ResizeObserver(request);
                observer?.disconnect();
                if (l.ownerSVGElement) observer?.observe(l.ownerSVGElement);
            }
            request();
        },
        /** A key the person typed at the caret: `insert` text, `delete` backward or forward, or
         * `move` (an arrow, Home, End: a move, not typing). Typing holds it solid until `rested`;
         * a move shows it from the cycle's start. */
        typed(kind) {
            if (!kind) return;
            if (kind === 'move') {
                burst = null;
                layer().classList.remove('typing');
            } else {
                holdUntil = performance.now() + HOLD_MS;
                // Each further key of a burst changes nothing drawn: the caret stays solid.
                if (burst === kind) return;
                burst = kind;
                layer().classList.add('typing');
            }
            restart();
        },
        /** Text was sent at the caret: of more than one character, it is hidden until the page
         * places the caret anew, or a second passes. */
        inserted(text) {
            if (typeof text !== 'string' || text.length < 2) return;
            const clusters = graphemes.segment(text)[Symbol.iterator]();
            clusters.next();
            if (clusters.next().done) return;
            inserting = line ?? true;
            insertedUntil = performance.now() + HOLD_MS;
            clearTimeout(insertTimer);
            insertTimer = setTimeout(request, HOLD_MS);
            hide();
        },
        /** Typing rested: the blink starts again, shown. */
        rested() {
            burst = null;
            layer().classList.remove('typing');
            restart();
        },
        /** The highlight of selected text on this page's paper. */
        selection(svg) {
            return darkPaper(svg) ? ['#8fb3ff', '0.32'] : ['#2a5fcc', '0.2'];
        },
        /** Where it is drawn now, for tests: null when hidden. */
        state() {
            return element && !element.hidden && shown ? { ...shown } : null;
        },
    });
})();
window.litrynCaret = litrynCaret;
