// The canvas draws nothing of its own but what a tool shows (EDITOR_APP "Selection and geometry"):
// every shipped example and every starter is opened as a person does, and the pages in view are
// shot with the Text tool and with Select objects, nothing chosen and the pointer off the page.
// Within each page's cut box, where the bands round it begin (EDITOR_APP "Rulers and the page
// edge"), the two shots are the same pixels everywhere but where Select objects draws what it
// always draws, each placed from what it marks:
// - each text frame's edge: its box (as the Text tool's guide draws it from the frame's own
//   lengths), within half the wider of the two strokes drawn on it and one device pixel;
// - the corner square that box places: a tenth of an inch about its bottom right corner, within half
//   its stroke and one pixel.
// Then one object of each kind in view (text frame, shape, line, picture, object in text, group) is
// clicked near its middle, which chooses it (a click that chooses nothing fails), and the pointer
// leaves the page: the shot then differs from the one with nothing chosen only on that object's
// outline (within half its stroke and one pixel) and on its grips (their boxes and strokes, one
// pixel more): the side and corner grips, the turn handle, a text frame's outlet and a line's ends
// and turn; a text frame's edge at rest, drawn as above, gives way to them. The object chosen
// before keeps the presses in its box where nothing that can be chosen lies above it in paint
// order: an object beneath it is clicked where it alone is. A click that finds no object the
// session lists, which the editor then says the document makes itself (its last resort), fails too.
// argv:
// worker, browser, route (native or wasm). The journey list runs it in Firefox, on both routes:
// Chrome squashes the page's own paint into the layer of what stands over the glyph canvases, a
// layer as large as what the tool draws there, and rasterizes it with that layer, so in Chrome a
// change of tool alters pictures and the edges of shapes by a few levels all over a page though the
// page draws the same. What this guards against is in the page's code, which Firefox runs on both
// routes. LITRYN_QUIET_SHOTS, when set, names a folder that keeps every shot; a failing shot and
// its differences are kept there or in the run's temporary folder. LITRYN_QUIET_ONLY, names
// separated by commas, checks only those examples and starters, to see one failure again; the run
// then says it checked only those. The page frame's scrollbars, the browser's own, are hidden for
// the shots, and the rulers, which lie over the view and measure from a chosen object's page, are
// turned off (View › Rulers).
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import {
    awaitPublication,
    clickExample,
    examplesShown,
    queriesQuiet,
    withEditorBrowser,
} from './editor_browser_driver.mjs';
import { hook, hookKey, jsHook } from './editor_hooks.mjs';
import { decodePng, encodePng } from './png_pixels.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const [worker, browser = 'google-chrome', route = 'native'] = process.argv.slice(2);
const app =
    route === 'wasm'
        ? await launchBrowserEditor(process.env.LITRYN_BROWSER_ASSETS)
        : await launchEditor({
              worker,
              editorAssets: process.env.LITRYN_EDITOR_ASSETS,
              inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS,
              family: 'Tinos',
              fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
                  path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
              ),
          });
const shots = process.env.LITRYN_QUIET_SHOTS || temporaryDirectory('litryn-quiet-canvas-');
await fs.mkdir(shots, { recursive: true });
const only = process.env.LITRYN_QUIET_ONLY ? process.env.LITRYN_QUIET_ONLY.split(',') : null;

// The part of `shot` the page frame shows, its viewport `view` in the window's pixels: from the
// device pixel nearest the viewport's corner, as canvasState counts.
function crop(shot, view) {
    const x0 = Math.round(view.x),
        y0 = Math.round(view.y),
        width = Math.min(Math.round(view.width), shot.width - x0),
        height = Math.min(Math.round(view.height), shot.height - y0);
    const rgb = new Uint8Array(width * height * 3);
    for (let y = 0; y < height; y++)
        rgb.set(
            shot.rgb.subarray(
                ((y0 + y) * shot.width + x0) * 3,
                ((y0 + y) * shot.width + x0 + width) * 3,
            ),
            y * width * 3,
        );
    return { width, height, rgb };
}

