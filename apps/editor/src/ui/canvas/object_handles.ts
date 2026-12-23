// The select tool's handles: over every object it can move, a box to drag or nudge with the arrow
// keys, a corner to resize it, and on a text frame the outlet that draws its next threaded frame.
// The canvas contributes only exact displacements; the session's checked command owns the source.
import { resizeBox, type BoxDrag } from '../../edits/box_resize';
import { previewPlacement } from './placement_preview';
import { pageGrips } from './box_grips';
import {
    matrixAttribute,
    objectKey,
    paintedSource,
    worldOf,
    type Matrix,
} from '../../edits/geometry';
import {
    gestureRelationships,
    objectChange,
    type CanvasChoice,
    type CanvasFrame,
    type CanvasObject,
} from '../../edits/object_change';
import { enteredGroups, isGroup, pressable } from '../../edits/group_choice';
import { refusal, shown } from '../../messages/say';
import type { ExactInches, PublishingState } from '../../protocol';
import type { Gestures, Installation } from './installation';
import { turnHandle } from './turn_handle';
import { bindObject } from './object_gestures';
import { takeNudge } from './object_keys';
import { paintedExtent, paintedImage, paintedOutline } from './painted';
import { focusStroke, inchesOf, setAttributes } from './svg';
import { pageExtent, type Extent } from '../../edits/on_page';
import { carriedOutline } from './page_drop';
import { outlineShown, pageReach, thin } from './quiet_handle';
import { outlet } from './frame_outlet';
import { keepHandle, pageGroups, type Member } from './group_handles';

/** The handles of one installation and what their gestures do. */
export interface Handles {
    inst: Installation;
    gestures: Gestures;
    /** The Text tool's handles (installHandles). */
    reach: boolean;
    groups: Map<string, SVGGElement>;
    /** The node of what each handle chooses, by its key, and what it chooses by its node: an
     * object, or a group whole (group_handles.ts). */
    nodes: Map<string, number>;
    byNode: Map<number, CanvasChoice>;
    /** The groups whose handles are not drawn: the objects they hold are pressed as they are. */
    closed: number[];
    turn: ReturnType<typeof turnHandle>;
    sides: ReturnType<typeof pageGrips>;
    mount: Map<string, () => ReturnType<typeof turnHandle>>;
    /** Each object's bounds on its page, by its key, which a move keeps on it (on_page.ts). */
    extents: Map<string, Extent>;
    /** Selects an object or a group, on the canvas and in the workspace; a group's settles once
     * the workspace has it (`CanvasPorts['select']`). */
    choose(object: CanvasChoice): void | Promise<boolean>;
    /** Sends the change moving or resizing an object (moving it onto page `page`, by its index),
     * or asks first when it would replace a relationship. */
    publish(
        object: CanvasChoice,
        dx: number,
        dy: number,
        resize: boolean,
        box?: BoxDrag,
        page?: number,
    ): Promise<boolean> | undefined;
    /** The outline of an object carried onto another page (page_drop.ts). */
    carried: ReturnType<typeof carriedOutline>;
}
export type Box = { x: number; y: number; width: number; height: number; shift: number[] };

const SELECTED = '#a64406',
    UNSELECTED = '#2254a2';

/** Draws a handle over every object the select tool can move, and over each group holding them,
 * in page and paint order; null when an object's page is not drawn. Generated flow body frames are
 * derived: no handles, only flow edits. Hidden and locked layers are workspace state: no handle,
 * no accidental drag. With `reach`, the Text tool's: no frame's, whose text is the tool's own, and
 * each shape's pressed on its paint alone until it is chosen (quiet_handle.ts). */
export function installHandles(inst: Installation, gestures: Gestures, reach = false) {
    const { all, objects } = movable(inst, reach);
    if (objects.some((object) => !inst.pages[object.page])) return null;
    const handles: Handles = {
        inst,
        gestures,
        reach,
        groups: new Map(),
        nodes: new Map(),
        byNode: new Map(),
        closed: [],
        turn: null,
        sides: null,
        mount: new Map(),
        extents: new Map(),
        choose: (object) => choose(handles, object),
        publish: (object, dx, dy, resize, box, page) =>
            publish(handles, object, dx, dy, resize, box, page),
        carried: carriedOutline(inst, SELECTED),
    };
    const groups = pageGroups(handles, objects, all);
    const members: Member[] = [];
    for (const object of objects) {
        groups.before(object);
        members.push(objectHandle(handles, object));
    }
    groups.draw(members);
    showChosen(handles, inst.context.chosen ?? []);
    return {
        groups: handles.groups,
        takeNudge: () => takeNudge(handles, [...objects, ...handles.byNode.values()]),
        follow: (key: string, rows: readonly string[]) => mark(handles, key, rows),
    };
}

/** The objects the select tool (with `reach`, the Text tool) could move, and of them those it
 * draws handles for, in page and paint order. */
