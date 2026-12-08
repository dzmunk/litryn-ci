'use strict';
// Glyph paint on canvas (OUTPUT, Glyph runs). Each `<g data-glyphs>` run of the editor's
// page paint becomes a layer in a foreignObject at the same place under the same parent, so
// scope transforms, clips, masks and opacity apply exactly as before and paint order is
// unchanged; the page's other paint stays SVG. A layer is drawn only near the viewport and
// released far from it, at the scale it is shown, so it is sharp at every zoom: one canvas while
// that is small, and at a zoom where it is not, square tiles of it, only those near the viewport
// drawn and the others released, so its memory is bounded by the viewport's size whatever the
// zoom. When a run changes, only the band its changed glyphs covered or now cover is cleared and
// drawn again. This is paint only: the reader, never these pixels, answers hit tests and edit
// targets.
const litrynGlyphCss = 96;
// A layer up to this many device pixels is one canvas; a larger one is drawn in tiles.
const litrynGlyphWhole = 8 * 1024 * 1024;
// A tile's side, device pixels.
const litrynGlyphTileSide = 512;
// Tiles are drawn within this share of the viewport's size around it, and kept within twice it.
const litrynGlyphNear = 0.25;
const litrynGlyphOutlines = new Map();
// Outline d -> Path2D and the bounds of its points, which contain the outline: a curve lies
// within the hull of its control points.
const litrynGlyphOutline = (d) => {
    let outline = litrynGlyphOutlines.get(d);
    if (outline) return outline;
    const numbers = d.split(/[ MLQCZ]+/).filter((n) => n !== '');
    let minX = Infinity,
        minY = Infinity,
        maxX = -Infinity,
        maxY = -Infinity;
    for (let i = 0; i + 1 < numbers.length; i += 2) {
        const x = Number(numbers[i]),
            y = Number(numbers[i + 1]);
        if (x < minX) minX = x;
        if (x > maxX) maxX = x;
        if (y < minY) minY = y;
        if (y > maxY) maxY = y;
    }
    outline = {
        path: new Path2D(d),
        bounds: numbers.length ? [minX, minY, maxX, maxY] : null,
    };
    if (litrynGlyphOutlines.size > 65536) litrynGlyphOutlines.clear();
    litrynGlyphOutlines.set(d, outline);
    return outline;
};
// Through the scopes between this node's parent and the page: how many local units one page
// inch spans (the canvas is rasterized at the scale it is shown), and whether any transforms.
const litrynGlyphScope = (node) => {
    let scale = 1,
        transformed = false;
    for (let e = node.parentNode; e && e.localName !== 'svg'; e = e.parentNode) {
        const t = e.getAttribute && e.getAttribute('transform');
        if (!t) continue;
        const m = /^matrix\(([^)]+)\)$/.exec(t);
        const v = m ? m[1].split(' ').map(Number) : [];
        if (v.length !== 6 || v.some((n) => !Number.isFinite(n)))
            throw Error('Invalid native scope transform');
        scale *= Math.sqrt(Math.abs(v[0] * v[3] - v[1] * v[2])) || 1;
        transformed = true;
    }
    return { scale, transformed };
};
// A glyph's ink box in page inches, or null for an empty outline: its outline's bounds through its
// matrix, all four corners for a glyph turned on a path.
const litrynGlyphInk = (outline, m) => {
    if (!outline.bounds) return null;
    const [x0, y0, x1, y1] = outline.bounds;
    if (!m[1] && !m[2]) {
        const ax = m[4] + m[0] * x0,
            bx = m[4] + m[0] * x1,
            ay = m[5] + m[3] * y0,
            by = m[5] + m[3] * y1;
        return [Math.min(ax, bx), Math.min(ay, by), Math.max(ax, bx), Math.max(ay, by)];
    }
    const xs = [],
        ys = [];
    for (const [x, y] of [
        [x0, y0],
        [x1, y0],
        [x0, y1],
        [x1, y1],
    ]) {
        xs.push(m[4] + m[0] * x + m[2] * y);
        ys.push(m[5] + m[1] * x + m[3] * y);
    }
    return [Math.min(...xs), Math.min(...ys), Math.max(...xs), Math.max(...ys)];
};
const litrynGlyphUnion = (a, b) =>
    !a
        ? b
        : !b
          ? a
          : [
                Math.min(a[0], b[0]),
                Math.min(a[1], b[1]),
                Math.max(a[2], b[2]),
                Math.max(a[3], b[3]),
            ];