// What may differ, one byte a pixel of the frame's viewport. Each shape is convex, given by its
// corners in the viewport's pixels: an area is what it covers drawn with a stroke `stroke` wide
// (its edges moved out by half that, mitred); a band is its outline alone, the stroke either side
// of it; a pixel may differ where its square meets either, grown by one pixel.
function allowance(width, height) {
    const mask = new Uint8Array(width * height);
    // Each edge's line, its normal pointing out of the shape.
    const planes = (points) => {
        const cx = points.reduce((n, p) => n + p[0], 0) / points.length,
            cy = points.reduce((n, p) => n + p[1], 0) / points.length;
        return points
            .map((p, i) => {
                const q = points[(i + 1) % points.length];
                const length = Math.hypot(q[0] - p[0], q[1] - p[1]);
                let [nx, ny] = [(q[1] - p[1]) / length, (p[0] - q[0]) / length];
                if (nx * (cx - p[0]) + ny * (cy - p[1]) > 0) [nx, ny] = [-nx, -ny];
                // How far a pixel's square reaches along the normal from its centre.
                return {
                    nx,
                    ny,
                    c: nx * p[0] + ny * p[1],
                    half: (Math.abs(nx) + Math.abs(ny)) / 2,
                };
            })
            .filter((h) => Number.isFinite(h.nx));
    };
    const mark = (points, grow, keep) => {
        const xs = points.map((p) => p[0]),
            ys = points.map((p) => p[1]);
        const reach = grow * Math.SQRT2 + 2;
        const [x0, x1, y0, y1] = [
            Math.max(0, Math.floor(Math.min(...xs) - reach)),
            Math.min(width - 1, Math.ceil(Math.max(...xs) + reach)),
            Math.max(0, Math.floor(Math.min(...ys) - reach)),
            Math.min(height - 1, Math.ceil(Math.max(...ys) + reach)),
        ];
        for (let y = y0; y <= y1; y++)
            for (let x = x0; x <= x1; x++) if (keep(x + 0.5, y + 0.5)) mask[y * width + x] = 1;
    };
    // The pixel's square meets the shape grown by `r`, or lies wholly inside it shrunk by `r`.
    const meets = (sides, x, y, r) => sides.every((h) => h.nx * x + h.ny * y - h.c <= r + h.half);
    const within = (sides, x, y, r) => sides.every((h) => h.nx * x + h.ny * y - h.c + h.half < -r);
    // A segment's stroke as its rectangle, square ends included.
    const strokeOf = ([a, b], r) => {
        const length = Math.hypot(b[0] - a[0], b[1] - a[1]) || 1;
        const [ux, uy] = [((b[0] - a[0]) / length) * r, ((b[1] - a[1]) / length) * r];
        return [
            [a[0] - ux - uy, a[1] - uy + ux],
            [b[0] + ux - uy, b[1] + uy + ux],
            [b[0] + ux + uy, b[1] + uy - ux],
            [a[0] - ux + uy, a[1] - uy - ux],
        ];
    };
    return {
        mask,
        area(points, stroke) {
            const sides = planes(points),
                r = stroke / 2 + 1;
            mark(points, r, (x, y) => meets(sides, x, y, r));
        },
        band(points, stroke, closed = true) {
            const r = stroke / 2 + 1;
            if (!closed) {
                for (let i = 0; i + 1 < points.length; i++) {
                    const rect = strokeOf([points[i], points[i + 1]], stroke / 2);
                    const sides = planes(rect);
                    mark(rect, 1, (x, y) => meets(sides, x, y, 1));
                }
                return;
            }
            const sides = planes(points);
            mark(points, r, (x, y) => meets(sides, x, y, r) && !within(sides, x, y, r));
        },
    };
}

// The pixels on the pages in view (`pages`, boxes in the viewport's pixels) that cover any part of
// one, one byte a pixel: what is compared. Around the pages stands the browser's own scrollbar.
function onPages(width, height, pages) {
    const region = new Uint8Array(width * height);
    for (const [left, top, right, bottom] of pages)
        for (let y = Math.max(0, Math.floor(top)); y < Math.min(height, Math.ceil(bottom)); y++)
            region.fill(
                1,
                y * width + Math.max(0, Math.floor(left)),
                y * width + Math.min(width, Math.ceil(right)),
            );
    return region;
}