function movable(inst: Installation, reach: boolean) {
    const { graph } = inst.context;
    const all: CanvasObject[] = [
        ...graph.frames.filter((frame) => !frame.generated && !reach),
        ...graph.graphics,
        ...graph.images,
    ];
    const objects = all
        .filter((object) => !inst.ports.layerBlocked?.(objectKey(object)))
        .sort((a, b) => a.page - b.page || a.paint - b.paint);
    return { all, objects };
}

function choose(h: Handles, object: CanvasChoice) {
    mark(h, objectKey(object), []);
    return h.inst.ports.select(object);
}

/** The object `key` names drawn chosen, its grips mounted, those chosen with it (`rows`) too. */
function mark(h: Handles, at: string, rows: readonly string[] = h.inst.context.chosen ?? []) {
    const key = h.groups.has(at) ? at : '';
    if (key !== h.gestures.selected) {
        h.turn?.grip.remove();
        h.sides?.remove();
        h.sides = null;
        h.turn = h.mount.get(key)?.() ?? null;
        h.gestures.selected = key;
    }
    showChosen(h, rows);
}

/** Draws the object chosen and those chosen with it (`rows`) chosen, and shows the handles a press
 * takes: inside the groups holding what is chosen, those of what they hold, else each group's
 * whole (edits/group_choice.ts); a chosen one always. */
function showChosen(h: Handles, rows: readonly string[]) {
    const { graph } = h.inst.context;
    const key = h.gestures.selected;
    const entered = [...enteredGroups(graph, key ? [key] : rows), ...h.closed];
    for (const [id, layer] of h.groups) {
        const chosen = id === key || rows.includes(id);
        const node = h.nodes.get(id);
        const shown = chosen || node === undefined || pressable(graph, node, entered);
        layer.style.display = shown ? '' : 'none';
        layer.setAttribute('aria-pressed', String(chosen));
        layer.setAttribute('stroke', chosen ? SELECTED : UNSELECTED);
        outlineShown(layer);
    }
}

function publish(
    h: Handles,
    object: CanvasChoice,
    dx: number,
    dy: number,
    resize: boolean,
    box?: BoxDrag,
    page = object.page,
) {
    const { inst } = h;
    const { context, ports } = inst;
    try {
        if (!inst.kept()) throw refusal('canvas.select-again');
        const change =
            box && !isGroup(object)
                ? resizeBox(context.graph, object, box)
                : {
                      intention: objectChange(object, context.graph, dx, dy, resize, page),
                      bound: gestureRelationships(object, context.graph, dx, dy, resize),
                  };
        if (!change) return;
        const { intention, bound } = change;
        if (context.root.activeElement === h.groups.get(objectKey(object)))
            h.gestures.focusFrame = objectKey(object);
        inst.report('');

        if (bound.length && ports.relationship) ports.relationship(bound, intention, context);
        else return ports.change(intention, context);
    } catch (error) {
        inst.report(shown(error));
    }
}

/** The object's dashed outline, which moves it, and its corner, which resizes it. */
function outlineRects(rect: SVGRectElement, handle: SVGRectElement, key: string) {
    setAttributes(rect, {
        fill: 'transparent',
        'stroke-width': '0.015625',
        'stroke-dasharray': '.06 .03',
    });
    rect.style.cursor = 'move';
    setAttributes(handle, { width: '.1', height: '.1', fill: '#fff', 'stroke-width': '.015625' });
    handle.dataset.publishingResize = key;
    handle.style.cursor = 'nwse-resize';
}

function objectHandle(h: Handles, object: CanvasObject): Member {
    const { inst } = h;
    const page = inst.pages[object.page]!;
    const key = objectKey(object);
    const layer = inst.svg('g'),
        rect = inst.svg('rect'),
        handle = inst.svg('rect');
    layer.dataset.publishingObject = key;
    if ('story' in object) layer.dataset.publishingFrame = object.id;
    const kind = 'story' in object ? 'Text frame' : 'shape' in object ? object.shape : 'Image';
    setAttributes(layer, {
        role: 'button',
        tabindex: '0',
        'aria-label': `${kind}${object.id ? ' ' + object.id : ''}. Arrows move; Alt+arrows resize; Shift uses one eighth inch.`,
        'aria-pressed': String(key === h.gestures.selected),
        stroke: key === h.gestures.selected ? SELECTED : UNSELECTED,
    });
    layer.style.touchAction = 'none';
    const quiet = !('story' in object);
    if (!quiet) focusStroke(layer, rect);
    const world = worldOf(inst.context.graph, object.node);
    if (world) layer.setAttribute('transform', matrixAttribute(world));
    const box = objectBox(inst.context.graph, page, object);
    h.extents.set(key, extentOf(box, world));
    outlineRects(rect, handle, key);
    layer.append(rect, handle);
    if ('story' in object && inst.ports.action) layer.append(outlet(h, object, box, SELECTED));
    page.append(layer);
    inst.add(layer);
    keepHandle(h, object, layer);
    // A shape or picture is quiet; a line has a stroke along it in place of a box.
    const reached = quiet ? pageReach(inst, object, layer, rect, h.reach) : null;
    if (quiet) thin(rect);
    const place = drawer(object, box, rect, handle, reached?.lines ?? []);
    place();
    const mount = () => {
        h.sides = pageGrips(inst, object, layer, box, rect, handle);
        return turnHandle(inst, object, layer, world, box);
    };
    h.mount.set(key, mount);
    if (key === h.gestures.selected) h.turn = mount();
    const current = () => (key === h.gestures.selected ? h.turn : null);
    const sides = () => (key === h.gestures.selected ? h.sides : null);
    bindObject(h, {
        object,
        page,
        layer,
        rect,
        handle,
        world,
        draw: resetTurn(layer, world, place, current, sides),
        ...(reached && h.reach ? { owns: reached.owns } : {}),
        preview: previewPlacement(inst, object),
        get turn() {
            return current();
        },
    });
    return { object, box, world };
}

