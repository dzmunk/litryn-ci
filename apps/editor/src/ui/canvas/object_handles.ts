// The select tool's handles: over every object it can move, a box to drag or nudge with the arrow
// keys, a corner to resize it, and on a text frame the outlet that draws its next threaded frame.
// The canvas contributes only exact displacements; the session's checked command owns the source.
import { resizeBox, type BoxDrag } from '../../edits/box_resize';
import { previewPlacement } from './placement_preview';
import { pageGrips } from './box_grips';
import {
    matrixAttribute,
    objectKey,
    ordinalShape,
    paintedSource,
    worldOf,
} from '../../edits/geometry';
import {
    gestureRelationships,
    objectChange,
    type CanvasFrame,
    type CanvasObject,
} from '../../edits/object_change';
import { refusal, say, shown } from '../../messages/say';
import type { ExactInches, PublishingState } from '../../protocol';
import type { Gestures, Installation } from './installation';
import { turnHandle } from './turn_handle';
import { bindObject } from './object_gestures';
import { paintedExtent, paintedImage, paintedOutline } from './painted';
import { focusStroke, inchesOf, setAttributes } from './svg';

/** The handles of one installation and what their gestures do. */
export interface Handles {
    inst: Installation;
    gestures: Gestures;
    groups: Map<string, SVGGElement>;
    turn: ReturnType<typeof turnHandle>;
    sides: ReturnType<typeof pageGrips>;
    mount: Map<string, () => ReturnType<typeof turnHandle>>;
    /** Selects an object, on the canvas and in the workspace. */
    choose(object: CanvasObject): void;
    /** Sends the change moving or resizing an object, or asks first when it would replace a
     * relationship. */
    publish(
        object: CanvasObject,
        dx: number,
        dy: number,
        resize: boolean,
        box?: BoxDrag,
    ): Promise<void> | undefined;
}
export type Box = { x: number; y: number; width: number; height: number; shift: number[] };

const SELECTED = '#a64406',
    UNSELECTED = '#2254a2';

/** Draws a handle over every object the select tool can move, in page and paint order; null when
 * an object's page is not drawn. Generated flow body frames are derived: no handles, only flow
 * edits. Hidden and locked layers are workspace state: no handle, no accidental drag. */
export function installHandles(inst: Installation, gestures: Gestures) {
    const graph = inst.context.graph;
    const objects: CanvasObject[] = [
        ...graph.frames.filter((frame) => !frame.generated),
        ...graph.graphics,
        ...graph.images,
    ]
        .filter((object) => !inst.ports.layerBlocked?.(objectKey(object)))
        .sort((a, b) => a.page - b.page || a.paint - b.paint);
    if (objects.some((object) => !inst.pages[object.page])) return null;
    const handles: Handles = {
        inst,
        gestures,
        groups: new Map(),
        turn: null,
        sides: null,
        mount: new Map(),
        choose: (object) => choose(handles, object),
        publish: (object, dx, dy, resize, box) => publish(handles, object, dx, dy, resize, box),
    };
    for (const object of objects) objectHandle(handles, object);
    return {
        groups: handles.groups,
        takeNudge: () => takeNudge(handles, objects),
        follow: (key: string, rows: readonly string[]) => mark(handles, key, rows),
    };
}

// Never send a change from the retired handle. Only a fresh, still focused handle
// of the same selection and source can take this key, after installation restores focus.
function takeNudge(h: Handles, objects: CanvasObject[]) {
    const { gestures, inst } = h;
    const key = gestures.nudge;
    if (!key) return;
    queueMicrotask(() => {
        // A second installation may already be replacing this one (for example,
        // new in-text handles). Leave the key for that installation.
        if (gestures.nudge !== key || inst.signal.aborted || !inst.kept()) return;
        delete gestures.nudge;
        const { context } = inst;
        if (
            context.graph.outcome !== 0 ||
            key.document !== context.document ||
            key.revision !== context.revision ||
            key.publication !== context.key ||
            key.owners !== ordinalShape(context.graph) ||
            key.target !== context.selected ||
            key.target !== gestures.selected ||
            gestures.waiting ||
            gestures.drag
        )
            return;
        const layer = h.groups.get(key.target);
        const host = context.root.defaultView?.frameElement;
        if (
            !layer ||
            context.root.activeElement !== layer ||
            !host ||
            host.ownerDocument.activeElement !== host
        )
            return;
        const object = objects.find((o) => objectKey(o) === key.target);
        if (object) h.publish(object, key.dx, key.dy, key.resize);
    });
}