// The pixels of `b` on the pages (`region`) that differ from `a` where `mask` allows none: their
// count, box and a picture of them (red, over `b` dimmed; allowed differences blue).
function outside(a, b, mask, region) {
    assert(a.width === b.width && a.height === b.height, 'shots of one size');
    const picture = { width: b.width, height: b.height, rgb: new Uint8Array(b.rgb.length) };
    let count = 0,
        allowed = 0,
        box = null;
    const points = [];
    for (let i = 0, p = 0; p < a.width * a.height; p++, i += 3) {
        const same =
            a.rgb[i] === b.rgb[i] && a.rgb[i + 1] === b.rgb[i + 1] && a.rgb[i + 2] === b.rgb[i + 2];
        for (let k = 0; k < 3; k++) picture.rgb[i + k] = 128 + (b.rgb[i + k] >> 1);
        if (same || !region[p]) continue;
        if (mask[p]) {
            allowed++;
            picture.rgb.set([0, 0, 255], i);
            continue;
        }
        count++;
        picture.rgb.set([255, 0, 0], i);
        const x = p % a.width,
            y = Math.floor(p / a.width);
        if (count === 1 || count % 997 === 0) points.push([x + 0.5, y + 0.5]);
        box = box
            ? [Math.min(box[0], x), Math.min(box[1], y), Math.max(box[2], x), Math.max(box[3], y)]
            : [x, y, x, y];
    }
    return { count, allowed, box, picture, points: points.slice(0, 4) };
}

// What the frame's document shows at each point of the crop (canvasState): the elements there,
// topmost first, as far as the page they stand on, each with what paints it.
function drawnAt(frameSelector, points) {
    const f = document.querySelector(frameSelector),
        d = f.contentDocument,
        box = f.getBoundingClientRect();
    const [dx, dy] = [box.x + f.clientLeft, box.y + f.clientTop].map((v) => Math.round(v) - v);
    const paint = (e) => {
        const s = getComputedStyle(e);
        return `${e.localName}${[...e.attributes]
            .filter((a) => a.name.startsWith('data-') && a.name !== 'data-test')
            .map((a) => `[${a.name}${a.value ? '=' + a.value.slice(0, 24) : ''}]`)
            .join(
                '',
            )} fill ${s.fill} ${s.fillOpacity} stroke ${s.stroke} ${s.strokeWidth} ${s.strokeOpacity}`;
    };
    return points.map(([x, y]) => {
        const under = d.elementsFromPoint(x + dx, y + dy);
        const page = under.findIndex((e) => e.matches('svg.page'));
        return `(${x},${y}): ${under
            .slice(0, page < 0 ? 3 : page)
            .map(paint)
            .join(' / ')}`;
    });
}