/** A box's bounds on its page, where its handle draws it. */
const extentOf = (box: Box, world: Matrix | null) =>
    pageExtent(
        {
            x: box.x + box.shift[0]!,
            y: box.y + box.shift[1]!,
            width: box.width,
            height: box.height,
        },
        world,
    );

// A cancelled drag and a committed drag both drop the transient rotation.
function resetTurn(
    layer: SVGGElement,
    world: ReturnType<typeof worldOf>,
    place: ReturnType<typeof drawer>,
    current: () => Handles['turn'],
    sides: () => Handles['sides'],
) {
    return (dx = 0, dy = 0, resize = false, drag?: BoxDrag) => {
        const turn = current();
        if (turn) {
            if (world) layer.setAttribute('transform', matrixAttribute(world));
            else layer.removeAttribute('transform');
            turn.grip.setAttribute('visibility', !dx && !dy ? 'visible' : 'hidden');
        }
        const handles = sides();
        if (handles)
            handles.draw(
                drag ?? {
                    grip: { across: 0, down: 0 },
                    centred: false,
                    proportional: false,
                    dx,
                    dy,
                },
            );
        else place(dx, dy, resize);
    };
}

// What native painted for an image, a shape or a path, Q31.32 inches.
function paintedBox(graph: PublishingState, page: SVGSVGElement, object: CanvasObject) {
    if ('digest' in object)
        return paintedImage(page, paintedSource(graph, 'image', graph.images.indexOf(object)))
            ?.visible;
    if (!('shape' in object) || (object.shape !== 'shape' && object.shape !== 'path')) return null;
    const source = paintedSource(graph, 'graphic', graph.graphics.indexOf(object));
    return object.shape === 'shape' ? paintedExtent(page, source) : paintedOutline(page, source);
}

// Selection and handles use the visible box in local coordinates, under the matrix. Native paint
// supplies what authored values do not state.
function objectBox(graph: PublishingState, page: SVGSVGElement, object: CanvasObject): Box {
    const tuple = paintedBox(graph, page, object);
    const q32 = (value: bigint) => Number(value) / 4294967296;
    const lengths = object.lengths as (ExactInches | null)[];
    const [x, y, width, height] = tuple
        ? [q32(tuple[0]!), q32(tuple[1]!), q32(tuple[2]! - tuple[0]!), q32(tuple[3]! - tuple[1]!)]
        : lengths.map((q, i) =>
              inchesOf(q ?? lengths[i === 3 ? 2 : 3] ?? { numerator: '1', denominator: '1' }),
          );
    // A shaped or path frame's box is its outline's bounds, from that far past x and y.
    const shift =
        'story' in object && object.frameShape
            ? object.frameShape.offset.map((v) => Number(BigInt(v)) / 4294967296)
            : [0, 0];
    return { x: x!, y: y!, width: width!, height: height!, shift };
}

// Draws the box, moved or resized by (dx, dy) sixty-fourths of an inch while a gesture runs. A
// line's box stands a little past both ends.
function drawer(
    object: CanvasObject,
    box: Box,
    rect: SVGRectElement,
    handle: SVGRectElement,
    lines: SVGPathElement[],
) {
    const line = 'shape' in object && object.shape === 'line';
    return (dx = 0, dy = 0, resize = false) => {
        const left = box.x + box.shift[0]! + (resize ? 0 : dx / 64),
            top = box.y + box.shift[1]! + (resize ? 0 : dy / 64);
        const w = box.width + (resize ? dx / 64 : 0),
            h = box.height + (resize ? dy / 64 : 0);
        setAttributes(
            rect,
            line
                ? {
                      x: Math.min(left, left + w) - 0.05,
                      y: Math.min(top, top + h) - 0.05,
                      width: Math.abs(w) + 0.1,
                      height: Math.abs(h) + 0.1,
                  }
                : { x: left, y: top, width: w, height: h },
        );
        setAttributes(handle, { x: left + w - 0.05, y: top + h - 0.05 });
        for (const path of lines) path.setAttribute('d', `M${left} ${top}L${left + w} ${top + h}`);
    };
}
