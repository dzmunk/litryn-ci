'use strict';
// The packet's bytes: base64 text in a complete page, or the bytes themselves from sections.
window.litrynDecodePacket = (native) => {
    const fail = () => {
        throw Error('Invalid native packet encoding');
    };
    if (
        !native ||
        !['base64-v1', 'bytes-v1'].includes(native.packetEncoding) ||
        !Number.isSafeInteger(native.packetLength) ||
        native.packetLength <= 0
    )
        fail();
    const text = native.packet,
        size = native.packetLength;
    if (native.packetEncoding === 'bytes-v1') {
        if (
            !ArrayBuffer.isView(text) ||
            Object.prototype.toString.call(text) !== '[object Uint8Array]' ||
            text.length !== size
        )
            fail();
        return text;
    }
    if (typeof text !== 'string' || !text.length || text.length % 4) fail();
    const digit = (c) =>
        c >= 65 && c <= 90
            ? c - 65
            : c >= 97 && c <= 122
              ? c - 71
              : c >= 48 && c <= 57
                ? c + 4
                : c === 43
                  ? 62
                  : c === 47
                    ? 63
                    : -1;
    const padding = text.endsWith('==') ? 2 : text.endsWith('=') ? 1 : 0;
    const meaningful = text.length - padding;
    if (/[^A-Za-z0-9+/]/.test(text.slice(0, meaningful))) fail();
    if (padding && digit(text.charCodeAt(meaningful - 1)) & (padding === 2 ? 15 : 3)) fail();
    // The declared size is checked against the text before anything is decoded or allocated.
    if ((text.length / 4) * 3 - padding !== size) fail();
    let binary;
    try {
        binary = atob(text);
    } catch {
        fail();
    }
    if (binary.length !== size) fail();
    const out = new Uint8Array(size);
    for (let i = 0; i < size; i++) out[i] = binary.charCodeAt(i);
    return out;
};
// The pages of a publication's packet, as the units that carried them: bytes only, never a
// reader, owner or authority. A fresh reader still imports the complete packet.
window.litrynDecodedPages = (native) => {
    const pages = native.packetUnits.map(({ bytes }) => bytes),
        size = pages.reduce((n, page) => n + page.length, 0);
    if (size !== native.packetLength) throw Error('Invalid native packet encoding');
    return { pages, size };
};
// The pages of a publication packet's units (packet v17): bindings, components, then per page its
// head unit (its line count at byte 64) and a unit per line. Each page's head unit and line count,
// or null when the units are not laid out so.
const litrynPacketPages = (units) => {
    if (units.length < 2 || units[0].length < 160) return null;
    const bindings = new DataView(units[0].buffer, units[0].byteOffset, units[0].byteLength),
        pages = Number(bindings.getBigUint64(64, true)),
        out = [];
    let unit = 2;
    for (let i = 0; i < pages; i++) {
        const head = units[unit];
        if (!head || head.length < 68) return null;
        const lines = new DataView(head.buffer, head.byteOffset, head.byteLength).getUint32(
            64,
            true,
        );
        out.push({ head: unit, lines });
        unit += 1 + lines;
    }
    return unit === units.length ? out : null;
};
// One generation of a reader whose module may serve other publications too (NATIVE_INSPECTION,
// incremental reader): every query names it, so once retired it answers nothing. It neither
// loads nor names another generation; memory views are the module's, read when used.
const litrynReaderGeneration = (module, generation) => {
    const bound = new Map();
    return new Proxy(module, {
        get(target, name) {
            if (typeof name !== 'string' || !name.startsWith('_litryn_')) return target[name];
            if (
                name === '_litryn_inspection_load' ||
                name === '_litryn_inspection_load_changed' ||
                name === '_litryn_inspection_same' ||
                name === '_litryn_inspection_generation' ||
                name === '_litryn_inspection_abi_version'
            )
                return undefined;
            let f = bound.get(name);
            if (!f) {
                const value = target[name];
                if (typeof value !== 'function') return value;
                f =
                    name === '_litryn_inspection_retire'
                        ? () => value.call(target, generation)
                        : (...args) => value.call(target, generation, ...args);
                bound.set(name, f);
            }
            return f;
        },
    });
};
// Geometry adapter only. Contributor/ambiguity/coverage decisions are C queries.
window.litrynNativeGeometry = async (data, pane, unhex, lifetime) => {
    const host =
        document.documentElement.dataset.litrynEditor === 'true' && window.parent !== window
            ? window.parent.litrynEditorFrame
            : null;
    let engine;
    if (host) {
        engine = await host.createInspectionEngine();
    } else {
        const { default: create } = await import(new URL('../../../inspection.mjs', location.href));
        if (lifetime.retired) return null;
        engine = await create({
            locateFile: (name) => {
                if (name !== 'litryn_inspection.wasm') throw Error('Unexpected engine asset');
                return new URL('../../../inspection.wasm', location.href).href;
            },
        });
    }
    performance.mark('litryn-geometry-wasm');
    if (lifetime.retired) return null;
    const module = engine;
    try {
        if (
            engine._litryn_inspection_abi_version() !== 14 ||
            typeof engine._litryn_edit_pointer !== 'function' ||
            typeof engine._litryn_edit_frame_pointer !== 'function'
        )
            throw Error('Inspection engine version mismatch');
        const decoded = data.native.packetUnits
            ? window.litrynDecodedPages(data.native)
            : (() => {
                  const packet = window.litrynDecodePacket(data.native);
                  return { pages: [packet], size: packet.length };
              })();
        performance.mark('litryn-geometry-bytes');
        // Copies units into the module and loads them: every page, or (with a base generation of
        // this module) the bindings, components and only the pages whose units changed.
        const load = (units, reused) => {
            const size = units.reduce((n, unit) => n + unit.length, 0),
                pointer = engine._malloc(size),
                map = reused ? engine._malloc(reused.length * 4 || 4) : 0;
            if (!pointer || (reused && !map)) {
                if (pointer) engine._free(pointer);
                if (map) engine._free(map);
                throw Error('Inspection packet storage refused');
            }
            try {
                let at = pointer;
                for (const unit of units) {
                    engine.HEAPU8.set(unit, at);
                    at += unit.length;
                }
                if (!reused) return engine._litryn_inspection_load(pointer, size);
                new Uint32Array(engine.HEAPU8.buffer, map, reused.length).set(reused);
                return engine._litryn_inspection_load_changed(
                    base.generation,
                    pointer,
                    size,
                    map,
                    reused.length,
                );
            } finally {
                engine._free(pointer);
                if (map) engine._free(map);
            }
        };
        // The units are the packet's: bindings, components (empty without any), then per page its
        // head unit and a unit per line.
        const layout = data.native.packetUnits ? litrynPacketPages(decoded.pages) : null,
            keys = layout
                ? layout.flatMap((page) =>
                      data.native.packetUnits
                          .slice(page.head + 1, page.head + 1 + page.lines)
                          .map((unit) => unit.key),
                  )
                : undefined,
            base = window.litrynReaderBase,
            incremental = keys && base && base.module === module;
        let status = 1,
            changed = false;
        if (incremental) {
            // A line whose unit has a digest the base had is that line of the base: the reader
            // moves its records to the new head's place. Every head unit is loaded.
            const seen = new Map();
            base.keys.forEach((key, i) => seen.has(key) || seen.set(key, i));
            const reused = keys.map((key, i) =>
                base.keys[i] === key ? i : (seen.get(key) ?? 0xffffffff),
            );
            const units = [decoded.pages[0], decoded.pages[1]];
            let line = 0;
            for (const page of layout) {
                units.push(decoded.pages[page.head]);
                for (let k = 0; k < page.lines; k++, line++)
                    if (reused[line] === 0xffffffff) units.push(decoded.pages[page.head + 1 + k]);
            }
            status = load(units, reused);
            changed = !status;
        }
        // Without a usable base, or when it refused: the complete packet.
        if (status) status = load(decoded.pages, null);
        performance.mark('litryn-geometry-owner');
        if (status) throw Error(`Native inspection import refused (${status})`);
        const generation = module._litryn_inspection_generation();
        if (changed && host?.readerVerify) {
            // Verify: a complete import beside it must hold the very same records.
            if (load(decoded.pages, null)) throw Error('Native inspection verify import refused');
            const complete = module._litryn_inspection_generation(),
                same = module._litryn_inspection_same(generation, complete);
            module._litryn_inspection_retire(complete);
            if (!same) {
                module._litryn_inspection_retire(generation);
                throw Error('Native inspection changed pages differ from the complete packet');
            }
        }
        window.litrynReaderBase = keys ? { module, generation, keys } : null;
        engine = litrynReaderGeneration(module, generation);
        // The validated native owner is independent. Keep the immutable snapshot DOM
        // for inspection, but release the parsed object's duplicate transport string.
        data.native.packet = null;
        const expected = [
            data.publication,
            data.native.resources,
            data.evaluation,
            data.sourceId,
            data.revision,
            data.sourceLength,
        ];
        if (
            expected.some(
                (id, i) =>
                    BigInt.asUintN(64, engine._litryn_inspection_identity_field(i)) !== BigInt(id),
            )
        ) {
            engine._litryn_inspection_retire();
            throw Error('Native inspection association mismatch');
        }
        if (engine._litryn_inspection_count_field(5) !== (data.native.edits?.length || 0))
            throw Error('Edit target count mismatch');
        if (engine._litryn_inspection_count_field(3) !== data.components.length)
            throw Error('Native component count mismatch');
        for (let i = 0; i < data.components.length; ++i) {
            if (
                engine._litryn_inspection_component_field(i, 0) >>> 0 !==
                    (data.components[i][1] ?? 4294967295) ||
                engine._litryn_inspection_component_field(i, 1) !== data.components[i][3]
            )
                throw Error('Native component topology mismatch');
        }
        let active = true,
            queries = 0,
            visits = 0,
            navigationQueries = 0,
            horizontalVisits = 0,
            verticalVisits = 0;
        const pages = [...pane.querySelectorAll('section[data-page]')].map((section, i) => {
            if (
                section.dataset.page !== String(i) ||
                section.dataset.publication !== data.publication ||
                section.dataset.resource !== data.native.resources
            )
                throw Error('Native paint association mismatch');
            const pageBox = (n) => engine._litryn_inspection_page_box_field(i, n);
            if (
                pageBox(0) !== BigInt(section.dataset.measure) ||
                pageBox(1) !== BigInt(section.dataset.extent)
            )
                throw Error('Native page rectangle association mismatch');
            const svg = section.querySelector('svg.page');
            if (!svg) throw Error('Missing native page');
            // Allocate host space for actual native overflow. This viewport change
            // leaves glyph origins and page/line membership untouched.
            const field = (n) => engine._litryn_inspection_page_field(i, n);
            const min = (a, b) => (a < b ? a : b),
                max = (a, b) => (a > b ? a : b);
            const left = min(0n, field(0)),
                top = min(0n, field(1));
            const right = max(pageBox(0), field(2)),
                bottom = max(pageBox(1), field(3));
            const display = (n) => {
                const x = Number(n) / 4294967296;
                if (!Number.isFinite(x) || Math.abs(x) > 1000000)
                    throw Error('Page overflow display limit');
                return x;
            };
            svg.setAttribute(
                'viewBox',
                [left, top, right - left, bottom - top].map(display).join(' '),
            );
            svg.setAttribute('width', String(display(right - left) * 96));
            svg.setAttribute('height', String(display(bottom - top) * 96));
            const overlay = document.createElementNS('http://www.w3.org/2000/svg', 'g');
            overlay.setAttribute('pointer-events', 'none');
            svg.append(overlay);
            const editOverlay = document.createElementNS('http://www.w3.org/2000/svg', 'g');
            editOverlay.setAttribute('pointer-events', 'none');
            svg.append(editOverlay);
            return { section, svg, overlay, editOverlay };
        });
        if (pages.length !== engine._litryn_inspection_count_field(0))
            throw Error('Native page count mismatch');
        performance.mark('litryn-geometry-pages');
        const pageIndex = new WeakMap(pages.map((p, i) => [p.svg, i]));
        // Private presentation adoption: all geometry still belongs to this fresh
        // validated reader. The shell proves exact paint identity, then may attach
        // its existing SVG nodes to these fresh page records. No stop is reused.
        const prepareSvgAdoption = (replacements) => {
            if (!active || !Array.isArray(replacements) || replacements.length !== pages.length)
                throw Error('Invalid page adoption');
            const seen = new Set();
            const planned = replacements.map((replacement, i) => {
                if (!replacement) return null;
                const { svg, paint, section } = replacement;
                if (
                    svg.ownerDocument !== document ||
                    svg.namespaceURI !== 'http://www.w3.org/2000/svg' ||
                    !svg.matches('svg.page') ||
                    seen.has(svg) ||
                    paint?.parentNode !== svg ||
                    svg.parentNode !== section
                )
                    throw Error('Invalid retained native page');
                seen.add(svg);
                return {
                    svg,
                    paint,
                    section,
                    page: pages[i],
                    sectionAttributes: [...pages[i].section.attributes].map((a) => [
                        a.name,
                        a.value,
                    ]),
                    attributes: [...pages[i].svg.attributes].map((a) => [a.name, a.value]),
                };
            });
            let applied = false;
            return () => {
                if (!active || applied) throw Error('Retired page adoption');
                applied = true;
                planned.forEach((item, i) => {
                    if (!item) return;
                    const { svg, paint, section, page, attributes, sectionAttributes } = item;
                    for (const a of [...section.attributes])
                        if (!sectionAttributes.some(([name]) => name === a.name))
                            section.removeAttribute(a.name);
                    for (const [name, value] of sectionAttributes)
                        if (section.getAttribute(name) !== value) section.setAttribute(name, value);
                    page.section = section;
                    // Zoom is viewport-only state; the parent reapplies it after
                    // adoption. Keeping it here avoids invalidating equal paint.
                    for (const a of [...svg.attributes])
                        if (a.name !== 'style' && !attributes.some(([name]) => name === a.name))
                            svg.removeAttribute(a.name);
                    for (const [name, value] of attributes)
                        if (svg.getAttribute(name) !== value) svg.setAttribute(name, value);
                    for (const child of [...svg.children]) if (child !== paint) child.remove();
                    svg.append(page.overlay, page.editOverlay);
                    pageIndex.delete(page.svg);
                    pageIndex.set(svg, i);
                    page.svg = svg;
                });
            };
        };
        const componentPages = new Set(),
            editPages = new Set();
        // Where each frame paints, from the parent's graph of this revision. Native stops, lines
        // and cells are in a frame's local coordinates, so a pointer maps through the frame's
        // inverse matrix into a native query narrowed to that frame, and carets and highlights
        // draw under its matrix. The native query stays the authority for every position. A
        // singular frame is `refused`, and drawn nowhere.
        let frames = null;
        const unmapped = () =>
            frames === null && !!pane.querySelector('svg.page g[data-scope][transform]');
        const IDENTITY = [4294967296n, 0n, 0n, 4294967296n, 0n, 0n];
        const moved = (frame) => frame.matrix.some((value, i) => value !== IDENTITY[i]);
        // The page's frames are all in page coordinates only when none of them is mapped.
        const pageMapped = (page) =>
            (frames ?? []).some((frame) => frame.page === page && moved(frame));
        const toLocal = (frame, x, y) => {
            const [a, b, c, d, e, f] = frame.matrix.map((value) => Number(value) / 4294967296);
            const det = a * d - b * c;
            if (!det) return null;
            const dx = x - e,
                dy = y - f;
            return { x: (d * dx - c * dy) / det, y: (a * dy - b * dx) / det };
        };
        // Page-space distance from a point to a frame's mapped box, zero inside it.
        const reach = (frame, x, y) => {
            const local = toLocal(frame, x, y);
            if (!local) return Infinity;
            const left = Number(frame.left) / 4294967296,
                top = Number(frame.top) / 4294967296,
                right = Number(frame.right) / 4294967296,
                bottom = Number(frame.bottom) / 4294967296;
            return (
                Math.max(left - local.x, 0, local.x - right) +
                Math.max(top - local.y, 0, local.y - bottom)
            );
        };
        // The frontmost frame painting at a page point, else the nearest one on that page.
        const frameFor = (page, x, y) => {
            let best = null,
                distance = Infinity;
            for (const frame of frames ?? []) {
                if (frame.page !== page || frame.state === 'refused') continue;
                const d = reach(frame, x, y);
                if (d < distance || (d === distance && best && frame.paint > best.paint)) {
                    best = frame;
                    distance = d;
                }
            }
            return best;
        };
        // Wraps a frame's highlights and caret in its matrix. An unmapped frame needs no wrapper.
        const underFrame = (parent, frame) => {
            if (!frame || !moved(frame)) return parent;
            const group = document.createElementNS('http://www.w3.org/2000/svg', 'g');
            const [a, b, c, d, e, f] = frame.matrix.map((value) => Number(value) / 4294967296);
            group.setAttribute('transform', `matrix(${a} ${b} ${c} ${d} ${e} ${f})`);
            parent.append(group);
            return group;
        };
        const frameByIndex = (index) => (frames ?? [])[Number(index)] ?? null;
        const fragment = (staged, page) => {
            if (!pages[page]) throw Error('Invalid overlay page');
            if (!staged.has(page)) staged.set(page, document.createDocumentFragment());
            return staged.get(page);
        };
        const clear = () => {
            for (const page of componentPages) pages[page].overlay.replaceChildren();
            componentPages.clear();
        };
        const values = () => {
            const count = engine._litryn_inspection_count();
            if (count > 200000) throw Error('Inspection output exceeds host bound');
            return Array.from({ length: count }, (_, i) => engine._litryn_inspection_value(i));
        };
        const charged = () => {
            ++queries;
            visits += engine._litryn_inspection_visits();
            if (!Number.isSafeInteger(visits)) throw Error('Inspection work counter exhausted');
        };
        const select = (component) => {
            if (!active) return false;
            const raw = engine._litryn_inspection_select(component);
            charged();
            const result = raw;
            if (result) throw Error(`Native coverage refused (${result})`);
            const regions = values(),
                staged = new Map();
            for (const region of regions) {
                const field = (i) => engine._litryn_inspection_region_field(region, i);
                const page = Number(field(4));
                if (!pages[page]) throw Error('Invalid coverage page');
                const [left, top, right, bottom] = [0, 1, 2, 3].map((n) =>
                    BigInt.asIntN(64, field(n)),
                );
                const owner = frameByIndex(field(9));
                if (owner?.state === 'refused') continue;
                const rect = document.createElementNS('http://www.w3.org/2000/svg', 'rect');
                const value = (x) => {
                    const n = Number(x) / 4294967296;
                    if (!Number.isFinite(n) || Math.abs(n) > 1000000)
                        throw Error('Overlay display range refused');
                    return String(n);
                };
                rect.setAttribute('x', value(left));
                rect.setAttribute('y', value(top));
                rect.setAttribute('width', value(right - left));
                rect.setAttribute('height', value(bottom - top));
                rect.setAttribute('class', 'native-highlight');
                rect.dataset.region = String(region);
                rect.dataset.shared = String(field(8) !== 0n);
                underFrame(fragment(staged, page), owner).append(rect);
            }
            clear();
            for (const [page, content] of staged) {
                pages[page].overlay.append(content);
                componentPages.add(page);
            }
            return regions.length;
        };
        const editClear = () => {
            for (const page of editPages) pages[page].editOverlay.replaceChildren();
            editPages.clear();
        };
        const stop = (id) => {
            if (
                !active ||
                !Number.isSafeInteger(id) ||
                id < 0 ||
                id >= engine._litryn_edit_stop_count()
            )
                throw Error('Invalid native stop');
            const field = (n) => engine._litryn_edit_stop_field(id, n);
            if (BigInt.asUintN(64, field(0)) === 18446744073709551615n)
                throw Error('Unavailable native stop');
            return {
                id,
                target: Number(field(0)),
                page: Number(field(1)),
                line: Number(field(2)),
                cluster: Number(field(3)),
                x: BigInt.asIntN(64, field(4)),
                top: BigInt.asIntN(64, field(5)),
                bottom: BigInt.asIntN(64, field(6)),
                logical: field(7),
                after: field(8) !== 0n,
                frame: field(9),
                // Where its caret stands: (x, top) to (x, bottom), turned with its glyph on a
                // turned line (text on a path, a turned table cell).
                ends: [10, 11, 12, 13].map((n) => BigInt.asIntN(64, field(n))),
            };
        };
        // Explicit creation focus uses an already validated story target interval.
        // The reader, never the UI rectangle, supplies the editable stop.
        const firstEditable = (first, count, accept = null) => {
            if (
                !active ||
                !Number.isSafeInteger(first) ||
                !Number.isSafeInteger(count) ||
                first < 0 ||
                count < 1 ||
                !Number.isSafeInteger(first + count)
            )
                return null;
            let found = null;
            for (let id = 0; id < engine._litryn_edit_stop_count(); id++) {
                if (
                    BigInt.asUintN(64, engine._litryn_edit_stop_field(id, 0)) ===
                    18446744073709551615n
                )
                    continue;
                const s = stop(id);
                if (
                    s.target >= first &&
                    s.target < first + count &&
                    (!accept || accept(s)) &&
                    (!found ||
                        s.target < found.target ||
                        (s.target === found.target && s.logical < found.logical))
                )
                    found = s;
            }
            return found?.id ?? null;
        };
        // The first editable stop in page order: reading order starts on the first page with text.
        const firstInPageOrder = () => {
            if (!active) return null;
            let found = null;
            for (let id = 0; id < engine._litryn_edit_stop_count(); id++) {
                if (
                    BigInt.asUintN(64, engine._litryn_edit_stop_field(id, 0)) ===
                    18446744073709551615n
                )
                    continue;
                const s = stop(id);
                if (
                    !found ||
                    s.page < found.page ||
                    (s.page === found.page &&
                        (s.target < found.target ||
                            (s.target === found.target && s.logical < found.logical)))
                )
                    found = s;
            }
            return found?.id ?? null;
        };
        const frameOfStop = (s) => frameByIndex(s.frame);
        const value = (n) => {
            const x = Number(n) / 4294967296;
            if (!Number.isFinite(x) || Math.abs(x) > 1000000) throw Error('Edit overlay range');
            return String(x);
        };
        // A turned cell's highlight: its four corners as native placement turned them.
        const quad = (parent, corners) => {
            const el = document.createElementNS('http://www.w3.org/2000/svg', 'polygon');
            const points = [];
            for (let k = 0; k < 4; k++)
                points.push(`${value(corners[2 * k])},${value(corners[2 * k + 1])}`);
            el.setAttribute('points', points.join(' '));
            el.setAttribute('fill', '#3388dd');
            el.setAttribute('fill-opacity', '0.3');
            el.dataset.nativeEdit = 'range';
            parent.append(el);
        };
        const rect = (parent, left, top, right, bottom, caret = false) => {
            const el = document.createElementNS(
                'http://www.w3.org/2000/svg',
                caret ? 'line' : 'rect',
            );
            if (caret) {
                // From (left, top) to (right, bottom): the caret's two ends.
                el.setAttribute('x1', value(left));
                el.setAttribute('x2', value(right));
                el.setAttribute('y1', value(top));
                el.setAttribute('y2', value(bottom));
                el.setAttribute('stroke', '#135dce');
                el.setAttribute('stroke-width', '1.5');
                el.setAttribute('vector-effect', 'non-scaling-stroke');
            } else {
                el.setAttribute('x', value(left));
                el.setAttribute('y', value(top));
                el.setAttribute('width', value(right - left));
                el.setAttribute('height', value(bottom - top));
                el.setAttribute('fill', '#3388dd');
                el.setAttribute('fill-opacity', '0.3');
            }
            el.dataset.nativeEdit = caret ? 'caret' : 'range';
            parent.append(el);
        };
        const editRange = (anchor, focus, paint = true) => {
            if (!active) throw Error('Retired geometry');
            const a = stop(anchor),
                f = stop(focus);
            const r = engine._litryn_edit_range(anchor, focus);
            charged();
            if (r) throw Error(`Native range refused (${r})`);
            const selection = {
                target: a.target,
                anchor,
                focus,
                anchorTarget: a.target,
                focusTarget: f.target,
                collapsed: a.target === f.target && a.logical === f.logical,
            };
            if (!paint) return selection;
            // A transform with no graph yet: nothing is drawn until setFrames places it.
            if (unmapped()) {
                editClear();
                return selection;
            }
            const ids = values(),
                staged = new Map();
            for (const id of ids) {
                const v = (n) => BigInt.asIntN(64, engine._litryn_edit_cell_field(id, n));
                const page = Number(v(4));
                const owner = frameByIndex(engine._litryn_edit_cell_field(id, 7));
                if (owner?.state === 'refused') throw Error('This range enters a refused frame');
                const parent = underFrame(fragment(staged, page), owner);
                if (engine._litryn_edit_cell_field(id, 8) === 1n)
                    quad(
                        parent,
                        [9, 10, 11, 12, 13, 14, 15, 16].map((n) => v(n)),
                    );
                else rect(parent, v(0), v(1), v(2), v(3));
            }
            const owner = frameOfStop(f);
            if (owner?.state === 'refused') throw Error('This position is in a refused frame');
            const [x0, y0, x1, y1] = f.ends;
            rect(underFrame(fragment(staged, f.page), owner), x0, y0, x1, y1, true);
            editClear();
            for (const [page, content] of staged) {
                pages[page].editOverlay.append(content);
                editPages.add(page);
            }
            return selection;
        };
        const adjacent = (id, next) => {
            if (!active) throw Error('Retired geometry');
            const r = engine._litryn_edit_adjacent(id, next ? 1 : 0);
            charged();
            if (r) throw Error(`Native adjacency refused (${r})`);
            return engine._litryn_edit_outcome() === 1 ? engine._litryn_edit_stop() : null;
        };
        const wordMove = (id, direction) => {
            if (!active) throw Error('Retired geometry');
            const r = engine._litryn_edit_word_move(id, direction);
            charged();
            ++navigationQueries;
            if (r) throw Error(`Native word move refused (${r})`);
            return engine._litryn_edit_outcome() === 1 ? engine._litryn_edit_stop() : null;
        };
        // Home (end false) and End (end true): the first or last caret position of the stop's
        // native line, by the movement index's line records.
        const lineEdge = (id, end) => {
            if (!active) throw Error('Retired geometry');
            const r = engine._litryn_edit_line_edge(id, end ? 1 : 0);
            charged();
            ++navigationQueries;
            if (r) throw Error(`Native line edge refused (${r})`);
            return engine._litryn_edit_outcome() === 1 ? engine._litryn_edit_stop() : null;
        };
        const move = (id, direction, preferredX) => {
            if (!active) throw Error('Retired geometry');
            if (typeof preferredX !== 'bigint' || BigInt.asIntN(64, preferredX) !== preferredX)
                throw Error('Invalid preferred x');
            const r = engine._litryn_edit_move(id, direction, preferredX);
            charged();
            ++navigationQueries;
            if (direction < 2) horizontalVisits += engine._litryn_inspection_visits();
            else verticalVisits += engine._litryn_inspection_visits();
            if (r) throw Error(`Native navigation refused (${r})`);
            return engine._litryn_edit_outcome() === 1 ? engine._litryn_edit_stop() : null;
        };
        const point = (event) => {
            if (!active) return null;
            const svg = event.target.closest?.('svg.page'),
                page = svg ? pageIndex.get(svg) : undefined;
            if (page === undefined) return { ids: [], ordinary: false };
            let ancestor = svg,
                depth = 0;
            while (ancestor) {
                if (++depth > 128) throw Error('Page transform ancestry limit');
                const style = getComputedStyle(ancestor);
                if (
                    style.perspective !== 'none' ||
                    (style.transform !== 'none' && !new DOMMatrixReadOnly(style.transform).is2D)
                )
                    throw Error('Unsupported 3D page transform');
                ancestor = ancestor.parentElement;
            }
            const matrix = svg.getScreenCTM();
            // SVGMatrix implementations expose only the six 2D coefficients, while
            // DOMMatrix additionally exposes is2D. Admit both actual API shapes.
            if (
                !matrix ||
                matrix.is2D === false ||
                ![matrix.a, matrix.b, matrix.c, matrix.d, matrix.e, matrix.f].every(Number.isFinite)
            )
                throw Error('Unsupported page transform');
            const inverse = new DOMMatrix([
                matrix.a,
                matrix.b,
                matrix.c,
                matrix.d,
                matrix.e,
                matrix.f,
            ]).inverse();
            if (
                ![inverse.a, inverse.b, inverse.c, inverse.d, inverse.e, inverse.f].every(
                    Number.isFinite,
                )
            )
                throw Error('Noninvertible page transform');
            const p = new DOMPoint(event.clientX, event.clientY).matrixTransform(inverse);
            // On a page with a mapped frame the query goes to one frame, in its local coordinates:
            // the frontmost painting here, else the nearest. Local boxes can overlap there without
            // being confused. A page with none keeps the page-wide query.
            const mapped = data.native.edits && pageMapped(page) ? frameFor(page, p.x, p.y) : null;
            const local = mapped ? toLocal(mapped, p.x, p.y) : null;
            const qx = local ? local.x : p.x,
                qy = local ? local.y : p.y;
            const result = !data.native.edits
                ? engine._litryn_inspection_point(page, qx, qy)
                : mapped
                  ? engine._litryn_edit_frame_pointer(mapped.index, page, qx, qy)
                  : engine._litryn_edit_pointer(page, qx, qy);
            charged();
            if (result) throw Error(`Native point query refused (${result})`);
            const ids = values();
            const count = engine._litryn_inspection_hit_field(1),
                first = engine._litryn_inspection_hit_field(0);
            const native = count
                ? `Page ${page}; line ${engine._litryn_inspection_region_field(first, 5)}; cluster ${engine._litryn_inspection_region_field(first, 6)}; ${count} matching rectangular regions. ${engine._litryn_inspection_hit_field(3) ? 'Includes layout-generated material.' : ''} Coverage may be shared; rectangles are not exact ink contours or carets.`
                : 'No matching native region.';
            let caret = null;
            if (data.native.edits && engine._litryn_edit_outcome() === 1)
                caret = stop(engine._litryn_edit_stop());
            // A hit on a refused frame's regions is answered with that frame's refusal, never
            // another frame's caret.
            const owner =
                !caret && count && data.native.edits
                    ? frameByIndex(engine._litryn_inspection_region_field(first, 9))
                    : null;
            return {
                ids,
                caret,
                editState: engine._litryn_inspection_hit_field(4),
                editTarget: engine._litryn_inspection_hit_field(5),
                ordinary: engine._litryn_inspection_hit_field(2) !== 0,
                refused: owner?.state === 'refused' ? owner.id : null,
                native,
            };
        };
        return Object.freeze({
            pageCount: pages.length,
            prepareSvgAdoption,
            clear,
            select,
            point,
            editClear,
            editRange,
            adjacent,
            move,
            lineEdge,
            wordMove,
            stop,
            firstEditable,
            firstInPageOrder,
            frameOfStop,
            setFrames: (list) => {
                frames = list;
            },
            retire: (keepEditPaint = false) => {
                if (active) {
                    clear();
                    if (!keepEditPaint) editClear();
                    active = false;
                    engine._litryn_inspection_retire();
                    engine = null;
                }
            },
            storage: () => ({
                active,
                importedRegions: engine ? engine._litryn_inspection_count_field(4) : 0,
                packetBytes: data.native.packetLength,
                wasmHeapBytes: engine?.HEAPU8.byteLength || 0,
            }),
            observe: () => ({
                queries,
                visits,
                navigationQueries,
                horizontalVisits,
                verticalVisits,
                pages: pages.length,
                regions: pages.flatMap((p) =>
                    [...p.overlay.children].map((r) => ({
                        page: Number(p.section.dataset.page),
                        region: Number(r.dataset.region),
                        shared: r.dataset.shared === 'true',
                    })),
                ),
            }),
        });
    } catch (error) {
        // A bound generation retires; a trap leaves a module no generation can trust.
        if (engine !== module) engine._litryn_inspection_retire();
        if (error instanceof WebAssembly.RuntimeError) host?.discardInspectionEngine?.(module);
        throw error;
    }
};