// Read in the editor's window: the frame's viewport, whether the pages in view are drawn as a
// shot may show them, and the geometry of what the canvas draws, in the pixels of the shot's part
// that `crop` takes. A page is drawn with its box's corner at the device pixel nearest it, and all
// it holds with it, as Firefox draws one: measured on eight examples whose pages stand from 0.05 to
// 0.5 of a pixel off one, lines drawn on each page stood where that rule puts them to 0.03 pixel.
function canvasState(frameSelector, rulerSelectors, gripSelector) {
    const f = document.querySelector(frameSelector),
        w = f.contentWindow,
        d = w.document;
    const box = f.getBoundingClientRect();
    const [left, top] = [box.x + f.clientLeft, box.y + f.clientTop];
    // How far the page holding `element` is drawn from where it stands, in the crop's pixels.
    const placed = (element) => {
        const page = element.closest('svg.page')?.getBoundingClientRect() ?? { x: 0, y: 0 };
        return [
            Math.round(left + page.x) - page.x - Math.round(left),
            Math.round(top + page.y) - page.y - Math.round(top),
        ];
    };
    const [vw, vh] = [d.documentElement.clientWidth, d.documentElement.clientHeight];
    const pages = [...d.querySelectorAll('#document svg.page')];
    const installer = w.litrynPreviewInstallation,
        publication = w.litrynPreview?.publication;
    const inView = pages
        .map((page, index) => {
            const r = page.getBoundingClientRect();
            const at = {
                left: Math.max(0, r.left),
                top: Math.max(0, r.top),
                right: Math.min(vw, r.right),
                bottom: Math.min(vh, r.bottom),
            };
            return at.right > at.left && at.bottom > at.top ? { index, at, r } : null;
        })
        .filter(Boolean);
    const drawn = inView.every(({ index, at }) => installer?.painted(publication, index, at));
    const pictures = [...d.querySelectorAll('image')].every((i) => i.complete !== false);
    const caret = d.getElementById('litryn-caret');
    // An element's own coordinates (page inches) in the crop's pixels.
    const toView = (element) => {
        const m = element.getScreenCTM(),
            [dx, dy] = placed(element);
        return (x, y) => {
            const p = new DOMPoint(x, y).matrixTransform(m);
            return [p.x + dx, p.y + dy];
        };
    };
    const scaleOf = (element) => {
        const m = element.getScreenCTM();
        return Math.sqrt(Math.abs(m.a * m.d - m.b * m.c));
    };
    const number = (element, name) => Number(element.getAttribute(name) ?? 0);
    const rectCorners = (element, x, y, width, height) => {
        const at = toView(element);
        return [at(x, y), at(x + width, y), at(x + width, y + height), at(x, y + height)];
    };
    const rectOf = (rect) => [
        number(rect, 'x'),
        number(rect, 'y'),
        number(rect, 'width'),
        number(rect, 'height'),
    ];
    // A stroke's width in pixels: user units scaled, or pixels where it does not scale.
    const stroke = (element) => {
        const width = Number(getComputedStyle(element).strokeWidth.replace('px', '')) || 0;
        return element.getAttribute('vector-effect') === 'non-scaling-stroke'
            ? width
            : width * scaleOf(element);
    };
    const shown = (element) => {
        const style = getComputedStyle(element);
        return (
            style.display !== 'none' &&
            style.visibility !== 'hidden' &&
            style.strokeOpacity !== '0' &&
            !element.closest('[style*="display: none"]')
        );
    };
    const guides = [...d.querySelectorAll('[data-publishing-guide] > rect')].map((rect) => ({
        id: rect.parentElement.getAttribute('data-publishing-guide'),
        box: rectOf(rect),
        corners: rectCorners(rect, ...rectOf(rect)),
        stroke: stroke(rect),
        scale: scaleOf(rect),
    }));
    const frames = [...d.querySelectorAll('[data-publishing-frame]')].map((layer) => {
        const rect = layer.querySelector(':scope > rect');
        return {
            id: layer.getAttribute('data-publishing-frame'),
            key: layer.getAttribute('data-publishing-object'),
            box: rectOf(rect),
            corners: rectCorners(rect, ...rectOf(rect)),
            stroke: stroke(rect),
            scale: scaleOf(rect),
            transform: layer.getAttribute('transform'),
            at: (() => {
                const at = toView(rect);
                const [x, y, width, height] = rectOf(rect);
                return {
                    corner: [
                        at(x + width - 0.05, y + height - 0.05),
                        at(x + width + 0.05, y + height - 0.05),
                        at(x + width + 0.05, y + height + 0.05),
                        at(x + width - 0.05, y + height + 0.05),
                    ],
                };
            })(),
        };
    });
    // Whether a ruler lies over the page frame (rulers.ts).
    const rulers = rulerSelectors.some((selector) => {
        const ruler = document.querySelector(selector);
        return !!ruler && !ruler.hidden;
    });
    // Each page's cut box in the viewport, where its bands begin (page_edge.ts): the band above
    // ends there and the others begin there; on a side with no band, its box's edge.
    const cutOf = (svg, r) => {
        const [before, after, above, below] = ['before', 'after', 'above', 'below'].map((side) =>
            svg.querySelector(`rect[data-publishing-edge="${side}"]`)?.getBoundingClientRect(),
        );
        return {
            left: before ? before.right : r.left,
            top: above ? above.bottom : r.top,
            right: after ? after.left : r.right,
            bottom: below ? below.top : r.bottom,
        };
    };
    // Whether every band on a page has `strength`: 1, the Text tool's, which covers what stands
    // off the page, or Select's veil.
    const banded = (svg, strength) => {
        const bands = [...svg.querySelectorAll('rect[data-publishing-edge]')];
        return bands.length > 0 && bands.every((e) => e.getAttribute('fill-opacity') === strength);
    };
    // The chosen handle: what draws its outline, and its grips.
    const pressable = '[data-publishing-object], [data-publishing-in-text], [data-publishing-free]';
    const chosenLayer = [...d.querySelectorAll(pressable)].find(
        (e) => e.getAttribute('aria-pressed') === 'true',
    );
    const chosen = chosenLayer && {
        key:
            chosenLayer.getAttribute('data-publishing-object') ??
            chosenLayer.getAttribute('data-publishing-in-text') ??
            chosenLayer.getAttribute('data-publishing-free'),
        outlines: [
            ...(chosenLayer.hasAttribute('data-publishing-frame')
                ? [chosenLayer.querySelector(':scope > rect')]
                : []),
            ...chosenLayer.querySelectorAll('[data-outline], [data-line-outline]'),
        ]
            .filter((e) => e && shown(e))
            .map((e) => {
                if (e.localName === 'rect')
                    return {
                        points: rectCorners(e, ...rectOf(e)),
                        closed: true,
                        stroke: stroke(e),
                    };
                // Round its corners and curves: a point of it every other pixel.
                const length = e.getTotalLength(),
                    at = toView(e),
                    pieces = Math.max(1, Math.ceil((length * scaleOf(e)) / 2));
                const points = Array.from({ length: pieces + 1 }, (_, i) => {
                    const { x, y } = e.getPointAtLength((length * i) / pieces);
                    return at(x, y);
                });
                return { points, closed: false, stroke: stroke(e) };
            }),
        grips: [...chosenLayer.querySelectorAll(gripSelector)]
            .filter((e) => shown(e) || e.localName === 'circle')
            .map((e) => {
                if (e.localName === 'circle') {
                    const [cx, cy, r] = ['cx', 'cy', 'r'].map((n) => number(e, n));
                    return {
                        points: rectCorners(e, cx - r, cy - r, 2 * r, 2 * r),
                        stroke: stroke(e),
                    };
                }
                return { points: rectCorners(e, ...rectOf(e)), stroke: stroke(e) };
            }),
    };
    return {
        view: { x: left, y: top, width: vw, height: vh },
        // Each page's cut box in view, its bleed included, a pixel clear of its bands' soft edge.
        pages: inView.map(({ index, r }) => {
            const [dx, dy] = placed(pages[index]);
            const cut = cutOf(pages[index], r);
            const shown = {
                left: Math.max(0, cut.left + 1),
                top: Math.max(0, cut.top + 1),
                right: Math.min(vw, cut.right - 1),
                bottom: Math.min(vh, cut.bottom - 1),
            };
            return [shown.left + dx, shown.top + dy, shown.right + dx, shown.bottom + dy];
        }),
        cut: inView.every(({ index }) => banded(pages[index], '1')),
        veiled: inView.every(({ index }) => banded(pages[index], '0.6')),
        drawn: drawn && pictures,
        caret: !!caret && !caret.hidden,
        bars: d.documentElement.style.scrollbarWidth !== 'none',
        pending: !!w.litrynPreview?.pendingPages?.(),
        guides,
        frames,
        // The labels of lines: each has a guide, and its line's handle in place of its own.
        labels: d.querySelectorAll('[data-publishing-line-part="label"]').length,
        rulers,
        chosen,
        pressed: [...d.querySelectorAll(pressable)].filter(
            (e) => e.getAttribute('aria-pressed') === 'true',
        ).length,
        focused:
            d.activeElement
                ?.closest?.('[data-publishing-object]')
                ?.getAttribute('data-publishing-object') ?? null,
    };
}