function choose(h: Handles, object: CanvasObject) {
    mark(h, objectKey(object), []);
    h.inst.ports.select(object);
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
    for (const [id, group] of h.groups) {
        const chosen = id === h.gestures.selected || rows.includes(id);
        group.setAttribute('aria-pressed', String(chosen));
        group.setAttribute('stroke', chosen ? SELECTED : UNSELECTED);
        outlineShown(group);
    }
}

function publish(
    h: Handles,
    object: CanvasObject,
    dx: number,
    dy: number,
    resize: boolean,
    box?: BoxDrag,
) {
    const { inst } = h;
    const { context, ports } = inst;
    try {
        if (!inst.kept()) throw refusal('canvas.select-again');
        const change = box
            ? resizeBox(context.graph, object, box)
            : {
                  intention: objectChange(object, context.graph, dx, dy, resize),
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

/** Whether `layer`'s outline shows: always for a text frame; for another object while it is
 * chosen, focused or `pointed` at. */
function outlineShown(layer: SVGGElement, pointed = false) {
    const rect = layer.querySelector('rect');
    if (!rect || layer.dataset.publishingQuiet === undefined) return;
    const shown =
        pointed ||
        layer.getAttribute('aria-pressed') === 'true' ||
        layer.ownerDocument.activeElement === layer;
    rect.setAttribute('stroke-opacity', shown ? '1' : '0');
    layer
        .querySelector('[data-publishing-resize]')
        ?.setAttribute('visibility', shown ? 'visible' : 'hidden');
    rect.toggleAttribute('stroke-dasharray', false);
    if (!shown) rect.setAttribute('stroke-dasharray', '.06 .03');
}

/** A shape or picture shows its outline only when chosen, pointed at or focused, as in Figma and
 * Canva; a text frame's edge always shows, the one sign of an empty frame. */
function quietOutline(layer: SVGGElement, signal: AbortSignal) {
    layer.dataset.publishingQuiet = '';
    for (const type of ['pointerenter', 'pointerleave', 'focus', 'blur'])
        layer.addEventListener(type, () => outlineShown(layer, type === 'pointerenter'), {
            signal,
        });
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

function objectHandle(h: Handles, object: CanvasObject) {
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
    focusStroke(layer, rect);
    if (!('story' in object)) quietOutline(layer, inst.signal);
    const world = worldOf(inst.context.graph, object.node);
    if (world) layer.setAttribute('transform', matrixAttribute(world));
    const box = objectBox(inst.context.graph, page, object);
    outlineRects(rect, handle, key);
    layer.append(rect, handle);
    outlineShown(layer);
    if ('story' in object && inst.ports.action) layer.append(outlet(h, object, box));
    page.append(layer);
    inst.add(layer);
    h.groups.set(key, layer);
    const place = drawer(object, box, rect, handle);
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
        preview: previewPlacement(inst, object),
        get turn() {
            return current();
        },
    });
}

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
function drawer(object: CanvasObject, box: Box, rect: SVGRectElement, handle: SVGRectElement) {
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
    };
}

function outlet(h: Handles, frame: CanvasFrame, box: Box) {
    const { inst } = h;
    const outlet = inst.svg('rect');
    setAttributes(outlet, {
        x: box.x + box.width - 0.14,
        y: box.y + box.height / 2,
        width: '.14',
        height: '.14',
        fill: '#315cc7',
        'stroke-width': '.01',
        role: 'button',
        tabindex: '0',
        'aria-label': 'Draw next threaded frame',
    });
    outlet.dataset.publishingOutlet = frame.id;
    outlet.style.outline = 'none';
    outlet.addEventListener('focus', () =>
        setAttributes(outlet, { stroke: SELECTED, 'stroke-width': '.03' }),
    );
    outlet.addEventListener('blur', () => outlet.setAttribute('stroke-width', '.01'));
    const thread = () => {
        h.choose(frame);
        inst.ports.action?.('thread', frame, inst.context);
    };
    outlet.addEventListener(
        'pointerdown',
        (event) => {
            event.preventDefault();
            event.stopImmediatePropagation();
            if (!event.isTrusted) return;
            if (inst.current()) thread();
            else inst.report(say('editor.still-updating'));
        },
        { capture: true, signal: inst.signal },
    );
    outlet.addEventListener(
        'keydown',
        (event) => {
            if (!event.isTrusted || !['Enter', ' '].includes(event.key) || !inst.current()) return;
            event.preventDefault();
            event.stopImmediatePropagation();
            thread();
        },
        { signal: inst.signal },
    );
    return outlet;
}
