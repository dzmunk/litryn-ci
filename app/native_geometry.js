'use strict';
// Places in a publication's text that outlast it (EDITOR_APP "One keyboard owner"): where a press
// made while typing lands stands, as its story, its offset there, the text it stands in and the side
// of the caret it lies on, followed from publication to publication. An edit at the caret moves
// nothing before it, and what is after it keeps its distance from the story's end; a press at the
// caret stays with it. An edit made elsewhere is told from the story's texts: with each as long as
// it was up to the one the place stands in, or from that one on, nothing on that side has changed.
window.litrynTextPlaces = (data, { stop, targetPlace }) => {
    const { edits } = data.native;
    const stories =
        data.version === 3
            ? (data.stories ?? [])
            : [{ id: null, firstTarget: 0, targetCount: edits?.length ?? 0 }];
    const extent = (story, texts = edits) => {
        const last = texts[story.firstTarget + story.targetCount - 1];
        return last[0] + last[1];
    };
    const holding = (target) =>
        stories.find((s) => target >= s.firstTarget && target < s.firstTarget + s.targetCount);
    // The selection's ends in a story, by offset and then owner: [start, end], or null elsewhere.
    const ends = (story, stops) => {
        if (!stops) return null;
        const both = stops.map(stop);
        if (both.some((s) => holding(s.target) !== story)) return null;
        return both
            .map((s) => ({
                at: Number(s.logical),
                target: s.target - story.firstTarget,
                after: s.after,
            }))
            .sort((a, b) => a.at - b.at || a.target - b.target);
    };
    const order = (a, b) => a.at - b.at || a.target - b.target;
    // The targets that hold offset `at`, where one's text ends and the next one's starts, the
    // nearest to `target` first.
    const holders = (story, { at, target }) => {
        const start = (t) => edits[story.firstTarget + t][0],
            end = (t) => start(t) + edits[story.firstTarget + t][1],
            held = [];
        let t = Math.min(Math.max(target, 0), story.targetCount - 1);
        while (t > 0 && end(t - 1) >= at) --t;
        while (t < story.targetCount && end(t) < at) ++t;
        for (; t < story.targetCount && start(t) <= at; ++t) held.push(t);
        return held.sort((a, b) => Math.abs(a - target) - Math.abs(b - target));
    };
    // Whether the text `place` stands in, and every text before it (`step` -1) or after it (1), is
    // as long as it was when the place was taken.
    const unchanged = (story, { target, was, texts }, step) => {
        const cut = step < 0 ? 0 : story.targetCount - was.targetCount;
        for (let t = target; t >= 0 && t < was.targetCount; t += step) {
            const now = edits[story.firstTarget + t + cut];
            if (t + cut < 0 || t + cut >= story.targetCount) return false;
            if (now[1] !== texts[was.firstTarget + t][1]) return false;
        }
        return true;
    };
    const described = (story, at, after, stops) => {
        const caret = ends(story, stops);
        return {
            story: story.id,
            revision: data.revision,
            at: at.at,
            target: at.target,
            after,
            was: story,
            texts: edits,
            side: !caret
                ? null
                : order(at, caret[1]) === 0
                  ? 'caret'
                  : order(at, caret[1]) > 0
                    ? 'after'
                    : order(at, caret[0]) <= 0
                      ? 'before'
                      : 'within',
        };
    };
    return Object.freeze({
        /** A target as its story and its number there: a story whose pages are pending may hold
         * none yet, so completing them numbers the targets after it apart. */
        named(target) {
            const story = holding(target);
            return { story: story.id, target: target - story.firstTarget };
        },
        /** Its number here, or null where this publication has none there. */
        numbered({ story: id, target }) {
            const story = stories.find((s) => s.id === id);
            return story && target < story.targetCount ? story.firstTarget + target : null;
        },
        /** The place of stop `id`, beside the selection `stops` ([anchor, focus], or null). */
        place(id, stops) {
            const s = stop(id),
                story = holding(s.target);
            const at = { at: Number(s.logical), target: s.target - story.firstTarget };
            return described(story, at, s.after, stops);
        },
        /** `place` here, one command later, beside the selection `stops`: null when the text it
         * stood in has gone. `anywhere`: the command may have acted elsewhere than the caret. */
        follow(place, stops, anywhere = false) {
            const story = stories.find((s) => s.id === place.story);
            if (!story?.targetCount) return null;
            const grown = extent(story) - extent(place.was, place.texts),
                cut = story.targetCount - place.was.targetCount;
            const first = { at: place.at, target: place.target },
                last = {
                    at: place.at + grown,
                    target: place.target + cut,
                };
            const side = anywhere ? null : place.side;
            const caret = ends(story, stops);
            // Only the caret moved, or pages left pending were completed: the text is the same.
            if (place.revision === data.revision)
                return described(story, first, place.after, stops);
            if (anywhere) {
                const stays = unchanged(story, place, -1),
                    moves = unchanged(story, place, 1);
                if (stays !== moves || (stays && !cut))
                    return described(story, stays ? first : last, place.after, stops);
                // Else the caret tells, but of several edits only where the last of them was.
                if (Number(data.revision) > Number(place.revision) + 1) return null;
            }
            // What stood inside a range the command replaced has gone.
            if (side === 'within') return null;
            let at = side === 'after' ? last : first;
            if (side === 'caret' && caret && (grown || cut))
                return described(story, caret[1], caret[1].after, stops);
            if (grown) {
                if (!caret || side === 'caret') return null;
                const kept = first.at <= caret[0].at,
                    moved = last.at >= caret[1].at;
                if (side === 'before' ? !kept : side === 'after' ? !moved : kept === moved)
                    return null;
                if (!side) at = kept ? first : last;
            }
            // Its text may be cut in parts, or joined to the text beside it. Formats change none:
            // the place stands where there is text on its side still, or none, as its own had none.
            const held = holders(story, at),
                empty = !place.texts[place.was.firstTarget + place.target][1];
            const sided = (t) => {
                const [start, length] = edits[story.firstTarget + t];
                if (empty) return !length;
                return place.after ? start < at.at : at.at < start + length;
            };
            const target = (anywhere && !grown ? held.find(sided) : undefined) ?? held[0];
            if (target === undefined) return null;
            return described(story, { at: at.at, target }, place.after, stops);
        },
        /** The stop at `place`, or null: in its own target, else in one beside it. */
        stopAt(place) {
            const story = stories.find((s) => s.id === place.story);
            if (!story?.targetCount) return null;
            for (const target of holders(story, place)) {
                const id = targetPlace(story.firstTarget + target, place.at, place.after);
                if (id !== null) return id;
            }
            return null;
        },
    });
};
// One generation of a reader whose module may serve other publications too (OUTPUT, loads of
// changed runs): every query names it, so once retired it answers nothing. It neither loads nor
// names another generation; memory views are the module's, read when used.
const litrynReaderGeneration = (module, generation) => {
    const bound = new Map();
    return new Proxy(module, {
        get(target, name) {
            if (typeof name !== 'string' || !name.startsWith('_litryn_')) return target[name];
            if (
                name === '_litryn_inspection_load' ||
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
        // The reader's interface version is written in from app/inspection_abi.h when the
        // worker embeds this file.
        if (
            engine._litryn_inspection_abi_version() !== LITRYN_INSPECTION_ABI ||
            typeof engine._litryn_edit_pointer !== 'function'
        )
            throw Error('Inspection engine version mismatch');
        const decoded = window.litrynReaderPacket(data.native);
        performance.mark('litryn-geometry-bytes');
        // Copies units into the module and loads them: the whole packet's, or (with a base
        // generation of this module) all but those of the runs it has, which `taken` names.
        const load = (units, taken) => {
            const size = units.reduce((n, unit) => n + unit.length, 0),
                pointer = engine._malloc(size),
                map = taken ? engine._malloc(taken.length * 4 || 4) : 0;
            if (!pointer || (taken && !map)) {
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
                if (!taken) return engine._litryn_inspection_load(pointer, size, 0, 0, 0);
                new Uint32Array(engine.HEAPU8.buffer, map, taken.length).set(taken);
                return engine._litryn_inspection_load(
                    pointer,
                    size,
                    base.generation,
                    map,
                    taken.length,
                );
            } finally {
                engine._free(pointer);
                if (map) engine._free(map);
            }
        };
        const layout = decoded.layout,
            base = window.litrynReaderBase;
        let status = 1,
            changed = false;
        if (layout && base && base.module === module) {
            const { units, taken } = window.litrynChangedPacket(decoded, base.layout);
            status = load(units, taken);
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
        window.litrynReaderBase = layout ? { module, generation, layout } : null;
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
        // Each component's call and occurrence are the snapshot's; its place in the tree is the
        // packet's alone: [call, parent, outermost, end, occurrence], outermost its root's.
        if (engine._litryn_inspection_count_field(3) !== data.components.length)
            throw Error('Native component count mismatch');
        for (let i = 0; i < data.components.length; ++i) {
            const [call, occurrence] = data.components[i],
                up = engine._litryn_inspection_component_field(i, 0) >>> 0,
                parent = up === 4294967295 ? null : up;
            if (parent !== null && parent >= i) throw Error('Native component tree mismatch');
            data.components[i] = [
                call,
                parent,
                parent === null ? i : data.components[parent][2],
                engine._litryn_inspection_component_field(i, 1),
                occurrence,
            ];
        }
        let active = true,
            queries = 0,
            visits = 0,
            navigationQueries = 0,
            horizontalVisits = 0,
            verticalVisits = 0;
        // Each page's record: a page the installer retained (`lifetime.retained`, an unchanged
        // page of the publication shown) keeps its section, svg and overlays, checked against the
        // section tag's attributes the installer read from its unit; every other page is a fresh
        // section of the candidate, in order. Retained pages are touched only when bound.
        // A pending page (PUBLISHING "Update transport") keeps the shown publication's
        // paint, retained as it stands with the tag and viewport it was last given; it holds no hit
        // region, caret, selection, mark or match, and a point on it is answered `pending`.
        const pendingPages = lifetime?.pendingPages ?? null,
            fresh = [...pane.querySelectorAll('section[data-page]')];
        let freshUsed = 0;
        const length = lifetime?.retained?.length ?? fresh.length;
        const pages = Array.from({ length }, (_, i) => {
            const keep = lifetime?.retained?.[i] ?? null,
                section = keep ? keep.record.section : fresh[freshUsed++];
            const attribute = keep
                ? (name) => keep.attributes.get(name)
                : (name) => section?.getAttribute(name) ?? undefined;
            const pending = !!pendingPages?.[i];
            if (
                !section ||
                attribute('data-page') !== String(i) ||
                attribute('data-resource') !== data.native.resources
            )
                throw Error('Native paint association mismatch');
            const pageBox = (n) => engine._litryn_inspection_page_box_field(i, n);
            const svg = keep ? keep.record.svg : section.querySelector('svg.page');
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
            const viewport = [
                ['viewBox', [left, top, right - left, bottom - top].map(display).join(' ')],
                ['width', String(display(right - left) * 96)],
                ['height', String(display(bottom - top) * 96)],
            ];
            if (keep) {
                const { overlay, findOverlay, problemOverlay, editOverlay } = keep.record;
                return {
                    section,
                    svg,
                    overlay,
                    findOverlay,
                    problemOverlay,
                    editOverlay,
                    // What the section and svg were last given, the shown reader's record of it.
                    attributes: keep.record.attributes,
                    viewport: keep.record.viewport,
                    pending,
                    unbound: {
                        attributes: keep.attributes,
                        viewport: pending ? keep.record.viewport : viewport,
                        release: keep.record.release,
                    },
                };
            }
            for (const [name, value] of viewport) svg.setAttribute(name, value);
            const overlay = document.createElementNS('http://www.w3.org/2000/svg', 'g');
            overlay.setAttribute('pointer-events', 'none');
            svg.append(overlay);
            // Find's matches, under the selection and its caret.
            const findOverlay = document.createElementNS('http://www.w3.org/2000/svg', 'g');
            findOverlay.setAttribute('pointer-events', 'none');
            svg.append(findOverlay);
            const problemOverlay = document.createElementNS('http://www.w3.org/2000/svg', 'g');
            problemOverlay.setAttribute('pointer-events', 'none');
            problemOverlay.dataset.problems = '';
            svg.append(problemOverlay);
            const editOverlay = document.createElementNS('http://www.w3.org/2000/svg', 'g');
            editOverlay.setAttribute('pointer-events', 'none');
            svg.append(editOverlay);
            // A fresh section's attributes are the parser's: unknown as a map until bound kept.
            return {
                section,
                svg,
                overlay,
                findOverlay,
                problemOverlay,
                editOverlay,
                attributes: null,
                viewport,
                pending,
            };
        });
        if (freshUsed !== fresh.length || pages.length !== engine._litryn_inspection_count_field(0))
            throw Error('Native page count mismatch');
        performance.mark('litryn-geometry-pages');
        const pageIndex = new WeakMap(pages.map((p, i) => [p.svg, i]));
        // Until bound, a retained page's section, svg and overlays are the shown publication's: this
        // reader draws on none of them, and retiring unbound leaves them as they are. Binding, in the
        // task that adopts this reader, takes them from the shown reader, empties its overlays and
        // writes the section's attributes and the svg's viewport where they differ from what they
        // were last given: a page whose tag is the one it was bound with (the same attributes) and
        // whose viewport is the same reads and writes neither.
        let bound = !lifetime?.retained,
            released = null;
        const bindRetained = () => {
            if (!active || bound) throw Error('Retired page adoption');
            bound = true;
            // Each unbound page now owns its handoff. The records contain
            // release callbacks into the old reader. Keeping their array
            // would link every reader to all its predecessors.
            lifetime.retained = null;
            for (const page of pages) {
                if (!page.unbound) continue;
                const { section, svg } = page,
                    { attributes, viewport } = page.unbound;
                page.unbound.release();
                page.unbound = null;
                // What the shown reader drew (a caret it kept, its marks) goes, as with new pages.
                for (const group of [
                    page.overlay,
                    page.findOverlay,
                    page.problemOverlay,
                    page.editOverlay,
                ])
                    if (group.firstChild) group.replaceChildren();
                if (attributes !== page.attributes) {
                    for (const a of [...section.attributes])
                        if (!attributes.has(a.name)) section.removeAttribute(a.name);
                    for (const [name, value] of attributes)
                        if (section.getAttribute(name) !== value) section.setAttribute(name, value);
                    page.attributes = attributes;
                }
                viewport.forEach(([name, value], k) => {
                    if (page.viewport?.[k]?.[1] !== value) svg.setAttribute(name, value);
                });
                page.viewport = viewport;
            }
        };
        const componentPages = new Set(),
            problemPages = new Set(),
            editPages = new Set(),
            findPages = new Set();
        // Where each frame paints, from the parent's graph of this revision. Native stops, lines
        // and cells are in a frame's local coordinates, so a pointer maps through the frame's
        // inverse matrix into a native query narrowed to that frame, and carets and highlights
        // draw under its matrix. The native query stays the authority for every position. A
        // singular frame is `refused`, and drawn nowhere.
        let frames = null,
            transformedPaint = null;
        // A figure or anchored object places its artwork inside a frame. Its
        // transform cannot move the frame. An enclosing group still counts.
        // Check the page SVGs once: a held page belongs to the shown pane.
        const unmapped = () =>
            frames === null &&
            (transformedPaint === null
                ? (transformedPaint = pages.some(
                      (page) =>
                          !!page.svg.querySelector(
                              'g[data-scope][transform]:not([data-figure],[data-object])',
                          ),
                  ))
                : transformedPaint);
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
        // The frontmost frame painting at a page point, else the nearest one on that page; with a
        // stop `within`, among those its story is set in.
        const frameFor = (page, x, y, within) => {
            const target = within === null ? null : stop(within).target;
            const holds = (f) =>
                target === null ||
                (target >= f.firstTarget && target < f.firstTarget + f.targetCount);
            let best = null,
                distance = Infinity;
            for (const frame of frames ?? []) {
                if (frame.page !== page || frame.state === 'refused' || !holds(frame)) continue;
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
            return Array.from({ length: count }, (_, i) => engine._litryn_inspection_value(i));
        };
        const charged = () => {
            ++queries;
            visits += engine._litryn_inspection_visits();
            if (!Number.isSafeInteger(visits)) throw Error('Inspection work counter exhausted');
        };
        // A component's coverage as rectangles of `className`, staged per page, unless `held`
        // (given its boxes, page-relative in its frame's coordinates) holds it back.
        const coverage = (component, className, staged, held = null) => {
            const raw = engine._litryn_inspection_select(component);
            charged();
            if (raw) throw Error(`Native coverage refused (${raw})`);
            const regions = values();
            if (
                held?.(
                    component,
                    regions.map((region) => {
                        const field = (i) => engine._litryn_inspection_region_field(region, i);
                        const [left, top, right, bottom] = [0, 1, 2, 3].map((n) =>
                            BigInt.asIntN(64, field(n)),
                        );
                        return { page: Number(field(4)), left, top, right, bottom };
                    }),
                )
            )
                return 0;
            for (const region of regions) {
                const field = (i) => engine._litryn_inspection_region_field(region, i);
                const page = Number(field(4));
                if (!pages[page]) throw Error('Invalid coverage page');
                if (pages[page].pending) continue;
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
                rect.setAttribute('class', className);
                rect.dataset.region = String(region);
                rect.dataset.shared = String(field(8) !== 0n);
                underFrame(fragment(staged, page), owner).append(rect);
            }
            return regions.length;
        };
        const select = (component) => {
            if (!active) return false;
            const staged = new Map(),
                count = coverage(component, 'native-highlight', staged);
            clear();
            for (const [page, content] of staged) {
                pages[page].overlay.append(content);
                componentPages.add(page);
            }
            return count;
        };
        // The marks of problems no text stands in for, as drawn, each with its source range.
        let boxMarks = [];
        // The problem marks (LANGUAGE "Problems and their stand-ins"): each listed component's
        // coverage, boxed in the problem colour on its own layer, never in output, except those
        // `held` holds back. Each mark keeps its component. Then each of `boxes`, a problem's box
        // (a left-out object's, a paragraph's set without what it could not take) in its frame's
        // coordinates or its page's, boxed alike, a point as a small square. Replaces the marks
        // drawn before.
        const marks = (components, held = null, boxes = []) => {
            if (!active) return 0;
            const staged = new Map();
            boxMarks = [];
            for (const mark of boxes) {
                const [left, top, right, bottom] = mark.box,
                    point = right <= left || bottom <= top,
                    half = 0.04;
                if (
                    !pages[mark.page] ||
                    pages[mark.page].pending ||
                    !mark.box.every((n) => Number.isFinite(n) && Math.abs(n) <= 1000000)
                )
                    continue;
                const owner = mark.frame === null ? null : frameByIndex(mark.frame);
                if (mark.frame !== null && !owner) continue;
                const rect = document.createElementNS('http://www.w3.org/2000/svg', 'rect');
                rect.setAttribute('x', String(point ? left - half : left));
                rect.setAttribute('y', String(point ? top - half : top));
                rect.setAttribute('width', String(point ? 2 * half : right - left));
                rect.setAttribute('height', String(point ? 2 * half : bottom - top));
                rect.setAttribute('class', 'native-problem');
                rect.dataset.problemBox = '';
                underFrame(fragment(staged, mark.page), owner).append(rect);
                boxMarks.push({ rect, invocation: mark.invocation });
            }
            let count = boxMarks.length;
            for (const component of components) {
                const before = new Map([...staged].map(([page, f]) => [page, f.childNodes.length]));
                count += coverage(component, 'native-problem', staged, held);
                for (const [page, f] of staged)
                    for (const node of [...f.childNodes].slice(before.get(page) ?? 0))
                        for (const rect of node.tagName === 'rect'
                            ? [node]
                            : node.querySelectorAll('rect'))
                            rect.dataset.component = String(component);
            }
            for (const page of problemPages)
                if (!staged.has(page)) pages[page].problemOverlay.replaceChildren();
            problemPages.clear();
            for (const [page, marks] of staged) {
                pages[page].problemOverlay.replaceChildren(marks);
                problemPages.add(page);
            }
            return count;
        };
        // The source range of the box mark under client point (x, y), else null.
        const boxAt = (x, y) => {
            for (const { rect, invocation } of boxMarks) {
                const r = rect.getBoundingClientRect();
                if (rect.isConnected && x >= r.left && x <= r.right && y >= r.top && y <= r.bottom)
                    return invocation;
            }
            return null;
        };
        const stillPending = 'This page is still being laid out: it takes a caret once it is.';
        const editClear = () => {
            for (const page of editPages) pages[page].editOverlay.replaceChildren();
            editPages.clear();
            window.litrynCaret?.place(null);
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
                // Its text: a flow's, a frame's or one note's.
                group: field(14),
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
                    !pages[s.page]?.pending &&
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
                if (pages[s.page]?.pending) continue;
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
        // `caret`: true for the caret's line, 'anchor' for a range's other end, as a line too.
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
                // The caret's geometry; the caret layer (native_caret.js) paints it.
                el.setAttribute('stroke', 'transparent');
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
            el.dataset.nativeEdit = caret === 'anchor' ? 'anchor' : caret ? 'caret' : 'range';
            parent.append(el);
        };
        const editRange = (anchor, focus, paint = true) => {
            if (!active) throw Error('Retired geometry');
            const a = stop(anchor);
            if (pages[a.page]?.pending || pages[stop(focus).page]?.pending)
                throw Error(stillPending);
            // A selection stays in its anchor's text, whose place nearest to a focus in another it
            // takes.
            const r = engine._litryn_edit_range(anchor, focus);
            charged();
            if (r) throw Error(`Native range refused (${r})`);
            focus = engine._litryn_edit_stop();
            const f = stop(focus);
            if (pages[f.page]?.pending) throw Error(stillPending);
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
            // The cells of one line in one frame paint as the rectangles they cover, those that
            // touch or overlap as one whatever their order in the text (a line mixing directions
            // sets text apart on the page): a selection paints its lines' runs, not each character,
            // and a gap between its cells stays a gap.
            const lines = new Map();
            for (const id of ids) {
                const v = (n) => BigInt.asIntN(64, engine._litryn_edit_cell_field(id, n));
                const page = Number(v(4));
                if (pages[page]?.pending) throw Error(stillPending);
                const frame = engine._litryn_edit_cell_field(id, 7);
                const owner = frameByIndex(frame);
                if (owner?.state === 'refused') throw Error('This range enters a refused frame');
                if (engine._litryn_edit_cell_field(id, 8) === 1n) {
                    quad(
                        underFrame(fragment(staged, page), owner),
                        [9, 10, 11, 12, 13, 14, 15, 16].map((n) => v(n)),
                    );
                    continue;
                }
                const top = v(1),
                    bottom = v(3);
                const key = `${page} ${frame} ${top} ${bottom}`;
                if (!lines.has(key)) lines.set(key, { page, owner, top, bottom, cells: [] });
                lines.get(key).cells.push([v(0), v(2)]);
            }
            for (const { page, owner, top, bottom, cells } of lines.values()) {
                cells.sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0));
                const parent = underFrame(fragment(staged, page), owner);
                let [left, right] = cells[0];
                for (const [from, to] of cells) {
                    if (from > right) {
                        rect(parent, left, top, right, bottom);
                        left = from;
                    }
                    if (to > right) right = to;
                }
                rect(parent, left, top, right, bottom);
            }
            const owner = frameOfStop(f);
            if (owner?.state === 'refused') throw Error('This position is in a refused frame');
            const [x0, y0, x1, y1] = f.ends;
            rect(underFrame(fragment(staged, f.page), owner), x0, y0, x1, y1, true);
            // A range's other end, where a finger's handle stands (EDITOR_APP "Touch selection").
            if (!selection.collapsed) {
                const [ax0, ay0, ax1, ay1] = a.ends;
                rect(
                    underFrame(fragment(staged, a.page), frameOfStop(a)),
                    ax0,
                    ay0,
                    ax1,
                    ay1,
                    'anchor',
                );
            }
            editClear();
            for (const [page, content] of staged) {
                // Selected text in a calm highlight that suits the page's paper.
                const [fill, opacity] = window.litrynCaret?.selection(pages[page].svg) ?? [
                    '#2a5fcc',
                    '0.2',
                ];
                for (const range of content.querySelectorAll('[data-native-edit=range]')) {
                    range.setAttribute('fill', fill);
                    range.setAttribute('fill-opacity', opacity);
                }
                pages[page].editOverlay.append(content);
                editPages.add(page);
            }
            window.litrynCaret?.place(
                pages[f.page]?.editOverlay.querySelector('[data-native-edit=caret]') ?? null,
                !selection.collapsed,
            );
            return selection;
        };
        const findClear = () => {
            for (const page of findPages) pages[page].findOverlay.replaceChildren();
            findPages.clear();
        };
        // The drop caret (EDITOR_APP "Objects in text"): where a dragged object in text would go,
        // drawn at stop `id` beside the caret, which it leaves as it is; null takes it away.
        let dropLine = null;
        const drop = (id) => {
            dropLine?.remove();
            dropLine = null;
            if (id === null || !active) return;
            const s = stop(id);
            if (pages[s.page]?.pending) return;
            const owner = frameOfStop(s);
            if (owner?.state === 'refused') return;
            const staged = new Map();
            const [x0, y0, x1, y1] = s.ends;
            const parent = underFrame(fragment(staged, s.page), owner);
            const line = document.createElementNS('http://www.w3.org/2000/svg', 'line');
            line.setAttribute('x1', value(x0));
            line.setAttribute('x2', value(x1));
            line.setAttribute('y1', value(y0));
            line.setAttribute('y2', value(y1));
            line.setAttribute('stroke', '#2a5fcc');
            line.setAttribute('stroke-width', '2');
            line.setAttribute('vector-effect', 'non-scaling-stroke');
            line.setAttribute('pointer-events', 'none');
            line.dataset.nativeEdit = 'drop';
            parent.append(line);
            dropLine = parent === staged.get(s.page) ? line : parent;
            pages[s.page].findOverlay.append(staged.get(s.page));
        };
        // Find's matches, each a range of two stops, painted under the selection; a range the
        // engine refuses, or one entering a refused frame, is left unpainted. How many it painted.
        const findRanges = (ranges) => {
            if (!active) throw Error('Retired geometry');
            findClear();
            if (unmapped()) return 0;
            const staged = new Map();
            let painted = 0;
            for (const [anchor, focus] of ranges) {
                const r = engine._litryn_edit_range(anchor, focus);
                charged();
                if (r) continue;
                for (const id of values()) {
                    const v = (n) => BigInt.asIntN(64, engine._litryn_edit_cell_field(id, n));
                    const owner = frameByIndex(engine._litryn_edit_cell_field(id, 7));
                    if (owner?.state === 'refused' || pages[Number(v(4))]?.pending) continue;
                    const el = document.createElementNS('http://www.w3.org/2000/svg', 'rect');
                    el.setAttribute('x', value(v(0)));
                    el.setAttribute('y', value(v(1)));
                    el.setAttribute('width', value(v(2) - v(0)));
                    el.setAttribute('height', value(v(3) - v(1)));
                    el.setAttribute('fill', '#f2b705');
                    el.setAttribute('fill-opacity', '0.35');
                    el.dataset.nativeEdit = 'found';
                    underFrame(fragment(staged, Number(v(4))), owner).append(el);
                }
                ++painted;
            }
            for (const [page, content] of staged) {
                pages[page].findOverlay.append(content);
                findPages.add(page);
            }
            return painted;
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
        // The word (unit 0), sentence (1) or paragraph (2) holding the stop's text: its start and
        // end stops, by the native cells' word, sentence and paragraph edges; null at a stop of no
        // text or when an edge is not held.
        const unitRange = (id, unit) => {
            if (!active) throw Error('Retired geometry');
            const r = engine._litryn_edit_unit(id, unit);
            charged();
            ++navigationQueries;
            if (r) throw Error(`Native selection unit refused (${r})`);
            if (engine._litryn_edit_outcome() !== 1) return null;
            const end = engine._litryn_edit_unit_end();
            return { start: engine._litryn_edit_stop(), end };
        };
        // Ctrl+Down (forward) and Ctrl+Up: the start of the next paragraph, an empty one too, or
        // the text's end; the start of this one or the one before, null before the first.
        const paragraphStep = (id, forward) => {
            if (!active) throw Error('Retired geometry');
            const r = engine._litryn_edit_paragraph_step(id, forward ? 1 : 0);
            charged();
            ++navigationQueries;
            if (r) throw Error(`Native paragraph step refused (${r})`);
            return engine._litryn_edit_outcome() === 1 ? engine._litryn_edit_stop() : null;
        };
        // Ctrl+Home (end false) and Ctrl+End: the first or last caret position of the stop's text.
        const textEdge = (id, end) => {
            if (!active) throw Error('Retired geometry');
            const r = engine._litryn_edit_text_edge(id, end ? 1 : 0);
            charged();
            ++navigationQueries;
            if (r) throw Error(`Native text edge refused (${r})`);
            return engine._litryn_edit_outcome() === 1 ? engine._litryn_edit_stop() : null;
        };
        // The stop of a target at a logical position, on the side wanted where it has that one;
        // null where no caret stands there.
        const targetPlace = (target, logical, after) => {
            if (!active) throw Error('Retired geometry');
            const r = engine._litryn_edit_target_place(target, logical, after ? 1 : 0);
            charged();
            if (r) throw Error(`Native place refused (${r})`);
            return engine._litryn_edit_outcome() === 1 ? engine._litryn_edit_stop() : null;
        };
        const places = window.litrynTextPlaces(data, { stop: (id) => stop(id), targetPlace });
        // A stop's place, which names it in any publication of the same text: the stops are
        // numbered over the pages made exact, so pages completed since number them apart.
        const stopPlace = (id) => {
            const s = stop(id);
            return {
                ...places.named(s.target),
                page: s.page,
                logical: Number(s.logical),
                after: s.after,
            };
        };
        // The stop at `place`, or null where this publication has none there.
        const stopAt = (place) => {
            if (!active) throw Error('Retired geometry');
            const target = places.numbered(place);
            if (target === null) return null;
            const r = engine._litryn_edit_stop_find(
                target,
                place.logical,
                place.after ? 1 : 0,
                place.page,
            );
            charged();
            if (r) throw Error(`Native stop lookup refused (${r})`);
            return engine._litryn_edit_outcome() === 1 ? engine._litryn_edit_stop() : null;
        };
        // Whether a page a move from stop `from` to `to` (null: none found) passes or reaches is
        // pending: its text holds no stop yet, so the move's place is known only once it is exact.
        // A move that found none goes on to a pending page after `from`'s when `forward`, before
        // it when not, either when no direction is given.
        const passesPending = (from, to, forward) => {
            if (to === null) {
                const page = stop(from).page;
                const beyond =
                    forward === undefined
                        ? pages
                        : forward
                          ? pages.slice(page + 1)
                          : pages.slice(0, page);
                return beyond.some((p) => p.pending);
            }
            const a = stop(from).page,
                b = stop(to).page;
            return pages.slice(Math.min(a, b), Math.max(a, b) + 1).some((page) => page.pending);
        };
        // Whether stop `id` is a line's end before a pending page the text goes on to: a soft line
        // end is the next line's start, where a move right stands, and that line is not laid yet.
        const endsBeforePending = (id) =>
            id !== null &&
            stop(id).after &&
            pages.slice(stop(id).page + 1).some((page) => page.pending) &&
            lineEdge(id, true) === id &&
            passesPending(id, move(id, 1, 0n));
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
        // Where a stop's caret starts (its top end) in this window's client coordinates, through
        // its frame's transform: for measuring a move by the view's height (PageDown).
        const stopPoint = (id) => {
            const s = stop(id),
                frame = frameOfStop(s);
            let x = Number(s.ends[0]) / 4294967296,
                y = Number(s.ends[1]) / 4294967296;
            if (frame && moved(frame)) {
                const [a, b, c, d, e, f] = frame.matrix.map((v) => Number(v) / 4294967296);
                [x, y] = [a * x + c * y + e, b * x + d * y + f];
            }
            const matrix = pages[s.page]?.svg.getScreenCTM();
            if (!matrix) throw Error('Unplaced page');
            const p = new DOMPoint(x, y).matrixTransform(matrix);
            return { x: p.x, y: p.y };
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
        // What stands at a point of the window, and its caret: with a stop `within`, whose text a
        // selection is made in, that text's place nearest to the point on its page.
        const point = (event, within = null) => {
            if (!active) return null;
            const svg = event.target.closest?.('svg.page'),
                page = svg ? pageIndex.get(svg) : undefined;
            if (page === undefined) return { ids: [], ordinary: false };
            if (pages[page].pending) return { ids: [], ordinary: false, pending: page };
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
            const mapped =
                data.native.edits && pageMapped(page) ? frameFor(page, p.x, p.y, within) : null;
            const local = mapped ? toLocal(mapped, p.x, p.y) : null;
            const qx = local ? local.x : p.x,
                qy = local ? local.y : p.y;
            const result = !data.native.edits
                ? engine._litryn_inspection_point(page, qx, qy)
                : engine._litryn_edit_pointer(mapped?.index ?? -1, page, qx, qy, within ?? -1);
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
            // Whether page i is pending: its paint the shown publication's, nothing on it answered.
            pagePending: (i) => !!pages[i]?.pending,
            bindRetained,
            // A page's section, svg and overlays, for the next publication to retain, retired or
            // not; `release` hands them over when that publication binds them, and this reader
            // draws on detached groups from then on, so retiring it later clears nothing shown.
            pageRecord: (i) => {
                if (!pages[i] || pages[i].unbound) return null;
                const {
                    section,
                    svg,
                    overlay,
                    findOverlay,
                    problemOverlay,
                    editOverlay,
                    attributes,
                    viewport,
                } = pages[i];
                return {
                    section,
                    svg,
                    overlay,
                    findOverlay,
                    problemOverlay,
                    editOverlay,
                    attributes,
                    viewport,
                    release: () => {
                        if (!released) {
                            const group = () =>
                                document.createElementNS('http://www.w3.org/2000/svg', 'g');
                            released = {
                                overlay: group(),
                                findOverlay: group(),
                                problemOverlay: group(),
                                editOverlay: group(),
                            };
                        }
                        pages[i] = { ...pages[i], ...released };
                    },
                };
            },
            clear,
            select,
            marks,
            boxAt,
            point,
            editClear,
            editRange,
            findClear,
            findRanges,
            drop,
            adjacent,
            move,
            stopPoint,
            lineEdge,
            textEdge,
            places,
            // The place in the text under a press on this publication's paint, retired or not,
            // beside the caret it showed: false where that paint is exact and no text there takes
            // a caret, null where it cannot say (a page still pending, no reader).
            pressed: (event, stops) => {
                if (!engine || !data.native.edits) return null;
                const was = active;
                active = true;
                try {
                    const hit = point(event);
                    if (!hit || hit.pending !== undefined) return null;
                    return hit.caret ? places.place(hit.caret.id, stops) : false;
                } catch {
                    return null;
                } finally {
                    active = was;
                }
            },
            stopPlace,
            stopAt,
            passesPending,
            endsBeforePending,
            unitRange,
            paragraphStep,
            wordMove,
            stop,
            firstEditable,
            firstInPageOrder,
            frameOfStop,
            unmapped,
            setFrames: (list) => {
                frames = list;
            },
            // Its paint stays with `keepPaint`. Its reader stays too, for `pressed`, until `release`:
            // the next publication takes the window, or the window goes.
            retire: (keepPaint = false) => {
                if (active) {
                    clear();
                    for (const page of problemPages) pages[page].problemOverlay.replaceChildren();
                    problemPages.clear();
                    if (!keepPaint) editClear();
                    drop(null);
                    active = false;
                }
            },
            release() {
                this.retire();
                if (!bound) {
                    // A cancelled candidate must never release the shown pages.
                    lifetime.retained = null;
                    for (const page of pages) if (page.unbound) page.unbound.release = null;
                }
                engine?._litryn_inspection_retire();
                engine = null;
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