// The handles in view to choose, one of each kind, each with a point in it that a press there
// takes (not one of its grips or its outlet, which resize, turn or thread, nor the box of the object
// chosen, which keeps a press there unless this one is painted above it: the handles stand in page
// and paint order).
function candidates(frameSelector, wanted, gripSelector) {
    const f = document.querySelector(frameSelector),
        d = f.contentDocument;
    const [vw, vh] = [d.documentElement.clientWidth, d.documentElement.clientHeight];
    const box = f.getBoundingClientRect();
    const [left, top] = [box.x + f.clientLeft, box.y + f.clientTop];
    const chosen = [
        ...d.querySelectorAll(
            '[data-publishing-object], [data-publishing-in-text], [data-publishing-free]',
        ),
    ].find((e) => e.getAttribute('aria-pressed') === 'true');
    const held = chosen?.querySelector(':scope > rect, [data-outline]')?.getBoundingClientRect();
    const beneath = (layer) =>
        !!held &&
        layer !== chosen &&
        !chosen.contains(layer) &&
        !layer.contains(chosen) &&
        !!(layer.compareDocumentPosition(chosen) & Node.DOCUMENT_POSITION_FOLLOWING);
    const keeps = (x, y) => x >= held.left && x <= held.right && y >= held.top && y <= held.bottom;
    const kindOf = (layer) => {
        if (layer.hasAttribute('data-publishing-frame')) return 'text frame';
        if (layer.hasAttribute('data-publishing-group')) return 'group';
        if (
            layer.hasAttribute('data-publishing-in-text') ||
            layer.hasAttribute('data-publishing-free')
        )
            return 'object in text';
        const label = layer.getAttribute('aria-label') ?? '';
        if (label.startsWith('Image')) return 'picture';
        if (label.startsWith('line')) return 'line';
        return 'shape';
    };
    const found = new Map();
    const layers = [
        ...d.querySelectorAll(
            '[data-publishing-object], [data-publishing-in-text], [data-publishing-free]',
        ),
    ];
    for (const layer of layers) {
        const kind = kindOf(layer);
        if (kind !== wanted || found.has(kind) || getComputedStyle(layer).display === 'none')
            continue;
        const r = layer.getBoundingClientRect();
        const [x0, y0, x1, y1] = [
            Math.max(r.left, 4),
            Math.max(r.top, 4),
            Math.min(r.right, vw - 4),
            Math.min(r.bottom, vh - 4),
        ];
        if (!(x1 > x0 && y1 > y0)) continue;
        // The points of a grid over it, those nearest its middle first, each at the whole pixel of
        // the window the click is sent to (Firefox takes no fraction of one): the first there on the
        // layer itself, off its grips and off the box of a chosen object painted above it, is
        // clicked.
        const points = [];
        for (let i = 1; i < 12; i++)
            for (let j = 1; j < 12; j++)
                points.push([x0 + ((x1 - x0) * j) / 12, y0 + ((y1 - y0) * i) / 12]);
        const [mx, my] = [(x0 + x1) / 2, (y0 + y1) / 2];
        points.sort((a, b) => Math.hypot(a[0] - mx, a[1] - my) - Math.hypot(b[0] - mx, b[1] - my));
        const below = beneath(layer);
        for (const [px, py] of points) {
            const [x, y] = [Math.round(left + px), Math.round(top + py)];
            if (below && keeps(x - left, y - top)) continue;
            const under = d.elementFromPoint(x - left, y - top);
            if (under && layer.contains(under) && !under.closest(gripSelector)) {
                found.set(kind, {
                    kind,
                    key:
                        layer.getAttribute('data-publishing-object') ??
                        layer.getAttribute('data-publishing-in-text') ??
                        layer.getAttribute('data-publishing-free'),
                    x,
                    y,
                });
                break;
            }
        }
    }
    return { kinds: [...found.values()] };
}

