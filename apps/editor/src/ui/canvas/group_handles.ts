// The handles of groups on their page (EDITOR_APP "Groups on the page"): a press on anything a
// group holds chooses the group and drags it whole, as InDesign does; a double click goes into it,
// where a press chooses what it holds and Escape chooses it again (edits/group_choice.ts). Its
// outline is the bounds of all it holds, whose paint follows the drag; the release translates it
// once, as Layers' Move By writes it, and a quarter inch of it stays on its page (on_page.ts). With
// the Text tool it takes a press on its objects' paint alone until it is chosen (quiet_handle.ts).
// The handles of what a group holds stand drawn beside it, shown while a press chooses them.
import { matrixAttribute, objectKey, type Matrix } from '../../edits/geometry';
import { goneInto, groupsHolding, type CanvasGroup } from '../../edits/group_choice';
import type { CanvasChoice, CanvasObject } from '../../edits/object_change';
import { union } from '../../edits/on_page';
import { pageDragPaint } from './drag_paint';
import { bindObject } from './object_gestures';
import type { Box, Handles } from './object_handles';
import { paintHits, paintOf, quietOutline, textOwns, thin } from './quiet_handle';
import { setAttributes } from './svg';

/** An object a group holds, as its own handle draws it: its box under its matrix. */
export type Member = { object: CanvasObject; box: Box; world: Matrix | null };

/** The groups to draw handles for among `objects`, the handles drawn in paint order, of `all` the
 * installation could draw: none for a group holding one of `all` that is not drawn (a hidden or
 * locked object), whose objects are pressed as they are. `before(object)` stands the layers of the
 * groups whose first object it is just before its own, outermost first; `draw` draws them once
 * all they hold is drawn. */
export function pageGroups(h: Handles, objects: CanvasObject[], all: CanvasObject[]) {
    const { graph } = h.inst.context;
    const drawn = new Set(objects);
    const layers = new Map<number, SVGGElement>();
    for (const object of all)
        if (!drawn.has(object) && object.node !== null)
            h.closed.push(...groupsHolding(graph, object.node));
    const open = (object: CanvasObject) =>
        object.node === null
            ? []
            : groupsHolding(graph, object.node).filter((group) => !h.closed.includes(group));
    return {
        before(object: CanvasObject) {
            for (const node of open(object).reverse()) {
                if (layers.has(node)) continue;
                const layer = h.inst.svg('g');
                h.inst.pages[object.page]!.append(layer);
                h.inst.add(layer);
                layers.set(node, layer);
            }
        },
        draw(members: Member[]) {
            const held = new Map<number, Member[]>();
            for (const member of members)
                for (const node of open(member.object))
                    held.set(node, [...(held.get(node) ?? []), member]);
            for (const [node, layer] of layers) {
                const page = held.get(node)![0]!.object.page;
                const group: CanvasGroup = { kind: 'group', id: graph.nodes[node]!.id, node, page };
                drawGroup(h, group, layer, held.get(node)!);
            }
        },
    };
}

function drawGroup(h: Handles, group: CanvasGroup, layer: SVGGElement, members: Member[]) {
    const { inst } = h;
    const key = objectKey(group);
    layer.dataset.publishingObject = key;
    layer.dataset.publishingGroup = '';
    setAttributes(layer, {
        role: 'button',
        tabindex: '0',
        'aria-label': `Group${group.id ? ' ' + group.id : ''}. Arrows move it; Shift uses one eighth inch; a double click goes inside.`,
    });
    Object.assign(layer.style, { touchAction: 'none', cursor: 'move' });
    const extent = members.map((m) => h.extents.get(objectKey(m.object))!).reduce(union);
    h.extents.set(key, extent);
    const rect = inst.svg('rect');
    rect.dataset.outline = '';
    setAttributes(rect, { fill: 'transparent', 'pointer-events': 'none' });
    thin(rect);
    layer.append(...members.flatMap((m) => memberHits(h, layer, m)), rect);
    if (h.reach) layer.dataset.reach = 'paint';
    const paint = Math.min(...members.map((m) => m.object.paint));
    const owns = textOwns(inst, group.page, layer, paint);
    quietOutline(layer, inst.signal, h.reach ? owns : undefined);
    keepHandle(h, group, layer);
    // What it holds is painted where the drag takes it; a frame's text stays, its outline moving.
    const paints = members.map((m) => pageDragPaint(inst, m.object, layer, extent));
    const draw = (dx = 0, dy = 0) => {
        const at = { ...extent, x: extent.x + dx / 64, y: extent.y + dy / 64 };
        setAttributes(rect, at);
        for (const moved of paints) moved(dx || dy ? at : undefined);
    };
    draw();
    bindObject(h, {
        object: group,
        page: inst.pages[group.page]!,
        layer,
        rect,
        world: null,
        turn: null,
        preview: undefined,
        draw,
        open: (event) => goInside(h, group, layer, event),
        ...(h.reach ? { owns } : {}),
    });
}

/** Where `m` takes a press for its group: its box under its matrix, a line along its run four
 * pixels either side, or with the Text tool its paint, where it has one. */
function memberHits(h: Handles, layer: SVGGElement, m: Member) {
    const { inst } = h;
    const line = 'shape' in m.object && m.object.shape === 'line';
    const painted = h.reach && !line ? paintHits(inst, layer, paintOf(inst, m.object)) : null;
    const node = String(m.object.node);
    if (painted) {
        for (const hit of painted) hit.dataset.member = node;
        return painted;
    }
    const { width, height } = m.box;
    const [x, y] = [m.box.x + m.box.shift[0]!, m.box.y + m.box.shift[1]!];
    const hit = inst.svg(line ? 'path' : 'rect');
    if (line) {
        const d = `M${x} ${y}L${x + width} ${y + height}`;
        setAttributes(hit, { d, fill: 'none', stroke: 'transparent' });
        hit.dataset.hit = 'wide';
    } else setAttributes(hit, { x, y, width, height, fill: 'transparent' });
    if (m.world) hit.setAttribute('transform', matrixAttribute(m.world));
    hit.dataset.member = node;
    return [hit];
}

/** Keeps `layer` as the handle of `chosen`, an object or a group, which a press on it chooses. */
export function keepHandle(h: Handles, chosen: CanvasChoice, layer: SVGGElement) {
    const key = objectKey(chosen);
    h.groups.set(key, layer);
    if (chosen.node === null) return;
    h.nodes.set(key, chosen.node);
    h.byNode.set(chosen.node, chosen);
}

/** A double click on the group's handle: what it holds under the pointer chosen, a group within it
 * whole, its handle given the keyboard. */
function goInside(h: Handles, group: CanvasGroup, layer: SVGGElement, event: MouseEvent) {
    if (h.gestures.drag || !h.inst.kept()) return;
    const under = layer.ownerDocument
        .elementsFromPoint(event.clientX, event.clientY)
        .map((element) => element.closest('[data-member]'))
        .find((hit) => hit && layer.contains(hit));
    const node = Number(under?.getAttribute('data-member'));
    const next = under ? h.byNode.get(goneInto(h.inst.context.graph, group.node, node)) : null;
    if (!next) return;
    h.choose(next);
    h.groups.get(objectKey(next))?.focus({ preventScroll: true });
}
