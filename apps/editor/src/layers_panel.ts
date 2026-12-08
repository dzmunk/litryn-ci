import { $ } from './dom';
import { clearDrafts, writeChecked, writeField } from './form_draft';
import { paintOf } from './paint_values';
import {
    inchesOf,
    objectKey,
    ordinalKey,
    ordinalShape,
    rational,
    times,
    toLocal,
    treeShape,
    worldOf,
} from './edits/geometry';
import type {
    PublishingChange,
    PublishingState,
    ShadePart,
    SignedInches,
    TreeAction,
    TreeField,
    TreeValue,
} from './protocol';
import { declaredArtwork } from './protocol';
import { placeForm } from './layers_place';
import type { Events, ObjectAction } from './state/events';
import { say, shown } from './messages/say';

type Layer = PublishingState['layers'][number];
type Box = { page: number; left: number; top: number; right: number; bottom: number };

/* The Layers panel reads the graph the workspace already holds, so it adds no round trip of
 * its own: rows change when the publication does. Order, groups and names are source, through
 * the checked page-tree action. Hide, isolate and lock are this workspace's state, keyed to
 * stable identity: nothing here is saved, exported, or an input to composition. */
export function createLayersPanel(ports: {
    graph: () => PublishingState | null;
    page: () => string;
    selectObject: (id: string) => void;
    selectedObject: () => string;
    change: (change: PublishingChange) => Promise<boolean>;
    reveal: (start: number, length: number) => void;
    root: () => Document | null;
    retireEditing: (stories: Set<string>) => void;
    length: (text: string) => SignedInches;
    exact: (q: { numerator: string; denominator: string; negative?: boolean }) => string;
    // The source bytes [start, start + length) of the revision the graph describes.
    source: (start: number, length: number) => string;
    events: Events;
}) {
    const list = $('layers-list'),
        status = $('layers-status'),
        name = $<HTMLInputElement>('layers-name'),
        target = $<HTMLSelectElement>('layers-target');
    const chosen = new Set<string>();
    const hidden = new Set<string>();
    const locked = new Set<string>();
    /* Document layers hidden or locked in this workspace, by name: every page's objects on one (a
     * paginate's text has its own row, hidden by itself). */
    const hiddenLayers = new Set<string>();
    const lockedLayers = new Set<string>();
    let isolated: { page: string; keys: Set<string> } | null = null;
    let renderKey = '';
    let lifetime: AbortController | null = null;
    /* The one pointer gesture in progress: a row or a declared shape or artwork. */
    type Drop = {
        change: PublishingChange | null;
        kind: 'restack' | 'into' | 'clip' | 'mask' | 'none';
        label: string;
        // A restack's side: in front of the row (above it) or behind it.
        above?: boolean;
    };
    type Dragged =
        | { kind: 'row'; layer: Layer; key: string }
        | { kind: 'shape' | 'artwork'; id: string };
    let dragged: { source: Dragged; pointer: number; x: number; y: number; moved: boolean } | null =
        null;
    let drop: Drop | null = null;
    let lastRoot: Document | null = null;
    /* A hide or isolate was just turned off: the page still has to be cleared once. */
    let paintDirty = false;

    const nodeKey = (graph: PublishingState, node: number) => graph.nodes[node].id || `#${node}`;
    /* A row's name: its id, or what it is when it has none (a group and an image have none, a
     * graphic needs none): `Group`, `Image river.png`, `Rectangle`. */
    function nodeName(graph: PublishingState, at: number) {
        const node = graph.nodes[at];
        if (node.id) return node.id;
        if (node.kind === 'group') return 'Group';
        if (node.kind === 'image') {
            const spelled = ports.source(node.reveal.start, node.reveal.length);
            const file = /^\\image\(\s*"([^"\\]*)"/.exec(spelled)?.[1];
            return file ? `Image ${file.slice(file.lastIndexOf('/') + 1)}` : 'Image';
        }
        if (node.kind === 'graphic') {
            const row = graph.graphics.find((row) => row.node === at);
            const shape = row?.shape;
            // A drawn outline by its declared name, or a boolean by its operation.
            const outline = row?.outline ?? '';
            return shape === 'line'
                ? 'Line'
                : shape === 'ellipse'
                  ? 'Ellipse'
                  : shape === 'path'
                    ? 'Path'
                    : shape === 'shape'
                      ? ['union', 'intersect', 'subtract'].includes(outline)
                          ? outline[0].toUpperCase() + outline.slice(1)
                          : outline || 'Shape'
                      : 'Rectangle';
        }
        return node.kind;
    }
    /* A node named inside a sentence: its id, or what it is ("the group", "the rectangle"). */
    function nodePhrase(graph: PublishingState, at: number) {
        if (graph.nodes[at].id) return graph.nodes[at].id;
        const name = nodeName(graph, at);
        return 'the ' + name[0].toLowerCase() + name.slice(1);
    }
    /* `#N` keys hold only while the tree keeps its shape: after a change N may be another node. */
    let shape = '';
    let ordinals = '';
    function dropUnnamed(unnamed: (key: string) => boolean) {
        // A hide or isolate that goes still has to be cleared from the page once.
        paintDirty ||=
            [...hidden].some(unnamed) ||
            [...(isolated?.keys ?? [])].some(unnamed) ||
            (!!isolated && unnamed(isolated.page));
        for (const set of [chosen, hidden, locked])
            for (const key of [...set]) if (unnamed(key)) set.delete(key);
        if (isolated) {
            for (const key of [...isolated.keys]) if (unnamed(key)) isolated.keys.delete(key);
            if (!isolated.keys.size || unnamed(isolated.page)) isolated = null;
        }
    }
    /* An artwork painted as one of its page's decorations, not written as a use. */
    const decoration = (graph: PublishingState | null, layer: Layer) =>
        !!graph &&
        layer.kind === 'instance' &&
        layer.node !== null &&
        graph.nodes[layer.node].artwork !== undefined &&
        !graph.nodes[layer.node].use;
    /* Stable across revisions: an authored id, or the row a position leaf stands for. */
    function layerKey(graph: PublishingState, layer: Layer) {
        if (decoration(graph, layer))
            return `@decoration:${graph.owners[graph.nodes[layer.node!].artwork!].id}`;
        if (layer.kind === 'item')
            return `@item:${graph.furniture[graph.instances[layer.object!].item].id}`;
        // A flow's text on one of its pages: one row a page.
        if (layer.kind === 'region')
            return `@region:${graph.flows[graph.pages[layer.page].flow!].id}`;
        return nodeKey(graph, layer.node!);
    }
    function chain(graph: PublishingState, layer: Layer) {
        const keys = [layerKey(graph, layer)];
        for (let at = layer.node; at !== null; at = graph.nodes[at].parent) {
            if (at !== layer.node) keys.push(nodeKey(graph, at));
        }
        return keys;
    }
    function layerLabel(graph: PublishingState, layer: Layer) {
        if (layer.kind === 'item')
            return `${graph.furniture[graph.instances[layer.object!].item].id} (repeated text)`;
        if (layer.kind === 'region') return 'Body text';
        const node = graph.nodes[layer.node!];
        // A top-level row names its document layer when the document declares them; an artwork
        // painting on several has a row a layer, each naming its own.
        const part = layer.part !== null ? graph.documentLayers[layer.part]?.name : null;
        const on = part ? ` · ${part}` : node.layer ? ` · ${node.layer}` : '';
        if (decoration(graph, layer)) return `${graph.owners[node.artwork!].id} (decoration)${on}`;
        // A spread's own children over one of its pages are the spread's (`@spreadN`).
        if (node.use && graph.owners[node.artwork!].id.startsWith('@'))
            return `spread children (from the spread)${on}`;
        if (node.use) return `${graph.owners[node.artwork!].id} (use)${on}`;
        return node.id ? `${node.id} (${node.kind})${on}` : `${nodeName(graph, layer.node!)}${on}`;
    }
    /* A row is an edit subject only when it stands for an authored tree node: a decoration is the
     * page's or flow's `decorations:` entry, edited in Page → Decorations… or Source. */
    const editable = (layer: Layer) => layer.node !== null && !decoration(ports.graph(), layer);
    function pageIndex(graph: PublishingState) {
        return graph.pages.findIndex((page) => page.id === ports.page());
    }
    function rowsOf(graph: PublishingState, page: number) {
        return graph.layers.filter((layer) => layer.page === page);
    }
    /* The placed use a repeated text's row stands under, or null for the text of a use written
     * in text (LANGUAGE §3), which stands beside its line's frame, in that line. */
    function useOf(graph: PublishingState, layer: Layer): number | null {
        const rows = rowsOf(graph, layer.page);
        for (let k = rows.indexOf(layer); k-- > 0; )
            if (rows[k].depth < layer.depth)
                return rows[k].kind === 'instance' ? rows[k].node : null;
        return null;
    }
    /* The document layer a row paints on (LANGUAGE §7): an artwork's part names its own, any
     * other row its top-level node's; a repeated text its use's. Body text is its own row. */
    function rowLayer(graph: PublishingState, layer: Layer): string {
        if (layer.part !== null) return graph.documentLayers[layer.part]?.name ?? '';
        let at = layer.kind === 'item' ? useOf(graph, layer) : layer.node;
        while (at !== null && graph.nodes[at].parent !== null) at = graph.nodes[at].parent;
        return at === null ? '' : (graph.nodes[at].layer ?? '');
    }
    function isOff(graph: PublishingState, layer: Layer) {
        const keys = chain(graph, layer);
        if (keys.some((key) => hidden.has(key))) return true;
        if (hiddenLayers.size && hiddenLayers.has(rowLayer(graph, layer))) return true;
        return (
            isolated !== null &&
            isolated.page === graph.pages[layer.page].id &&
            !keys.some((key) => isolated!.keys.has(key))
        );
    }
    function isLocked(graph: PublishingState, layer: Layer) {
        if (lockedLayers.size && lockedLayers.has(rowLayer(graph, layer))) return true;
        return chain(graph, layer).some((key) => locked.has(key));
    }
    /* True for an object's id when the workspace keeps it from the canvas. */
    function blocked(id: string) {
        const graph = ports.graph();
        if (!graph) return false;
        return graph.layers.some(
            (layer) =>
                layer.node !== null &&
                nodeKey(graph, layer.node) === id &&
                (isOff(graph, layer) || isLocked(graph, layer)),
        );
    }
    /* Removing every recorded identity that no longer exists: a stale hide is simply gone. */
    function prune(graph: PublishingState) {
        const now = treeShape(graph);
        if (now !== shape) {
            dropUnnamed((key) => key.startsWith('#'));
            shape = now;
        }
        // An id-less frame's, page's or paginate's `@frameN`, `@pageN`, `@paginateN`, once an
        // id-less one is written before it.
        const numbered = ordinalShape(graph);
        if (numbered !== ordinals) {
            dropUnnamed(ordinalKey);
            ordinals = numbered;
        }
        const known = new Set<string>();
        for (const layer of graph.layers) for (const key of chain(graph, layer)) known.add(key);
        for (const set of [chosen, hidden, locked])
            for (const key of [...set]) if (!known.has(key)) set.delete(key);
        const declared = new Set((graph.documentLayers ?? []).map((layer) => layer.name));
        for (const set of [hiddenLayers, lockedLayers])
            for (const name of [...set]) if (!declared.has(name)) set.delete(name);
        if (isolated) {
            for (const key of [...isolated.keys]) if (!known.has(key)) isolated.keys.delete(key);
            if (!isolated.keys.size || !graph.pages.some((p) => p.id === isolated!.page))
                isolated = null;
        }
    }
    const decimal = (q: { numerator: string; denominator: string; negative?: boolean }) =>
        ((q.negative ? -1 : 1) * Number(q.numerator)) / Number(q.denominator);
    function boxOf(graph: PublishingState, layer: Layer): Box | null {
        const lengths =
            layer.kind === 'frame' || layer.kind === 'region'
                ? graph.frames[layer.object!].lengths
                : layer.kind === 'item' && useOf(graph, layer) !== null
                  ? graph.instances[layer.object!].lengths
                  : null; // A use in text's text: its box is the artwork's, placed by its line.
        if (!lengths) return null;
        const [x, y, w, h] = lengths.map(decimal);
        return { page: layer.page, left: x, top: y, right: x + w, bottom: y + h };
    }
    /* A row painting text keeps its page position as its identity on the page. */
    const paintsText = (layer: Layer) =>
        layer.kind === 'frame' || layer.kind === 'region' || layer.kind === 'item';
    /* Presentation only: painted elements are hidden in the installed page, and text clicks in
     * a hidden frame's box do not reach the caret. The publication itself is untouched. Glyphs
     * and rules are found through the native runs the page section carries for its frames, so
     * an overlapping frame's text is never mistaken for a hidden one's; a frame's own paint (its
     * box's fill and stroke, column rules, paragraph boxes) through the `paint:source` pairs it
     * carries beside them, a source numbering paints of that page alone. */
    const glyphsHidden = new Map<number, boolean>();
    function applyToPaint(graph: PublishingState) {
        /* The ordinary case does no work at all: this runs on every publication and selection. */
        if (!hidden.size && !hiddenLayers.size && !isolated && !paintDirty) return;
        paintDirty = hidden.size > 0 || hiddenLayers.size > 0 || isolated !== null;
        const root = ports.root();
        if (!root) return;
        const pages = [...root.querySelectorAll<SVGSVGElement>('svg.page')];
        const offText = new Map<number, Set<number>>();
        const paints = new Set<number>();
        for (const layer of graph.layers) {
            if (!isOff(graph, layer) || layer.object === null) continue;
            if (layer.kind === 'graphic' || layer.kind === 'image') paints.add(layer.source!);
            if (paintsText(layer)) {
                if (!offText.has(layer.page)) offText.set(layer.page, new Set());
                offText.get(layer.page)!.add(layer.paint);
            }
        }
        const preview = root.defaultView?.litrynPreview;
        const installation = root.defaultView?.litrynPreviewInstallation;
        const framePaint = new Set<Element>();
        pages.forEach((svg, page) => {
            const here = offText.get(page);
            const pairs =
                here && preview ? installation?.framePaints?.(preview.publication, page) : null;
            const sources = new Set(
                (pairs ?? []).filter((pair) => here!.has(pair.paint)).map((pair) => pair.source),
            );
            if (!sources.size) return;
            for (const element of svg.querySelectorAll('path[data-graphic]'))
                if (sources.has(Number(element.getAttribute('data-graphic')!.split(' ')[1])))
                    framePaint.add(element);
        });
        for (const element of root.querySelectorAll<SVGElement>(
            'path[data-graphic], svg[data-image]',
        )) {
            const data = element.getAttribute('data-graphic') ?? element.getAttribute('data-image');
            const off = paints.has(Number(data?.split(' ')[1])) || framePaint.has(element);
            if (element.style.visibility !== (off ? 'hidden' : ''))
                element.style.visibility = off ? 'hidden' : '';
        }
        pages.forEach((svg, page) => {
            const here = offText.get(page);
            const hiddenHere =
                svg.querySelector('[style*="visibility"]') !== null || !!glyphsHidden.get(page);
            if (!here && !hiddenHere) return;
            const runs = preview ? installation?.frameRuns?.(preview.publication, page) : null;
            if (!runs) return;
            const mark = (elements: Iterable<SVGElement>, count: 'glyphs' | 'rules') => {
                let at = 0;
                let left = runs[0]?.[count] ?? 0;
                for (const element of elements) {
                    while (!left && at + 1 < runs.length) left = runs[++at][count];
                    --left;
                    const off = !!here && here.has(runs[at].paint);
                    if (element.style.visibility !== (off ? 'hidden' : ''))
                        element.style.visibility = off ? 'hidden' : '';
                }
            };
            // Glyphs paint on canvas layers: hide them by their draw index in the page.
            const glyphs: number[] = [];
            let at = 0,
                left = runs[0]?.glyphs ?? 0,
                index = 0;
            const total = runs.reduce((n, run) => n + run.glyphs, 0);
            for (; index < total; index++) {
                while (!left && at + 1 < runs.length) left = runs[++at].glyphs;
                --left;
                if (here && here.has(runs[at].paint)) glyphs.push(index);
            }
            if (preview) installation?.hideGlyphs?.(preview.publication, page, glyphs);
            glyphsHidden.set(page, glyphs.length > 0);
            mark(svg.querySelectorAll<SVGPathElement>('path[data-rule]'), 'rules');
        });
        if (root !== lastRoot) {
            lastRoot = root;
            lifetime?.abort();
            lifetime = new AbortController();
            root.addEventListener(
                'pointerdown',
                (event) => {
                    const current = ports.graph();
                    if (!current || (event as PointerEvent).button !== 0) return;
                    const element = (event.target as Element | null)?.closest?.(
                        'svg.page',
                    ) as SVGSVGElement | null;
                    if (!element || (event.target as Element).closest('[data-publishing-object]'))
                        return;
                    const page = [...root.querySelectorAll('svg.page')].indexOf(element);
                    const matrix = element.getScreenCTM();
                    if (!matrix) return;
                    const point = new DOMPoint(
                        (event as PointerEvent).clientX,
                        (event as PointerEvent).clientY,
                    ).matrixTransform(matrix.inverse());
                    const under = (layer: Layer) => {
                        const box = layer.page === page ? boxOf(current, layer) : null;
                        if (!box) return false;
                        const local = toLocal(worldOf(current, layer.node), point.x, point.y);
                        return (
                            local.x >= box.left &&
                            local.x <= box.right &&
                            local.y >= box.top &&
                            local.y <= box.bottom
                        );
                    };
                    /* A visible frame overlapping a hidden one keeps its own clicks. */
                    const off = current.layers.filter(under).map((l) => isOff(current, l));
                    if (off.includes(true) && !off.includes(false)) {
                        event.stopPropagation();
                        event.preventDefault();
                    }
                },
                { capture: true, signal: lifetime.signal },
            );
        }
        /* A hidden current target is retired, never left editing out of sight. */
        const stories = new Set<string>();
        for (const layer of graph.layers) {
            if ((layer.kind === 'frame' || layer.kind === 'region') && isOff(graph, layer))
                stories.add(graph.stories[graph.frames[layer.object!].story].id);
        }
        if (stories.size) ports.retireEditing(stories);
        const object = ports.selectedObject();
        if (object && blocked(object)) ports.selectObject('');
    }
    function selectionLayers(graph: PublishingState, page: number) {
        return rowsOf(graph, page).filter((layer) => chosen.has(layerKey(graph, layer)));
    }
    function subjects(graph: PublishingState, page: number) {
        return selectionLayers(graph, page)
            .filter(editable)
            .map((layer) => nodeKey(graph, layer.node!));
    }
    /* A selection lock covers a whole operation: a locked member refuses all of it. */
    function anyLockedMember(graph: PublishingState, page: number) {
        return selectionLayers(graph, page).some((layer) => {
            if (layer.node === null) return isLocked(graph, layer);
            const end = graph.nodes[layer.node].end;
            return rowsOf(graph, page).some(
                (row) =>
                    row.node !== null &&
                    row.node >= layer.node! &&
                    row.node < end &&
                    isLocked(graph, row),
            );
        });
    }
    /* What the last action said, for the Object menu's verbs. */
    let said = '';
    function report(text: string) {
        said = text;
        if (status.textContent !== text) status.textContent = text;
    }
    async function act(
        action: TreeAction,
        ids: string[],
        extra: Partial<Extract<PublishingChange, { kind: 'page-tree' }>> = {},
    ) {
        const graph = ports.graph();
        if (!graph) return false;
        const page = pageIndex(graph);
        if (anyLockedMember(graph, page)) {
            report(say('layers.locked'));
            return false;
        }
        if (!ids.length) {
            report(say('layers.select-own'));
            return false;
        }
        report('');
        const changed = await ports.change({ kind: 'page-tree', action, ids, ...extra });
        // A restack can keep the tree's shape and still renumber it: `#N` and `@frameN` follow
        // nothing.
        if (changed && !['set', 'translate', 'rename'].includes(action))
            dropUnnamed((key) => key.startsWith('#') || ordinalKey(key));
        return changed;
    }
    function siblings(graph: PublishingState, node: number) {
        const row = graph.nodes[node];
        const owner = graph.owners[row.owner];
        const out: number[] = [];
        const first = row.parent === null ? owner.first : row.parent + 1;
        const end = row.parent === null ? owner.end : graph.nodes[row.parent].end;
        for (let at = first; at < end; at = graph.nodes[at].end) out.push(at);
        return out;
    }
    function single(graph: PublishingState, page: number) {
        const rows = selectionLayers(graph, page).filter(editable);
        return rows.length === 1 ? rows[0].node! : null;
    }
    async function step(forward: boolean) {
        const graph = ports.graph();
        if (!graph) return;
        const node = single(graph, pageIndex(graph));
        if (node === null) {
            report(say('layers.select-one'));
            return;
        }
        const row = graph.nodes[node];
        const list = siblings(graph, node);
        const at = list.indexOf(node);
        const parent = row.parent === null ? '' : nodeKey(graph, row.parent);
        if (forward) {
            if (at === list.length - 1) return;
            const after = list[at + 2];
            await act('move', [nodeKey(graph, node)], {
                target: parent,
                before: after === undefined ? '' : nodeKey(graph, after),
            });
        } else {
            if (at === 0) return;
            await act('move', [nodeKey(graph, node)], {
                target: parent,
                before: nodeKey(graph, list[at - 1]),
            });
        }
    }
    function badge(text: string, kind: string, title: string) {
        const span = document.createElement('span');
        span.className = `layer-badge layer-badge-${kind}`;
        span.dataset.test = 'layers.badge';
        span.dataset.badge = kind;
        span.textContent = text;
        span.title = title;
        return span;
    }
    function badges(graph: PublishingState, layer: Layer) {
        const out: HTMLElement[] = [];
        const node = layer.node === null ? null : graph.nodes[layer.node];
        const effects = node?.kind === 'group' || node?.kind === 'instance' ? node.effects : null;
        if (effects?.position || effects?.rotation || effects?.scale)
            out.push(badge('transform', 'effect', 'This group maps its children into its parent.'));
        if (effects?.clip) out.push(badge('clip', 'effect', 'This group clips its children.'));
        if (effects?.mask) out.push(badge('mask', 'effect', 'This group paints through artwork.'));
        if (effects?.opacity)
            out.push(badge('opacity', 'effect', 'This group composites at a constant alpha.'));
        if (effects?.blend)
            out.push(badge('blend', 'effect', 'This group blends into what lies beneath it.'));
        if (effects?.shadow) out.push(badge('shadow', 'effect', 'This group casts a shadow.'));
        if (effects?.glow) out.push(badge('glow', 'effect', 'This group glows around its edges.'));
        if (effects?.feather)
            out.push(badge('feather', 'effect', 'This group fades softly at its edges.'));
        /* Its document layer is listed in non-printing: (LANGUAGE §12), its own or the row's
         * whose child it is. */
        if (node?.nonPrinting)
            out.push(
                badge(
                    'non-printing',
                    'output',
                    'Its document layer does not print: it shows here and is in no export, unlike Hide.',
                ),
            );
        if (isOff(graph, layer))
            out.push(
                badge('hidden here', 'hidden', 'Temporary, in this workspace. Still exported.'),
            );
        return out;
    }
    function grip(graph: PublishingState, layer: Layer, key: string) {
        const handle = document.createElement('span');
        handle.className = 'layer-grip';
        handle.dataset.test = 'layers.grip';
        handle.textContent = '⋮⋮';
        if (!editable(layer)) {
            handle.classList.add('layer-grip-off');
            return handle;
        }
        handle.title = 'Drag to restack or group. Buttons below do the same.';
        handle.setAttribute('aria-hidden', 'true');
        handle.addEventListener('pointerdown', (event) =>
            beginDrag(event, handle, { kind: 'row', layer, key }),
        );
        return handle;
    }
    function beginDrag(event: PointerEvent, element: HTMLElement, source: Dragged) {
        if (event.button !== 0 || dragged) return;
        event.preventDefault();
        dragged = {
            source,
            pointer: event.pointerId,
            x: event.clientX,
            y: event.clientY,
            moved: false,
        };
        element.setPointerCapture(event.pointerId);
        const signal = new AbortController();
        element.addEventListener('pointermove', (move) => dragMove(move), {
            signal: signal.signal,
        });
        const finish = (end: Event) => {
            signal.abort();
            dragEnd(end.type === 'pointerup');
        };
        element.addEventListener('pointerup', finish, { signal: signal.signal });
        element.addEventListener('pointercancel', finish, { signal: signal.signal });
    }
    function dragMove(event: PointerEvent) {
        if (!dragged || event.pointerId !== dragged.pointer) return;
        if (!dragged.moved && Math.hypot(event.clientX - dragged.x, event.clientY - dragged.y) < 4)
            return;
        dragged.moved = true;
        const graph = ports.graph();
        const element = document
            .elementFromPoint(event.clientX, event.clientY)
            ?.closest<HTMLElement>('#layers-list li');
        drop = graph && element ? dropAt(graph, element, event.clientY) : null;
        indicate(element ?? null);
    }
    /* What releasing here would mean, stated before it happens. A place with two readings offers
     * none, so a drop never changes the meaning silently. */
    function dropAt(graph: PublishingState, element: HTMLElement, y: number): Drop {
        const page = pageIndex(graph);
        const target = rowsOf(graph, page).find(
            (row) => layerKey(graph, row) === element.dataset.layer,
        );
        const none = (label: string): Drop => ({ change: null, kind: 'none', label });
        if (!target || !dragged) return none(say('layers.drop-none'));
        const source = dragged.source;
        const node = target.node === null ? null : graph.nodes[target.node];
        const name =
            target.node === null ? layerLabel(graph, target) : nodePhrase(graph, target.node);
        if (source.kind !== 'row') {
            // An image clips through the group holding it alone.
            if (target.kind === 'image' && source.kind === 'shape' && target.object !== null) {
                const parent = graph.images[target.object].parent;
                if (parent === null) return none(say('layers.drop-clip-image'));
                return {
                    change: {
                        kind: 'page-tree',
                        action: 'set',
                        ids: [nodeKey(graph, parent)],
                        field: 'clip',
                        value: source.id,
                    },
                    kind: 'clip',
                    label: say('layers.drop-clip', {
                        target: nodePhrase(graph, parent),
                        shape: source.id,
                    }),
                };
            }
            if (!node || node.kind !== 'group')
                return none(
                    say(
                        source.kind === 'shape'
                            ? 'layers.drop-clip-group'
                            : 'layers.drop-mask-group',
                    ),
                );
            return {
                change: {
                    kind: 'page-tree',
                    action: 'set',
                    ids: [nodeKey(graph, target.node!)],
                    field: source.kind === 'shape' ? 'clip' : 'mask',
                    value: source.id,
                },
                kind: source.kind === 'shape' ? 'clip' : 'mask',
                label:
                    source.kind === 'shape'
                        ? say('layers.drop-clip', { target: name, shape: source.id })
                        : say('layers.drop-mask', { target: name, artwork: source.id }),
            };
        }
        const moving = source.layer.node!;
        if (target.node === null) return none(say('layers.drop-derived', { layer: name }));
        if (target.node >= moving && target.node < graph.nodes[moving].end)
            return none(say('layers.drop-onto-itself'));
        const box = element.getBoundingClientRect();
        const third = box.height / 3;
        const movingId = nodeKey(graph, moving);
        const targetKey = nodeKey(graph, target.node);
        if (y > box.top + third && y < box.bottom - third) {
            if (node!.kind !== 'group') return none(say('layers.drop-on-line', { layer: name }));
            return {
                change: { kind: 'page-tree', action: 'move', ids: [movingId], target: targetKey },
                kind: 'into',
                label: say('layers.drop-into', { group: name }),
            };
        }
        /* Front is at the top: above a row paints after it, below paints before it. */
        const parent = node!.parent;
        const list = siblings(graph, target.node).filter((at) => at !== moving);
        const above = y <= box.top + third;
        const next = above ? list[list.indexOf(target.node) + 1] : target.node;
        const parentName = parent === null ? 'this body' : nodePhrase(graph, parent);
        const same = graph.nodes[moving].parent === parent;
        return {
            change: {
                kind: 'page-tree',
                action: 'move',
                ids: [movingId],
                target: parent === null ? '' : nodeKey(graph, parent),
                before: next === undefined ? '' : nodeKey(graph, next),
            },
            kind: 'restack',
            label: same
                ? say(above ? 'layers.drop-restack-front' : 'layers.drop-restack-behind', {
                      layer: name,
                  })
                : say(above ? 'layers.drop-move-front' : 'layers.drop-move-behind', {
                      parent: parentName,
                      layer: name,
                  }),
            above,
        };
    }
    function indicate(element: HTMLElement | null) {
        const line = $('layers-drop');
        if (!drop || !element) {
            line.hidden = true;
            text('layers-drop-label', dragged?.moved ? say('layers.drop-none') : '');
            return;
        }
        const panel = $('layers').getBoundingClientRect(),
            box = element.getBoundingClientRect();
        line.hidden = drop.kind === 'none';
        line.dataset.drop = drop.kind;
        if (drop.kind === 'restack') {
            const above = !!drop.above;
            line.style.top = `${(above ? box.top : box.bottom) - panel.top}px`;
            line.style.height = '0';
        } else {
            line.style.top = `${box.top - panel.top}px`;
            line.style.height = `${box.height}px`;
        }
        line.style.left = `${box.left - panel.left + parseFloat(element.style.paddingInlineStart || '0')}px`;
        line.style.width = `${box.right - box.left - parseFloat(element.style.paddingInlineStart || '0')}px`;
        const label = $('layers-drop-label');
        label.dataset.drop = drop.kind;
        text('layers-drop-label', drop.label);
    }
    const text = (id: string, value: string) => {
        const element = $(id);
        if (element.textContent !== value) element.textContent = value;
    };
    function dragEnd(commit: boolean) {
        const finished = drop;
        const moved = dragged?.moved;
        dragged = null;
        drop = null;
        $('layers-drop').hidden = true;
        text('layers-drop-label', '');
        if (!commit || !moved || !finished) return;
        if (!finished.change) {
            report(finished.label);
            return;
        }
        const graph = ports.graph();
        if (graph && anyLockedMember(graph, pageIndex(graph))) {
            report(say('layers.locked'));
            return;
        }
        report('');
        void ports.change(finished.change);
    }
    function row(graph: PublishingState, layer: Layer) {
        const li = document.createElement('li');
        const key = layerKey(graph, layer);
        li.setAttribute('role', 'treeitem');
        li.dataset.layer = key;
        li.dataset.test = 'layers.row';
        li.dataset.kind = layer.kind;
        li.style.paddingInlineStart = `${layer.depth * 12}px`;
        const shared = graph.owners[layer.owner].kind === 'flow' && layer.node !== null;
        const pick = document.createElement('button');
        pick.className = 'layer-name';
        pick.dataset.test = 'layers.select';
        pick.textContent = layerLabel(graph, layer);
        pick.setAttribute('aria-pressed', String(chosen.has(key)));
        if (shared) pick.title = say('layers.row-shared');
        else if (layer.node === null) pick.title = say('layers.row-derived');
        pick.addEventListener('click', (event) => {
            if (!(event.ctrlKey || event.metaKey || event.shiftKey)) chosen.clear();
            if (chosen.has(key)) chosen.delete(key);
            else chosen.add(key);
            const id = layer.node === null ? '' : graph.nodes[layer.node].id;
            name.value = id;
            if (chosen.size === 1 && chosen.has(key) && layer.object !== null)
                ports.selectObject(
                    layer.kind === 'frame'
                        ? graph.frames[layer.object].id
                        : layer.kind === 'image'
                          ? objectKey(graph.images[layer.object])
                          : layer.kind === 'graphic'
                            ? objectKey(graph.graphics[layer.object])
                            : '',
                );
            render(true);
        });
        const eye = document.createElement('button');
        eye.className = 'layer-eye';
        eye.dataset.test = 'layers.visibility';
        eye.textContent = hidden.has(key) ? 'Show' : 'Hide';
        eye.setAttribute('aria-pressed', String(hidden.has(key)));
        eye.setAttribute('aria-label', `${hidden.has(key) ? 'Show' : 'Hide'} ${pick.textContent}`);
        eye.addEventListener('click', () => {
            if (hidden.has(key)) hidden.delete(key);
            else hidden.add(key);
            paintDirty = true;
            render(true);
        });
        const lock = document.createElement('button');
        lock.className = 'layer-lock';
        lock.dataset.test = 'layers.lock';
        lock.textContent = locked.has(key) ? 'Unlock' : 'Lock';
        lock.setAttribute('aria-pressed', String(locked.has(key)));
        lock.setAttribute(
            'aria-label',
            `${locked.has(key) ? 'Unlock' : 'Lock'} ${pick.textContent}`,
        );
        lock.addEventListener('click', () => {
            if (locked.has(key)) locked.delete(key);
            else locked.add(key);
            render(true);
        });
        li.classList.toggle('layer-off', isOff(graph, layer));
        // Locked by its own Lock, an ancestor's or its document layer's: the canvas skips it.
        li.toggleAttribute('data-locked', isLocked(graph, layer));
        li.append(grip(graph, layer, key), pick, ...badges(graph, layer), eye, lock);
        return li;
    }
    /* Front at the top: reverse sibling order at every level, keeping each subtree together. */
    function frontFirst(rows: Layer[]) {
        type Item = { layer: Layer; children: Item[] };
        const top: Item[] = [];
        const stack: Item[] = [];
        for (const layer of rows) {
            const item: Item = { layer, children: [] };
            while (stack.length && stack[stack.length - 1].layer.depth >= layer.depth) stack.pop();
            (stack.length ? stack[stack.length - 1].children : top).push(item);
            stack.push(item);
        }
        const out: Layer[] = [];
        const visit = (items: Item[]) => {
            for (const item of [...items].reverse()) {
                out.push(item.layer);
                visit(item.children);
            }
        };
        visit(top);
        return out;
    }
    function render(force = false) {
        const graph = ports.graph();
        if (!graph) {
            list.replaceChildren();
            renderKey = '';
            return;
        }
        prune(graph);
        const page = pageIndex(graph);
        const signature = [
            page,
            JSON.stringify(graph.layers.filter((layer) => layer.page === page)),
            JSON.stringify(
                graph.nodes.map((node) => [node.id, node.effects, node.nonPrinting, node.values]),
            ),
            JSON.stringify(graph.shapes),
            JSON.stringify(graph.graphics.map((row) => [row.lengths, row.rgb])),
            JSON.stringify(graph.images.map((row) => row.lengths)),
            JSON.stringify(graph.documentLayers),
            // A use's inputs and what it gives them (the use inspector).
            JSON.stringify([
                graph.inputs,
                graph.useArguments.map((a) => [a.node, a.input, a.text]),
            ]),
        ].join('|');
        if (force || signature !== renderKey) {
            renderKey = signature;
            $('layers-page').textContent = page < 0 ? '' : `page ${page + 1}`;
            list.replaceChildren(
                ...(page < 0 ? [] : frontFirst(rowsOf(graph, page)).map((l) => row(graph, l))),
            );
            const rows = page < 0 ? [] : selectionLayers(graph, page);
            const node = rows.length === 1 ? rows[0].node : null;
            // A group or image has no id, nor has a graphic written without one: no name to
            // change. Rename writes none.
            const unnamed = node !== null && !graph.nodes[node].id;
            $<HTMLButtonElement>('layers-rename').disabled = name.disabled = unnamed;
            $('layers-rename').title = unnamed ? say('layers.rename-unnamed') : '';
            target.replaceChildren();
            const owner = node === null ? null : graph.nodes[node].owner;
            const add = (value: string, label: string) => {
                const option = document.createElement('option');
                option.value = value;
                option.textContent = label;
                target.append(option);
            };
            if (owner !== null) {
                add('', `This body (${graph.owners[owner].kind} ${graph.owners[owner].id})`);
                graph.nodes.forEach((candidate, at) => {
                    if (
                        candidate.kind === 'group' &&
                        candidate.owner === owner &&
                        !(at >= node! && at < graph.nodes[node!].end)
                    )
                        // A group has no id: it is listed as `Group #N`.
                        add(nodeKey(graph, at), `${nodeName(graph, at)} ${nodeKey(graph, at)}`);
                });
            }
            $('layers-isolate').setAttribute('aria-pressed', String(isolated !== null));
            sources(graph);
            documentLayers(graph);
            groupInspector(graph, node);
            wrapInspector(graph, node);
            instanceInspector(graph, node);
        }
        applyToPaint(graph);
    }
    const onClick = (id: string, action: () => void | Promise<unknown>) =>
        $(id).addEventListener('click', () => void action());
    const page = () => {
        const graph = ports.graph();
        return graph ? { graph, page: pageIndex(graph) } : null;
    };
    onClick('layers-reveal', () => {
        const at = page();
        if (!at) return;
        const rows = selectionLayers(at.graph, at.page);
        const layer = rows[0];
        if (!layer) return report(say('layers.reveal-needs-layer'));
        // A derived row reveals the declaration that owns it: its flow or page.
        const span =
            layer.node === null
                ? at.graph.owners[layer.owner].reveal
                : at.graph.nodes[layer.node].reveal;
        ports.reveal(span.start, span.length);
    });
    // The arrange, group and isolate verbs: this panel's buttons and the Object menu.
    const subjectsHere =
        (act: (at: { graph: PublishingState; page: number }) => void | Promise<unknown>) => () => {
            const at = page();
            return at ? act(at) : undefined;
        };
    const verbs: Record<ObjectAction, () => void | Promise<unknown>> = {
        forward: () => step(true),
        backward: () => step(false),
        front: subjectsHere((at) => act('front', subjects(at.graph, at.page).slice(0, 1))),
        back: subjectsHere((at) => act('back', subjects(at.graph, at.page).slice(0, 1))),
        group: subjectsHere((at) => act('group', subjects(at.graph, at.page))),
        ungroup: subjectsHere((at) => act('ungroup', subjects(at.graph, at.page).slice(0, 1))),
        isolate: subjectsHere((at) => {
            paintDirty = true;
            if (isolated) isolated = null;
            else if (chosen.size)
                isolated = { page: at.graph.pages[at.page].id, keys: new Set(chosen) };
            else report(say('layers.isolate-needs-layer'));
            render(true);
        }),
    };
    for (const [id, verb] of [
        ['layers-forward', 'forward'],
        ['layers-backward', 'backward'],
        ['layers-front', 'front'],
        ['layers-back', 'back'],
        ['layers-group', 'group'],
        ['layers-ungroup', 'ungroup'],
        ['layers-isolate', 'isolate'],
    ] as const)
        onClick(id, verbs[verb]);
    ports.events.on('object-action', ({ action, done }) => {
        said = '';
        void Promise.resolve(verbs[action]()).then(() => done(said));
    });
    onClick('layers-delete', async () => {
        const at = page();
        if (!at) return;
        if (await act('delete', subjects(at.graph, at.page))) chosen.clear();
    });
    $('layers-rename-form').addEventListener('submit', (event) => {
        event.preventDefault();
        void (async () => {
            const at = page();
            if (!at) return;
            const before = subjects(at.graph, at.page);
            const wanted = name.value;
            if (await act('rename', before.slice(0, 1), { name: wanted })) {
                /* The workspace keeps following the object through its new name. */
                for (const set of [chosen, hidden, locked])
                    if (set.has(before[0])) {
                        set.delete(before[0]);
                        set.add(wanted);
                    }
                if (isolated?.keys.delete(before[0])) isolated.keys.add(wanted);
            }
        })();
    });
    $('layers-move-form').addEventListener('submit', (event) => {
        event.preventDefault();
        const at = page();
        if (!at) return;
        try {
            const dx = ports.length($<HTMLInputElement>('layers-dx').value),
                dy = ports.length($<HTMLInputElement>('layers-dy').value);
            void act('translate', subjects(at.graph, at.page), { dx, dy });
        } catch (error) {
            report(shown(error));
        }
    });
    $('layers-reparent-form').addEventListener('submit', (event) => {
        event.preventDefault();
        const at = page();
        if (!at) return;
        void act('move', subjects(at.graph, at.page).slice(0, 1), { target: target.value });
    });
    /* Declared outlines and artwork, the things a clip or mask names. Dragging one onto a group
     * says which it writes; Convert to path replaces a boolean outline's operands with its plain
     * rings, a `\path` of its own. */
    /* The document's layers, top first as rows are, each tagged when it does not print (Properties
     * › Layers sets that). Showing and locking a layer stay workspace state. */
    function documentLayers(graph: PublishingState) {
        const section = $('document-layers-section');
        const layers = graph.documentLayers ?? [];
        section.hidden = !layers.length;
        $('document-layers').replaceChildren(
            ...layers
                .map((layer) => {
                    const li = document.createElement('li');
                    li.dataset.documentLayer = layer.name;
                    li.dataset.test = 'document-layers.row';
                    const label = document.createElement('span');
                    label.textContent = layer.name;
                    if (layer.nonPrinting) {
                        const tag = document.createElement('small');
                        tag.className = 'document-layer-output';
                        tag.textContent = ' non-printing';
                        tag.title =
                            'Its content lays out and shows here, and is left out of every export and every tag. Properties › Layers sets it.';
                        label.append(tag);
                    }
                    // Its content across pages: what Hide and Lock below take, on every page.
                    const pages = new Set<number>();
                    let count = 0;
                    for (const row of graph.layers)
                        if (
                            row.depth === 0 &&
                            row.kind !== 'item' &&
                            row.kind !== 'region' &&
                            rowLayer(graph, row) === layer.name
                        ) {
                            ++count;
                            pages.add(row.page + 1);
                        }
                    const across = document.createElement('small');
                    across.className = 'document-layer-content';
                    across.textContent = count
                        ? ` ${count} on page${pages.size === 1 ? '' : 's'} ${[...pages].join(', ')}`
                        : ' empty';
                    const toggle = (
                        set: Set<string>,
                        on: string,
                        off: string,
                        cls: string,
                        test: string,
                    ) => {
                        const button = document.createElement('button');
                        button.type = 'button';
                        button.className = cls;
                        button.dataset.test = test;
                        button.textContent = set.has(layer.name) ? off : on;
                        button.setAttribute('aria-pressed', String(set.has(layer.name)));
                        button.setAttribute(
                            'aria-label',
                            `${button.textContent} layer ${layer.name}`,
                        );
                        button.title = 'On every page, in this workspace only: no source changes.';
                        button.addEventListener('click', () => {
                            if (set.has(layer.name)) set.delete(layer.name);
                            else set.add(layer.name);
                            paintDirty = true;
                            render(true);
                        });
                        return button;
                    };
                    li.append(
                        label,
                        across,
                        toggle(hiddenLayers, 'Hide', 'Show', 'layer-eye', 'layers.visibility'),
                        toggle(lockedLayers, 'Lock', 'Unlock', 'layer-lock', 'layers.lock'),
                    );
                    return li;
                })
                .reverse(),
        );
    }
    function sources(graph: PublishingState) {
        const list = $('layers-sources');
        const chip = (kind: 'shape' | 'artwork', id: string) => {
            const li = document.createElement('li');
            li.dataset.source = id;
            li.dataset.test = 'layers.source';
            li.dataset.kind = kind;
            const handle = document.createElement('span');
            handle.className = 'layer-chip';
            handle.dataset.test = 'layers.source-grip';
            handle.textContent = `${kind === 'shape' ? '◇' : '▣'} ${id}`;
            handle.title =
                kind === 'shape'
                    ? 'Drag onto a group, or the group holding an image, to clip it.'
                    : 'Drag onto a group to mask it.';
            handle.addEventListener('pointerdown', (event) =>
                beginDrag(event, handle, { kind, id }),
            );
            li.append(handle);
            if (kind === 'shape') {
                const convert = document.createElement('button');
                convert.textContent = 'Convert to path';
                convert.dataset.convert = id;
                convert.dataset.test = 'layers.source-convert';
                convert.addEventListener('click', () => {
                    report('');
                    void ports.change({ kind: 'page-tree', action: 'materialize', ids: [id] });
                });
                // A declared outline's name, with where it is drawn, joins a boolean and clips,
                // changes together: one Undo step.
                const rename = document.createElement('form');
                rename.className = 'layer-source-rename';
                const field = document.createElement('input');
                field.value = id;
                field.setAttribute('aria-label', `New name for ${id}`);
                const apply = document.createElement('button');
                apply.textContent = 'Rename';
                apply.dataset.rename = id;
                apply.dataset.test = 'layers.source-rename';
                rename.append(field, apply);
                rename.addEventListener('submit', (event) => {
                    event.preventDefault();
                    const wanted = field.value.trim();
                    if (!wanted || wanted === id) return;
                    report('');
                    void ports.change({
                        kind: 'page-tree',
                        action: 'rename',
                        ids: [id],
                        name: wanted,
                    });
                });
                li.append(convert, rename);
            } else li.append(placeForm(graph, id, ports, report));
            return li;
        };
        list.replaceChildren(
            ...graph.shapes.map((shape) => chip('shape', shape.id)),
            ...graph.owners
                .filter((owner) => owner.kind === 'artwork' && declaredArtwork(owner.id))
                .map((owner) => chip('artwork', owner.id)),
        );
        $('layers-sources-section').hidden = !list.children.length;
    }
    const groupInput = (id: string) => $<HTMLInputElement>('layers-group-' + id);
    const percentText = (q: { numerator: string; denominator: string; negative?: boolean }) =>
        ports.exact(inchesOf(times(rational(q), { n: 100n, d: 1n })));
    /* Inches in millimetres: 127/5 of them to the inch. */
    const millimetreText = (q: { numerator: string; denominator: string; negative?: boolean }) =>
        ports.exact(inchesOf(times(rational(q), { n: 127n, d: 5n })));
    /* A visual object's composition fields, the same on a group and a leaf. Each writes one checked
     * field, one Undo step; an empty value removes that field. */
    /* A group's, a use's or an image's text wrap, on a page: around what its
     * children, its artwork or its picture show; its gap and side go with it. A decoration's is its `decorations:` entry's, on every page it decorates. */
    function wrapInspector(graph: PublishingState, node: number | null) {
        const form = $('layers-wrap-form');
        const row = node === null ? null : graph.nodes[node];
        const values = row?.values;
        const onPage = !!row && graph.owners[row.owner]?.kind === 'page';
        const decorating = row?.kind === 'instance' && row.artwork !== undefined && !row.use;
        form.hidden =
            !values ||
            !(
                decorating ||
                (onPage &&
                    (row?.kind === 'group' ||
                        row?.kind === 'image' ||
                        (row?.kind === 'instance' && row.use)))
            );
        if (form.hidden || !values) return;
        const owner = nodeKey(graph, node!);
        form.dataset.object = owner;
        writeField($<HTMLSelectElement>('layers-wrap'), owner, values.wrap ?? 'none');
        const gap = $<HTMLInputElement>('layers-wrap-gap');
        writeField(gap, owner, values.wrapGap === 'edges' ? '' : (values.wrapGap ?? ''));
        gap.placeholder = values.wrapGap === 'edges' ? 'by edge' : '0';
        writeField($<HTMLSelectElement>('layers-wrap-side'), owner, values.wrapSide);
        const unwrapped = !values.wrap || values.wrap === 'none';
        gap.disabled = unwrapped;
        $<HTMLSelectElement>('layers-wrap-side').disabled =
            unwrapped || (values.wrap !== 'bounds' && values.wrap !== 'outline');
        // Around its outline: a group's shapes', an image's picture (a PNG's by its alpha),
        // not yet a use's.
        for (const option of $<HTMLSelectElement>('layers-wrap').querySelectorAll('option'))
            if (option.value === 'outline')
                option.disabled = row?.kind !== 'group' && row?.kind !== 'image';
    }
    /* A use changes through its artwork, for every use; its text through its body, in Source.
     * Its inputs are its own (LANGUAGE §3): one field each, written into this use's call. */
    function instanceInspector(graph: PublishingState, node: number | null) {
        const row = node === null ? null : graph.nodes[node];
        const section = $('layers-instance');
        const placed = row?.kind === 'instance' ? row : null;
        section.hidden = !placed;
        if (!placed) return;
        const owner = graph.owners[placed.artwork!];
        const inputs = placed.use
            ? graph.inputs.flatMap((input, at) => (input.owner === placed.artwork ? [at] : []))
            : [];
        text(
            'layers-instance-scope',
            say(
                !placed.use
                    ? 'layers.decoration-scope'
                    : inputs.length
                      ? 'layers.use-scope-inputs'
                      : 'layers.use-scope',
                { artwork: owner.id },
            ),
        );
        $('layers-instance-help').hidden = !inputs.length;
        /* Its size (LANGUAGE §5 "Placed pictures size alike"): the box its artwork is scaled to, in points;
         * a length typed in either field is written as in Source, replacing the other. */
        const sizes = $<HTMLFormElement>('layers-instance-size');
        sizes.hidden = !placed.use;
        sizes.dataset.use = nodeKey(graph, node!);
        const box = placed.values?.box ?? null;
        for (const [k, side] of (['width', 'height'] as const).entries()) {
            const field = sizes.querySelector<HTMLInputElement>(`input[data-size="${side}"]`)!;
            const points = box ? (Number(box[k].numerator) / Number(box[k].denominator)) * 72 : 0;
            writeField(field, `${sizes.dataset.use}/${side}`, box ? `${+points.toFixed(3)}pt` : '');
            field.placeholder = say('layers.natural-size');
        }
        const form = $<HTMLFormElement>('layers-instance-inputs');
        const key = nodeKey(graph, node!);
        const shape = `${key}:${inputs.map((k) => `${graph.inputs[k].id}/${graph.inputs[k].kind}`).join(',')}`;
        if (form.dataset.shape !== shape) {
            form.dataset.shape = shape;
            form.replaceChildren(
                ...inputs.map((k) => {
                    const input = graph.inputs[k];
                    const label = document.createElement('label');
                    const field = document.createElement('input');
                    field.dataset.input = input.id;
                    field.maxLength = 512;
                    field.autocomplete = 'off';
                    if (input.kind !== 'length')
                        field.setAttribute('list', 'layers-instance-names');
                    label.append(
                        `${input.id} (${input.kind === 'color' ? 'colour' : input.kind})`,
                        field,
                    );
                    return label;
                }),
            );
        }
        form.dataset.use = key;
        const names = $('layers-instance-names');
        const known = graph.values.map((v) => v.id).join(',');
        if (names.dataset.names !== known) {
            names.dataset.names = known;
            names.replaceChildren(
                ...graph.values.map((v) => {
                    const option = document.createElement('option');
                    option.value = v.id;
                    return option;
                }),
            );
        }
        for (const k of inputs) {
            const input = graph.inputs[k];
            const field = form.querySelector<HTMLInputElement>(`input[data-input="${input.id}"]`)!;
            const given = graph.useArguments.find((a) => a.node === node && a.input === k);
            // A value too long for a line, or in another file of a book, is edited in Source.
            const away = !!given && !given.text;
            writeField(field, `${key}/${input.id}`, given?.text ?? '');
            field.disabled = away;
            field.placeholder = away
                ? say('publishing.edit-in-source')
                : input.required
                  ? `required ${input.text}`
                  : input.text || 'its default';
        }
    }
    $('layers-instance-inputs').addEventListener('submit', (event) => event.preventDefault());
    $('layers-instance-inputs').addEventListener('change', (event) => {
        const field = event.target as HTMLInputElement;
        const use = $('layers-instance-inputs').dataset.use;
        const input = field.dataset.input;
        if (!use || !input) return;
        clearDrafts([field]);
        report('');
        void ports
            .change({ kind: 'use-input', use, input, expression: field.value.trim() })
            .then((changed) => {
                if (!changed) report(say('layers.input-refused', { input }));
            });
    });
    $('layers-instance-size').addEventListener('submit', (event) => event.preventDefault());
    $('layers-instance-size').addEventListener('change', (event) => {
        const field = event.target as HTMLInputElement;
        const use = $('layers-instance-size').dataset.use;
        const side = field.dataset.size;
        if (!use || !side) return;
        clearDrafts([field]);
        report('');
        void ports
            .change({ kind: 'use-input', use, input: side, expression: field.value.trim() })
            .then((changed) => {
                if (!changed) report(say('layers.size-refused'));
            });
    });
    function groupInspector(graph: PublishingState, node: number | null) {
        const form = $('layers-group-form');
        const row = node === null ? null : graph.nodes[node];
        const values = row?.values;
        /* A leaf places and paints: transform, clip, mask and opacity are a group's
         * (LANGUAGE §5), so a leaf has none to show. */
        form.hidden = !values || row?.kind !== 'group';
        if (!row || !values) return;
        $('layers-group-title').textContent = 'Group';
        /* A matrix stands instead of the named operations, so they wait until it is removed. */
        $('layers-group-matrix').hidden = !row.effects.matrix;
        for (const id of [
            'x',
            'y',
            'rotation',
            'skew',
            'scale-x',
            'scale-y',
            'origin-x',
            'origin-y',
        ])
            groupInput(id).disabled = row.effects.matrix;
        /* A leaf places and paints: transform, mask and opacity are a group's (LANGUAGE §5). */
        for (const id of [
            'x',
            'y',
            'rotation',
            'skew',
            'scale-x',
            'scale-y',
            'origin-x',
            'origin-y',
            'opacity',
            'blend',
            'mask',
            'width',
            'height',
            'fit',
            'content-align',
            'arrange',
            'columns',
            'rows',
            'gap',
        ])
            groupInput(id).closest('label')!.hidden = row.kind !== 'group';
        /* A leaf has no clip: an image's is the group's that holds it. */
        $('layers-group-clip').closest('label')!.hidden = row.kind !== 'group';
        const owner = nodeKey(graph, node!);
        form.dataset.group = owner;
        /* A field the user has edited or is typing in keeps its text while this group and its
         * value are unchanged: a new graph is no reason to overwrite it (form_draft.ts). */
        const put = (id: string, value: string) => writeField(groupInput(id), owner, value);
        const pair = (a: string, b: string, value: SignedInches[] | null, as = ports.exact) => {
            put(a, value ? as(value[0]) : '');
            put(b, value ? as(value[1]) : '');
        };
        pair('x', 'y', values.position);
        pair('origin-x', 'origin-y', values.origin);
        pair('scale-x', 'scale-y', values.scale, percentText);
        /* A group's box, and how its children fit it (LANGUAGE §5). */
        pair('width', 'height', values.box);
        writeField($<HTMLSelectElement>('layers-group-fit'), owner, values.fit ?? '');
        writeField($<HTMLSelectElement>('layers-group-content-align'), owner, values.contentAlign);
        writeField($<HTMLSelectElement>('layers-group-blend'), owner, values.blend ?? '');
        /* How it arranges its children (LANGUAGE §5): a grid's count is its columns or its
         * rows, and the gap belongs to an arrangement. */
        writeField(
            $<HTMLSelectElement>('layers-group-arrange'),
            owner,
            values.arrange === 'none' ? '' : values.arrange,
        );
        put('columns', values.columns === null ? '' : String(values.columns));
        put('rows', values.rows === null ? '' : String(values.rows));
        put('gap', values.gap ? millimetreText(values.gap) : '');
        groupInput('columns').disabled = groupInput('rows').disabled = values.arrange !== 'grid';
        groupInput('gap').disabled = values.arrange === 'none';
        put('rotation', values.rotation ? ports.exact(values.rotation) : '');
        /* Skew is written here and read in Source: the field starts empty (`as written`). */
        put('skew', '');
        put('opacity', values.opacity ? percentText(values.opacity) : '');
        /* Its shadow and glow, each part as merged over the defaults (LANGUAGE §5). */
        for (const which of ['shadow', 'glow'] as const) {
            const shade = values[which];
            writeChecked($<HTMLInputElement>(`layers-group-${which}-on`), owner, !!shade);
            for (const part of ['paint', 'x', 'y', 'blur', 'opacity'])
                if (which === 'shadow' || (part !== 'x' && part !== 'y'))
                    groupInput(`${which}-${part}`).disabled = !shade;
            const hex = (shade?.paint ?? [0, 0, 0])
                .map((c) => c.toString(16).padStart(2, '0'))
                .join('');
            put(`${which}-paint`, '#' + hex);
            /* The document's colours and gradients by name; a gradient only where blurred. */
            const swatch = $<HTMLSelectElement>(`layers-group-${which}-swatch`);
            const entry = (value: string, label: string) => {
                const o = document.createElement('option');
                o.value = value;
                o.textContent = label;
                swatch.append(o);
            };
            swatch.replaceChildren();
            entry('', 'Choose…');
            const hard = !!shade && /^0+$/.test(shade.blur.numerator);
            for (const v of graph.values) {
                const paint = paintOf(v.spelled);
                if (paint && !(hard && paint.includes('gradient('))) entry(v.id, v.id);
            }
            swatch.value = '';
            swatch.disabled = !shade;
            if (which === 'shadow')
                pair('shadow-x', 'shadow-y', shade?.offset ?? null, millimetreText);
            put(`${which}-blur`, shade ? millimetreText(shade.blur) : '');
            put(`${which}-opacity`, shade ? percentText(shade.opacity) : '');
        }
        put('feather', values.feather ? millimetreText(values.feather) : '');
        const select = (id: string, choices: string[], chosen: string, none: string) => {
            const element = $<HTMLSelectElement>('layers-group-' + id);
            element.replaceChildren();
            for (const value of ['', ...choices]) {
                const option = document.createElement('option');
                option.value = value;
                option.textContent = value || none;
                element.append(option);
            }
            element.value = chosen;
        };
        /* `bounds` clips a group to its own box, which it needs; `outline` to its children's
         * combined outline (LANGUAGE §5). */
        select(
            'clip',
            [
                ...graph.shapes.map((shape) => shape.id),
                ...(row.kind === 'group' && (values.box || values.clipBounds) ? ['bounds'] : []),
                ...(row.kind === 'group' ? ['outline'] : []),
            ],
            values.clipBounds ? 'bounds' : values.clipOutline ? 'outline' : values.clipId,
            row.effects.clip && !values.clipId && !values.clipBounds && !values.clipOutline
                ? 'A geometry call, from source'
                : 'None',
        );
        select(
            'mask',
            graph.owners
                .filter((owner) => owner.kind === 'artwork' && declaredArtwork(owner.id))
                .map((owner) => owner.id),
            values.maskId,
            row.effects.mask && !values.maskId ? 'An inline mask, from source' : 'None',
        );
    }
    function groupSet(field: TreeField, value: TreeValue) {
        const key = $('layers-group-form').dataset.group;
        if (!key) return;
        report('');
        void ports.change({ kind: 'page-tree', action: 'set', ids: [key], field, value });
    }
    const signedRatio = (spelling: string, percent: boolean) => {
        const exact = ports.length(spelling);
        return percent ? inchesOf(times(rational(exact), { n: 1n, d: 100n })) : exact;
    };
    for (const [field, a, b, percent] of [
        ['position', 'x', 'y', false],
        ['origin', 'origin-x', 'origin-y', false],
        ['scale', 'scale-x', 'scale-y', true],
    ] as const) {
        const changed = () => {
            const x = groupInput(a).value.trim(),
                y = groupInput(b).value.trim();
            try {
                if (!x && !y) groupSet(field, null);
                else if (x && y)
                    groupSet(field, [signedRatio(x, percent), signedRatio(y, percent)]);
                else if (field === 'scale') {
                    const both = signedRatio(x || y, true);
                    groupSet(field, [both, both]);
                } else report(say('layers.both-x-y'));
            } catch (error) {
                report(shown(error));
            }
        };
        groupInput(a).addEventListener('change', changed);
        groupInput(b).addEventListener('change', changed);
    }
    /* Width and height are one box: both, or neither. */
    const boxChanged = () => {
        const width = groupInput('width').value.trim(),
            height = groupInput('height').value.trim();
        try {
            if (!width && !height) groupSet('box', null);
            else if (width && height)
                groupSet('box', [signedRatio(width, false), signedRatio(height, false)]);
            else report(say('layers.both-width-height'));
        } catch (error) {
            report(shown(error));
        }
    };
    /* The group's fields commit on change: that ends a field's draft (form_draft.ts). */
    $('layers-group-form').addEventListener(
        'change',
        (event) => clearDrafts([event.target as HTMLInputElement]),
        true,
    );
    groupInput('width').addEventListener('change', boxChanged);
    groupInput('height').addEventListener('change', boxChanged);
    /* A shadow's or a glow's part, merged into its option in one source edit; empty takes the
     * part back to its default, the box adds or removes the effect (LANGUAGE §5). */
    function shadeSet(field: 'shadow' | 'glow', part: ShadePart, value: TreeValue) {
        const key = $('layers-group-form').dataset.group;
        if (!key) return;
        report('');
        void ports.change({ kind: 'page-tree', action: 'set', ids: [key], field, part, value });
    }
    const millimetres = (spelling: string) =>
        inchesOf(times(rational(ports.length(spelling)), { n: 5n, d: 127n }));
    for (const which of ['shadow', 'glow'] as const) {
        $<HTMLInputElement>(`layers-group-${which}-on`).addEventListener('change', (event) => {
            shadeSet(which, 'effect', (event.target as HTMLInputElement).checked ? true : null);
        });
        groupInput(`${which}-paint`).addEventListener('change', () => {
            const hex = groupInput(`${which}-paint`).value;
            const rgb = [1, 3, 5].map((k) => parseInt(hex.slice(k, k + 2), 16));
            shadeSet(which, 'paint', { rgb });
        });
        /* A swatch writes `paint: name`, a colour of any space or a gradient spanning the
         * effect's pixels (LANGUAGE §5), one source edit. */
        $<HTMLSelectElement>(`layers-group-${which}-swatch`).addEventListener('change', (event) => {
            const name = (event.target as HTMLSelectElement).value;
            if (name) shadeSet(which, 'paint', name);
        });
        for (const [part, percent] of [
            ['blur', false],
            ['opacity', true],
        ] as const)
            groupInput(`${which}-${part}`).addEventListener('change', () => {
                const value = groupInput(`${which}-${part}`).value.trim();
                try {
                    shadeSet(
                        which,
                        part,
                        !value ? null : percent ? signedRatio(value, true) : millimetres(value),
                    );
                } catch (error) {
                    report(shown(error));
                }
            });
    }
    /* A feather (LANGUAGE §5): a length in millimetres; empty removes it. */
    groupInput('feather').addEventListener('change', () => {
        const value = groupInput('feather').value.trim();
        try {
            groupSet('feather', value ? millimetres(value) : null);
        } catch (error) {
            report(shown(error));
        }
    });
    const offsetChanged = () => {
        const x = groupInput('shadow-x').value.trim(),
            y = groupInput('shadow-y').value.trim();
        try {
            if (!x && !y) shadeSet('shadow', 'offset', null);
            else if (x && y) shadeSet('shadow', 'offset', [millimetres(x), millimetres(y)]);
            else report(say('layers.both-x-y'));
        } catch (error) {
            report(shown(error));
        }
    };
    groupInput('shadow-x').addEventListener('change', offsetChanged);
    groupInput('shadow-y').addEventListener('change', offsetChanged);
    for (const field of ['fit', 'content-align', 'blend', 'arrange'] as const)
        $<HTMLSelectElement>('layers-group-' + field).addEventListener('change', (event) => {
            groupSet(field, (event.target as HTMLSelectElement).value || null);
        });
    /* A grid's count, a whole number written in place of the other count. */
    for (const field of ['columns', 'rows'] as const)
        groupInput(field).addEventListener('change', () => {
            const value = groupInput(field).value.trim();
            if (!/^[1-9][0-9]{0,4}$/.test(value) || Number(value) > 65535) {
                report(say('layers.grid-count'));
                return;
            }
            groupSet(field, { numerator: value, denominator: '1', negative: false });
        });
    /* The space between arranged children, in millimetres; empty or zero removes it. */
    groupInput('gap').addEventListener('change', () => {
        const value = groupInput('gap').value.trim();
        try {
            groupSet('gap', value && Number(value) !== 0 ? millimetres(value) : null);
        } catch (error) {
            report(shown(error));
        }
    });
    /* A group's text wrap: none removes it with its gap and side; largest is the side's
     * default; the gap in points, empty or zero removing it. */
    const wrapForm = $('layers-wrap-form');
    const wrapSet = (field: TreeField, value: TreeValue) => {
        const key = wrapForm.dataset.object;
        if (!key) return;
        report('');
        void ports.change({ kind: 'page-tree', action: 'set', ids: [key], field, value });
    };
    $<HTMLSelectElement>('layers-wrap').addEventListener('change', (event) => {
        const value = (event.target as HTMLSelectElement).value;
        wrapSet('wrap', value === 'none' ? null : value);
    });
    $<HTMLSelectElement>('layers-wrap-side').addEventListener('change', (event) => {
        const value = (event.target as HTMLSelectElement).value;
        wrapSet('wrap-side', value === 'largest' ? null : value);
    });
    $<HTMLInputElement>('layers-wrap-gap').addEventListener('change', () => {
        const value = $<HTMLInputElement>('layers-wrap-gap').value.trim();
        try {
            wrapSet(
                'wrap-gap',
                value && Number(value) !== 0
                    ? inchesOf(times(rational(ports.length(value)), { n: 1n, d: 72n }))
                    : null,
            );
        } catch (error) {
            report(shown(error));
        }
    });
    wrapForm.addEventListener(
        'change',
        (event) => clearDrafts([event.target as HTMLInputElement]),
        true,
    );
    wrapForm.addEventListener('submit', (event) => event.preventDefault());
    for (const [field, percent] of [
        ['rotation', false],
        ['skew', false],
        ['opacity', true],
    ] as const)
        groupInput(field).addEventListener('change', () => {
            const value = groupInput(field).value.trim();
            try {
                groupSet(field, value ? signedRatio(value, percent) : null);
            } catch (error) {
                report(shown(error));
            }
        });
    for (const field of ['clip', 'mask'] as const)
        $<HTMLSelectElement>('layers-group-' + field).addEventListener('change', (event) => {
            groupSet(field, (event.target as HTMLSelectElement).value || null);
        });
    $('layers-group-matrix').addEventListener('click', () => groupSet('matrix', null));
    $('layers-group-form').addEventListener('submit', (event) => event.preventDefault());

    /* A new document starts with no workspace state of the last one's. */
    function reset() {
        chosen.clear();
        hidden.clear();
        locked.clear();
        isolated = null;
        renderKey = '';
        report('');
    }
    return { render, blocked, report, reset };
}