// The kinds of object chosen, one of each in view: a group last, as choosing it shows the handles
// of what it holds.
// What a chosen object is resized, turned, threaded and, a line, led elsewhere by.
const GRIPS = [
    '[data-grip]',
    '[data-publishing-resize]',
    '[data-publishing-outlet]',
    '[data-publishing-turn]',
    '[data-publishing-line-part]:not([data-publishing-line-part="label"])',
].join();
const KINDS = ['text frame', 'shape', 'line', 'picture', 'object in text', 'group'];
// What a press on something painted that the session lists nothing for says (canvas.made-by-document).
const LAST_RESORT = 'The document makes this object itself.';
const failures = [];
let stage = 'start';
try {
    await withEditorBrowser(browser, async (b) => {
        const frame = jsHook('preview.frame');
        const strips = JSON.stringify([hook('canvas.ruler-top'), hook('canvas.ruler-left')]);
        const grips = JSON.stringify(GRIPS);
        const read = () => b.evaluate(`(${canvasState.toString()})(${frame},${strips},${grips})`);
        const there = (points) =>
            b.evaluate(`(${drawnAt.toString()})(${frame}, ${JSON.stringify(points)})`);
        const pick = (kind) =>
            b.evaluate(`(${candidates.toString()})(${frame}, ${JSON.stringify(kind)}, ${grips})`);
        const click = async (selector) => {
            await b.reveal(selector);
            await b.clickElement(selector);
        };
        // Two frames painted in the page after `ready`, so a shot shows what the page drew.
        const frames = () =>
            b.evaluate(
                `new Promise((r)=>{const w=document.querySelector(${frame}).contentWindow;w.requestAnimationFrame(()=>w.requestAnimationFrame(()=>r(true)))})`,
            );
        // The pages in view drawn, their glyphs and pictures, with no page pending.
        const settled = async (ready) => {
            await queriesQuiet(b);
            await b.wait(async () => {
                const s = await read();
                return s.drawn && !s.pending && ready(s);
            });
            await frames();
            const s = await read();
            assert(!s.bars, `${stage}: the page frame shows its scrollbars again`);
            return s;
        };
        // A shot of the frame's viewport once two in a row, two painted frames apart, are the same
        // pixels: a page still drawing (a picture decoded, a tile drawn again) is never compared.
        const shoot = async (name, view) => {
            const file = path.join(shots, `${name}.png`);
            const take = async () => {
                await b.screenshot(file);
                return crop(decodePng(await fs.readFile(file)), view);
            };
            let shot = await take();
            for (let i = 0; ; i++) {
                await frames();
                const again = await take();
                if (Buffer.compare(Buffer.from(again.rgb), Buffer.from(shot.rgb)) === 0) break;
                assert(i < 20, `${name}: the page stands still to be shot`);
                shot = again;
            }
            if (!process.env.LITRYN_QUIET_SHOTS) await fs.rm(file);
            return shot;
        };
        const keep = async (name, picture) =>
            fs.writeFile(path.join(shots, `${name}.png`), encodePng(picture));
        const tool = async (selector) => {
            await click(selector);
            await b.wait(() =>
                b.evaluate(
                    `document.querySelector(${JSON.stringify(selector)}).getAttribute('aria-pressed')==='true'`,
                ),
            );
        };

        await b.viewport(1440, 1000);
        await b.navigate(app.url);
        await b.wait(async () => {
            try {
                return await b.evaluate(
                    `!!document.querySelector(${frame})?.contentWindow?.litrynPreview`,
                );
            } catch {
                return false;
            }
        });
        await awaitPublication(b);
        await b.evaluate('window.confirm=()=>true');
        await click(hook('menu.view'));
        await click(hook('view.rulers'));

        // What the menus open: every example's name, every starter's key.
        stage = 'lists';
        await click(hook('menu.file'));
        await click(hook('file.examples'));
        await examplesShown(b);
        const examples = await b.evaluate(
            `[...document.querySelectorAll(${jsHook('examples.list', ' button')})].map((e)=>e.textContent)`,
        );
        await b.key('Escape');
        await click(hook('menu.file'));
        await click(hook('file.new'));
        await b.wait(() => b.evaluate(`document.querySelector(${jsHook('new.dialog')}).open`));
        const starters = await b.evaluate(
            `[...document.querySelectorAll(${jsHook('new.starter')})].map((e)=>e.dataset.testKey)`,
        );
        await b.key('Escape');
        assert(examples.length > 50 && starters.length > 20, 'the menus list their documents');

        const documentId = () =>
            b.evaluate(`(async()=>(await(await fetch('state')).json()).document)()`);
        const open = async ([kind, name]) => {
            const before = await documentId();
            await click(hook('menu.file'));
            if (kind === 'example') {
                await click(hook('file.examples'));
                await clickExample(b, name);
            } else {
                await click(hook('file.new'));
                await b.wait(() =>
                    b.evaluate(`document.querySelector(${jsHook('new.dialog')}).open`),
                );
                await click(hookKey('new.starter', name));
            }
            await b.wait(async () => (await documentId()) !== before);
            await awaitPublication(b);
        };

        const documents = [
            ...examples.map((name) => ['example', name]),
            ...starters.map((name) => ['starter', name]),
        ].filter(([, name]) => !only || only.includes(name));
        assert(documents.length === (only ?? documents).length, 'each document named is there');
        const times = [];
        for (const item of documents) {
            const started = Date.now();
            const label = `${item[0]} ${item[1]}`;
            const tag = `${route}-${b.firefox ? 'firefox' : 'chrome'}-${item[1].replace(/[^A-Za-z0-9]+/g, '-')}`;
            stage = `${label}: opened`;
            await open(item);

            stage = `${label}: the Text tool`;
            // The frame's scrollbars are the browser's, not the canvas's (Firefox draws its overlay
            // scrollbars over the pages a moment after a change): none for the shots.
            await b.evaluate(
                `document.querySelector(${frame}).contentDocument.documentElement.style.scrollbarWidth='none'`,
            );
            // The keyboard in the document's name, off the page: no caret blinks in a shot, and
            // the pointer rests off the page.
            await tool(hook('tool.text'));
            await click(hook('file.name'));
            const text = await settled((s) => !s.chosen && !s.rulers && s.cut && !s.caret);
            const a = await shoot(`${tag}-text`, text.view);

            stage = `${label}: Select objects`;
            await tool(hook('tool.select'));
            await click(hook('file.name'));
            const selecting = await settled(
                (s) =>
                    !s.rulers &&
                    s.veiled &&
                    !s.pressed &&
                    !s.caret &&
                    s.frames.length + s.labels >= text.guides.length,
            );
            const bShot = await shoot(`${tag}-select`, selecting.view);
            const quiet = allowance(bShot.width, bShot.height);
            // Each text frame's own box, as its guide draws it, is the box its handle draws.
            let labels = selecting.labels;
            for (const guide of text.guides) {
                const handle = selecting.frames.find((f) => f.id === guide.id);
                if (!handle && labels-- > 0) {
                    quiet.band(guide.corners, guide.stroke); // Gone with the Text tool.
                    continue;
                }
                if (!handle) {
                    failures.push(`${label}: text frame ${guide.id} has a guide and no handle`);
                    continue;
                }
                if (handle.box.some((v, i) => Math.abs(v - guide.box[i]) > 1e-9))
                    failures.push(
                        `${label}: text frame ${guide.id}'s handle box ${handle.box} is not its own ${guide.box}`,
                    );
            }
            // A text frame's edge as Select objects draws it at rest: its box, as its guide or
            // its handle strokes it, and its corner.
            const edges = (mask, handle) => {
                const guide = text.guides.find((g) => g.id === handle.id);
                mask.band(
                    guide?.corners ?? handle.corners,
                    Math.max(handle.stroke, guide?.stroke ?? 0),
                );
                mask.area(handle.at.corner, 0.015625 * handle.scale);
            };
            for (const handle of selecting.frames) edges(quiet, handle);
            // Within each page's cut box, the Text tool's.
            const region = onPages(bShot.width, bShot.height, text.pages);
            const plain = outside(a, bShot, quiet.mask, region);
            if (plain.count) {
                failures.push(
                    `${label}: Select objects with nothing chosen draws ${plain.count} pixels besides its frames' edges, within [${plain.box}] (${tag}-quiet-differs.png): ${(await there(plain.points)).join('; ')}`,
                );
                await keep(`${tag}-quiet-differs`, plain.picture);
                if (!process.env.LITRYN_QUIET_SHOTS) {
                    await keep(`${tag}-text`, a);
                    await keep(`${tag}-select`, bShot);
                }
            }

            // One object of each kind chosen by a click, each choice in place of the one before,
            // the pointer then off the page.
            for (const kind of KINDS) {
                const choice = (await pick(kind)).kinds[0];
                if (!choice) continue;
                stage = `${label}: ${choice.kind} ${choice.key} chosen`;
                await b.click(choice.x, choice.y);
                const chosen = await b
                    .wait(async () => (await read()).chosen?.key === choice.key, 100)
                    .then(
                        () => true,
                        () => false,
                    );
                const said = await b.evaluate(
                    `(()=>{const n=document.querySelector(${jsHook('status.notice')});return n&&!n.hidden?n.textContent:''})()`,
                );
                if (said === LAST_RESORT)
                    failures.push(
                        `${label}: a click on ${choice.kind} ${choice.key} found no object the session lists: "${said}"`,
                    );
                if (!chosen) {
                    failures.push(
                        `${label}: a click on ${choice.kind} ${choice.key} chose nothing`,
                    );
                    continue;
                }
                await b.move(selecting.view.x + 6, selecting.view.y + 6);
                const state = await settled((s) => s.chosen?.key === choice.key);
                const c = await shoot(`${tag}-${choice.kind.replace(/ /g, '-')}`, state.view);
                // Its outline and grips chosen, in place of its edge at rest if it is a frame.
                const own = allowance(c.width, c.height);
                for (const line of state.chosen.outlines)
                    own.band(line.points, line.stroke, line.closed);
                for (const grip of state.chosen.grips) own.area(grip.points, grip.stroke);
                for (const handle of selecting.frames.filter((f) => f.key === choice.key))
                    edges(own, handle);
                const differs = outside(bShot, c, own.mask, region);
                if (differs.count) {
                    const name = `${tag}-${choice.kind.replace(/ /g, '-')}-differs`;
                    failures.push(
                        `${label}: choosing ${choice.kind} ${choice.key} draws ${differs.count} pixels besides its outline and grips, within [${differs.box}] (${name}.png): ${(await there(differs.points)).join('; ')}`,
                    );
                    await keep(name, differs.picture);
                }
            }
            times.push([label, Date.now() - started]);
        }
        const slowest = [...times].sort((x, y) => y[1] - x[1]).slice(0, 5);
        console.log(
            `MEASURES ${browser} ${route} ${JSON.stringify({ documents: times.length, ms: times.reduce((n, [, t]) => n + t, 0), slowest })}`,
        );
    });
    stage = 'every document checked';
    assert.deepEqual(failures, [], 'the canvas draws nothing but what its tool shows');
    console.log(
        `PASS quiet canvas (${browser}, ${route}): ${only ? `only ${only.join(', ')}` : 'every example and starter'}, Select objects drawing only its frames' edges and the chosen object's outline and grips`,
    );
} catch (error) {
    console.error(`FAIL at ${stage}`);
    for (const failure of failures) console.error(`FAILURE ${failure}`);
    throw error;
} finally {
    await app.close();
}