const litrynGlyphInside = (inner, outer) =>
    !inner ||
    (inner[0] >= outer[0] && inner[1] >= outer[1] && inner[2] <= outer[2] && inner[3] <= outer[3]);
// A text-stroke's reach past the outline, page inches: half its pen, as far again where a mitre
// (limit 4) may run out.
const litrynGlyphStrokeReach = (stroke) =>
    stroke ? (stroke.join === 'miter' ? 2 : 0.5) * stroke.width : 0;
const litrynGlyphGrow = (box, by) =>
    box && by ? [box[0] - by, box[1] - by, box[2] + by, box[3] + by] : box;
// The painted form of a run's draws: outline, matrix, fill, stroke and ink box per glyph. A run
// repeats few outlines: each is looked up once by its id (outlineOf may give a new string each
// time, which the outline cache would hash and compare whole for every glyph).
const litrynGlyphPaints = (draws, outlineOf) => {
    const outlines = new Map();
    return draws.map((draw) => {
        let outline = outlines.get(draw.id);
        if (!outline) {
            const d = outlineOf(draw.id);
            if (typeof d !== 'string') throw Error('Missing native outline');
            outline = litrynGlyphOutline(d);
            outlines.set(draw.id, outline);
        }
        return {
            outline,
            matrix: draw.matrix,
            fill: draw.fill,
            stroke: draw.stroke || null,
            gradient: draw.gradient || null,
            ink: litrynGlyphGrow(
                litrynGlyphInk(outline, draw.matrix),
                litrynGlyphStrokeReach(draw.stroke),
            ),
        };
    });
};
const litrynGlyphLayers = new Set();
let litrynGlyphZoom = 1;
let litrynGlyphObserver = null;
const litrynGlyphVisible = new WeakSet();
const litrynGlyphPixels = (layer) =>
    litrynGlyphCss * litrynGlyphZoom * (window.devicePixelRatio || 1) * layer.scale;
// Draw the glyphs whose ink meets `band` (page inches; null: all) into `context`, whose device
// pixel (0, 0) is page point (ox, oy), at `scale` device pixels an inch.
const litrynGlyphDraw = (layer, context, ox, oy, scale, band) => {
    const hidden = layer.hidden;
    for (let i = 0; i < layer.paints.length; i++) {
        const g = layer.paints[i];
        if (!g.ink || (hidden && hidden.has(layer.first + i))) continue;
        if (
            band &&
            (g.ink[2] < band[0] || g.ink[0] > band[2] || g.ink[3] < band[1] || g.ink[1] > band[3])
        )
            continue;
        const m = g.matrix;
        context.setTransform(
            scale * m[0],
            scale * m[1],
            scale * m[2],
            scale * m[3],
            scale * (m[4] - ox),
            scale * (m[5] - oy),
        );
        let path = null;
        if (g.gradient) {
            // Gradient text (OUTPUT, Gradient text): its outline in page space filled with
            // its frame's span of the gradient, whose geometry is page inches.
            path = new Path2D();
            path.addPath(g.outline.path, new DOMMatrix(m));
            context.setTransform(scale, 0, 0, scale, -scale * ox, -scale * oy);
            const q = g.gradient.geometry,
                shade = g.gradient.radial
                    ? context.createRadialGradient(q[0], q[1], 0, q[0], q[1], q[2])
                    : context.createLinearGradient(q[0], q[1], q[2], q[3]);
            for (const [offset, color] of g.gradient.stops) shade.addColorStop(offset, color);
            context.fillStyle = shade;
            context.fill(path, 'nonzero');
        } else {
            context.fillStyle = g.fill;
            context.fill(g.outline.path, 'nonzero');
        }
        if (g.stroke) {
            // Over the fill, its outline in page space: the pen is page inches whatever the
            // glyph's own scale or turn (OUTPUT, Text strokes).
            if (!path) {
                path = new Path2D();
                path.addPath(g.outline.path, new DOMMatrix(m));
            }
            context.setTransform(scale, 0, 0, scale, -scale * ox, -scale * oy);
            context.strokeStyle = g.stroke.color;
            context.lineWidth = g.stroke.width;
            context.lineJoin = g.stroke.join;
            context.miterLimit = 4;
            context.stroke(path);
        }
    }
};
// Clear and draw again the part of `canvas` (whose pixel (0, 0) is page point (ox, oy)) that
// `band` meets, in whole device pixels one wider on each side (antialiasing reaches past the
// ink); all of it when band is null.
const litrynGlyphRedraw = (layer, canvas, ox, oy, scale, band) => {
    const context = canvas.getContext('2d');
    context.setTransform(1, 0, 0, 1, 0, 0);
    if (!band) {
        context.clearRect(0, 0, canvas.width, canvas.height);
        litrynGlyphDraw(layer, context, ox, oy, scale, null);
        return;
    }
    const x0 = Math.max(0, Math.floor((band[0] - ox) * scale) - 1),
        y0 = Math.max(0, Math.floor((band[1] - oy) * scale) - 1),
        x1 = Math.min(canvas.width, Math.ceil((band[2] - ox) * scale) + 1),
        y1 = Math.min(canvas.height, Math.ceil((band[3] - oy) * scale) + 1);
    if (x1 <= x0 || y1 <= y0) return;
    context.save();
    context.beginPath();
    context.rect(x0, y0, x1 - x0, y1 - y0);
    context.clip();
    context.clearRect(x0, y0, x1 - x0, y1 - y0);
    litrynGlyphDraw(layer, context, ox, oy, scale, [
        ox + x0 / scale,
        oy + y0 / scale,
        ox + x1 / scale,
        oy + y1 / scale,
    ]);
    context.restore();
};
// The tiles of a layer near the viewport at `margin` (a share of its size): [i0, j0, i1, j1),
// empty when the layer is not shown. The viewport is taken into the layer's own CSS pixels
// through its foreignObject's screen matrix, which holds any scope's turn.
const litrynGlyphNearTiles = (layer, scale, margin) => {
    const m = layer.object.getScreenCTM && layer.object.getScreenCTM();
    const none = [0, 0, 0, 0];
    if (!m) return none;
    let inverse;
    try {
        inverse = m.inverse();
    } catch {
        return none;
    }
    const w = window.innerWidth,
        h = window.innerHeight,
        mx = w * margin,
        my = h * margin;
    let x0 = Infinity,
        y0 = Infinity,
        x1 = -Infinity,
        y1 = -Infinity;
    for (const [cx, cy] of [
        [-mx, -my],
        [w + mx, -my],
        [-mx, h + my],
        [w + mx, h + my],
    ]) {
        const x = inverse.a * cx + inverse.c * cy + inverse.e,
            y = inverse.b * cx + inverse.d * cy + inverse.f;
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
    }
    // CSS pixels of the layer to its device pixels at the scale it is drawn.
    const k = scale / litrynGlyphCss,
        side = litrynGlyphTileSide,
        columns = Math.ceil(Math.ceil(layer.box[2] * scale) / side),
        rows = Math.ceil(Math.ceil(layer.box[3] * scale) / side);
    const i0 = Math.max(0, Math.floor((x0 * k) / side)),
        j0 = Math.max(0, Math.floor((y0 * k) / side)),
        i1 = Math.min(columns, Math.ceil((x1 * k) / side)),
        j1 = Math.min(rows, Math.ceil((y1 * k) / side));
    return i1 > i0 && j1 > j0 ? [i0, j0, i1, j1] : none;
};
const litrynGlyphDropTile = (layer, key) => {
    const tile = layer.tiles.get(key);
    tile.width = tile.height = 0;
    tile.remove();
    layer.tiles.delete(key);
};
// A tiled layer's tiles follow the viewport: those within the near margin are drawn, those past
// twice it released. Each is placed in the layer's CSS pixels at its device pixels' place.
const litrynGlyphFollow = (layer) => {
    const scale = layer.drawn,
        side = litrynGlyphTileSide,
        [bx, by, bw, bh] = layer.box;
    const keep = litrynGlyphNearTiles(layer, scale, 2 * litrynGlyphNear);
    for (const [key, tile] of layer.tiles) {
        const i = tile.litrynColumn,
            j = tile.litrynRow;
        if (i < keep[0] || i >= keep[2] || j < keep[1] || j >= keep[3])
            litrynGlyphDropTile(layer, key);
    }
    const want = litrynGlyphNearTiles(layer, scale, litrynGlyphNear);
    const width = Math.ceil(bw * scale),
        height = Math.ceil(bh * scale);
    for (let j = want[1]; j < want[3]; j++)
        for (let i = want[0]; i < want[2]; i++) {
            const key = i + ',' + j;
            if (layer.tiles.has(key)) continue;
            const tile = document.createElementNS('http://www.w3.org/1999/xhtml', 'canvas');
            tile.litrynColumn = i;
            tile.litrynRow = j;
            tile.width = Math.min(side, width - i * side);
            tile.height = Math.min(side, height - j * side);
            const css = litrynGlyphCss / scale;
            tile.style.cssText =
                'position:absolute;display:block;left:' +
                i * side * css +
                'px;top:' +
                j * side * css +
                'px;width:' +
                tile.width * css +
                'px;height:' +
                tile.height * css +
                'px';
            layer.host.append(tile);
            layer.tiles.set(key, tile);
            litrynGlyphRedraw(layer, tile, bx + (i * side) / scale, by + (j * side) / scale, scale);
        }
};
// Draw the glyphs whose ink meets `band` (page inches; null: the whole layer, again from
// nothing) at the scale the layer is shown.
const litrynGlyphPaint = (layer, band) => {
    const scale = litrynGlyphPixels(layer),
        [bx, by, bw, bh] = layer.box;
    const canvas = layer.canvas;
    if (!band) {
        const width = Math.max(1, Math.ceil(bw * scale)),
            height = Math.max(1, Math.ceil(bh * scale));
        for (const key of [...layer.tiles.keys()]) litrynGlyphDropTile(layer, key);
        layer.drawn = scale;
        if (width * height > litrynGlyphWhole) {
            canvas.width = canvas.height = 0;
            canvas.hidden = true;
            layer.tiled = true;
            litrynGlyphFollow(layer);
            return;
        }
        layer.tiled = false;
        canvas.hidden = false;
        if (canvas.width !== width || canvas.height !== height) {
            canvas.width = width;
            canvas.height = height;
        }
        litrynGlyphRedraw(layer, canvas, bx, by, scale, null);
        return;
    }
    if (!layer.tiled) {
        litrynGlyphRedraw(layer, canvas, bx, by, scale, band);
        return;
    }
    const side = litrynGlyphTileSide;
    for (const tile of layer.tiles.values()) {
        const ox = bx + (tile.litrynColumn * side) / scale,
            oy = by + (tile.litrynRow * side) / scale;
        if (
            band[2] >= ox &&
            band[0] <= ox + tile.width / scale &&
            band[3] >= oy &&
            band[1] <= oy + tile.height / scale
        )
            litrynGlyphRedraw(layer, tile, ox, oy, scale, band);
    }
};
const litrynGlyphRelease = (layer) => {
    if (!layer.drawn) return;
    layer.canvas.width = layer.canvas.height = 0;
    for (const key of [...layer.tiles.keys()]) litrynGlyphDropTile(layer, key);
    layer.drawn = 0;
    layer.tiled = false;
};
// A tiled layer's tiles follow the viewport as it scrolls or resizes, once a frame.
let litrynGlyphFollowing = 0;
const litrynGlyphScrolled = () => {
    if (litrynGlyphFollowing) return;
    litrynGlyphFollowing = requestAnimationFrame(() => {
        litrynGlyphFollowing = 0;
        for (const layer of litrynGlyphLayers)
            if (layer.drawn && layer.tiled) litrynGlyphFollow(layer);
    });
};
window.addEventListener('scroll', litrynGlyphScrolled, { capture: true, passive: true });
window.addEventListener('resize', litrynGlyphScrolled);
// The editor scaled the pages without a scroll (a pinch): the tiles near the viewport change.
window.addEventListener('litryn-view', litrynGlyphScrolled);
const litrynGlyphSection = (layer) => layer.object.closest('section[data-page]');
const litrynGlyphObserve = (layer) => {
    if (!('IntersectionObserver' in window)) return litrynGlyphPaint(layer, null);
    if (!litrynGlyphObserver)
        litrynGlyphObserver = new IntersectionObserver(
            (entries) => {
                for (const entry of entries) {
                    if (entry.isIntersecting) litrynGlyphVisible.add(entry.target);
                    else litrynGlyphVisible.delete(entry.target);
                    for (const l of litrynGlyphLayers)
                        if (litrynGlyphSection(l) === entry.target) {
                            if (entry.isIntersecting) {
                                if (!l.drawn) litrynGlyphPaint(l, null);
                            } else litrynGlyphRelease(l);
                        }
                }
            },
            { rootMargin: '100% 0px' },
        );
    const section = litrynGlyphSection(layer);
    if (section) litrynGlyphObserver.observe(section);
};
// Place a layer's box: its ink, and the paper too where no scope transforms the run, so a run
// that grows within its page keeps its canvas.
const litrynGlyphPlace = (layer, ink) => {
    const pad = 2 / litrynGlyphCss;
    let box = ink;
    if (!layer.transformed && layer.paper) box = litrynGlyphUnion(box, layer.paper);
    box = box ? [box[0] - pad, box[1] - pad, box[2] + pad, box[3] + pad] : [0, 0, 0, 0];
    layer.box = [box[0], box[1], box[2] - box[0], box[3] - box[1]];
    const [x, y, width, height] = layer.box;
    // Laid out at CSS pixels per inch and scaled back, so the canvas box is not a few pixels
    // magnified by the page's viewBox.
    const object = layer.object;
    object.setAttribute(
        'transform',
        'matrix(' + 1 / litrynGlyphCss + ' 0 0 ' + 1 / litrynGlyphCss + ' ' + x + ' ' + y + ')',
    );
    object.setAttribute('width', String(width * litrynGlyphCss));
    object.setAttribute('height', String(height * litrynGlyphCss));
    layer.host.style.width = layer.canvas.style.width = width * litrynGlyphCss + 'px';
    layer.host.style.height = layer.canvas.style.height = height * litrynGlyphCss + 'px';
};
const litrynGlyphBounds = (paints) => paints.reduce((box, g) => litrynGlyphUnion(box, g.ink), null);
// Replace each `g[data-glyphs]` placeholder under `svg` with a layer for its run, in order.
// `runs` are the page's runs, each an array of draws; `first` numbers a draw within the page.
window.litrynGlyphCanvas = (svg, runs, outlineOf) => {
    const placeholders = [...svg.querySelectorAll('g[data-glyphs]')];
    if (placeholders.length !== runs.length) throw Error('Native glyph run mismatch');
    const view = (svg.getAttribute('viewBox') || '').split(' ').map(Number);
    const paper =
        view.length === 4 && view.every(Number.isFinite) ? [0, 0, view[2], view[3]] : null;
    let first = 0;
    return placeholders.map((placeholder, k) => {
        const object = document.createElementNS('http://www.w3.org/2000/svg', 'foreignObject');
        object.setAttribute('data-glyphs', '');
        object.setAttribute('pointer-events', 'none');
        // The layer's canvas, or its tiles, placed within a host of the layer's size.
        const host = document.createElementNS('http://www.w3.org/1999/xhtml', 'div');
        host.style.position = 'relative';
        const canvas = document.createElementNS('http://www.w3.org/1999/xhtml', 'canvas');
        canvas.style.display = 'block';
        canvas.width = canvas.height = 0;
        host.append(canvas);
        object.append(host);
        placeholder.replaceWith(object);
        const paints = litrynGlyphPaints(runs[k], outlineOf);
        const { scale, transformed } = litrynGlyphScope(object);
        const layer = {
            object,
            host,
            canvas,
            tiles: new Map(),
            tiled: false,
            paints,
            first,
            scale,
            transformed,
            paper,
            hidden: null,
            drawn: 0,
        };
        first += paints.length;
        litrynGlyphPlace(layer, litrynGlyphBounds(paints));
        return layer;
    });
};
// The same draws: everything but the run-relative line, cluster and logical start, which are
// diagnostics and leave the paint unchanged.
// Two draws of one line record differ only in their line header's x and y.
const litrynGlyphSame = (a, b) => {
    if (a.id !== b.id) return false;
    if (a.record && a.record === b.record)
        return a.head[1] === b.head[1] && a.head[2] === b.head[2];
    const x = a.fields,
        y = b.fields;
    for (let i = 1; i < 15; i++) if (i !== 11 && i !== 12 && x[i] !== y[i]) return false;
    // A turned glyph paints its axes too: a skew's and a rainbow's
    // glyphs stand at the same origins; a stroked glyph its stroke.
    return (
        (a.record?.turn ?? '0,0,0,0') === (b.record?.turn ?? '0,0,0,0') &&
        (a.record?.strokeKey ?? '0,0,0') === (b.record?.strokeKey ?? '0,0,0')
    );
};
// A run of a kept page changed: keep its layer, find the glyphs it shares at either end in the
// same order, and plan to repaint only the band the others cover. Applied by litrynGlyphApply.
window.litrynGlyphPlan = (layer, before, after, outlineOf) => {
    let prefix = 0,
        suffix = 0;
    while (
        prefix < before.length &&
        prefix < after.length &&
        litrynGlyphSame(before[prefix], after[prefix])
    )
        prefix++;
    while (
        suffix < before.length - prefix &&
        suffix < after.length - prefix &&
        litrynGlyphSame(before[before.length - 1 - suffix], after[after.length - 1 - suffix])
    )
        suffix++;
    const fresh = litrynGlyphPaints(after.slice(prefix, after.length - suffix), outlineOf);
    const paints = [
        ...layer.paints.slice(0, prefix),
        ...fresh,
        ...layer.paints.slice(layer.paints.length - suffix),
    ];
    const band = litrynGlyphUnion(
        litrynGlyphBounds(layer.paints.slice(prefix, layer.paints.length - suffix)),
        litrynGlyphBounds(fresh),
    );
    return { layer, paints, band, kept: prefix + suffix };
};
window.litrynGlyphApply = (plan, first) => {
    const layer = plan.layer;
    layer.paints = plan.paints;
    layer.first = first;
    if (!plan.band) return;
    const [x, y, w, h] = layer.box;
    if (!litrynGlyphInside(plan.band, [x, y, x + w, y + h])) {
        // Grown past its canvas: place it again and draw it whole.
        litrynGlyphPlace(layer, litrynGlyphBounds(layer.paints));
        if (layer.drawn) litrynGlyphPaint(layer, null);
    } else if (layer.drawn) litrynGlyphPaint(layer, plan.band);
};
// Layers become current with their page. A page that replaces one near the viewport draws at
// once; others draw when near.
window.litrynGlyphAdopt = (layers, now) => {
    // A pane child that is not a page (an empty publication's notice) has no layers.
    for (const layer of layers || []) {
        litrynGlyphLayers.add(layer);
        litrynGlyphObserve(layer);
        if (now) litrynGlyphPaint(layer, null);
    }
};
window.litrynGlyphRetire = (layers) => {
    for (const layer of layers || []) {
        litrynGlyphRelease(layer);
        litrynGlyphLayers.delete(layer);
    }
};
// Every layer shown over a rectangle (client coordinates, as the caret's) is drawn as it stands:
// the glyphs of the line there are on the page. A layer far from the viewport is drawn only when
// it comes near, and one drawn is redrawn with its changed runs in the task that installs them.
window.litrynGlyphDrawnAt = (layers, at) =>
    (layers || []).every((layer) => {
        if (layer.drawn > 0) return true;
        const box = layer.object.getBoundingClientRect();
        return (
            box.bottom < at.top || box.top > at.bottom || box.right < at.left || box.left > at.right
        );
    });
// A section's glyphs are near the viewport: the page that replaces it draws at once.
window.litrynGlyphShown = (section) => !!section && litrynGlyphVisible.has(section);
// Zoom or device pixels changed: drawn layers draw again at the scale they are shown.
window.litrynGlyphRescale = (zoom) => {
    if (!(zoom > 0)) return;
    litrynGlyphZoom = zoom;
    for (const layer of litrynGlyphLayers)
        if (layer.drawn && layer.drawn !== litrynGlyphPixels(layer)) litrynGlyphPaint(layer, null);
};
// Presentation-only hiding (Layers): the page's glyphs at these draw indices are not painted.
window.litrynGlyphHide = (layers, hidden) => {
    for (const layer of layers) {
        const before = layer.hidden;
        let mine = null;
        for (let i = 0; i < layer.paints.length; i++)
            if (hidden && hidden.has(layer.first + i)) {
                if (!mine) mine = new Set();
                mine.add(layer.first + i);
            }
        const same =
            (!before && !mine) ||
            (before && mine && before.size === mine.size && [...mine].every((i) => before.has(i)));
        layer.hidden = mine;
        if (!same && layer.drawn) litrynGlyphPaint(layer, null);
    }
};
