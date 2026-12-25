// The Crop tool's gestures: a drag inside the window moves the picture behind it, an edge handle
// moves that edge, a corner scales the window. Every commit is one checked crop of the image's
// group; Escape or a lost pointer leaves the source unchanged.
import {
    cropEdge,
    cropFrame,
    cropMove,
    cropScale,
    cropWorld,
    localSteps,
    objectKey,
    type CropFrame,
    type Matrix,
} from '../../edits/geometry';
import { refusal, say, shown } from '../../messages/say';
import type { PublishingChange, PublishingState } from '../../protocol';
import { cropView, type CropPart, type CropView } from './crop_view';
import type { Gestures, Installation, ObjectPress } from './installation';
import { captured } from './pointer';
import { carryPress, carryStarted, waitPress } from './waiting_press';
import { placesOf } from './page_places';

type Image = PublishingState['images'][number];
type Cropping = {
    inst: Installation;
    gestures: Gestures;
    image: Image;
    crop: CropFrame;
    world: Matrix | null;
    page: SVGSVGElement;
    view: CropView;
    active: CropPart | null;
};

/** Installs the Crop tool on the image the context holds. */
export function installCrop(inst: Installation, gestures: Gestures) {
    const graph = inst.context.graph;
    const target = inst.context.cropTarget;
    const row = graph.images.findIndex((image) => target && objectKey(image) === target);
    const image = row < 0 ? null : graph.images[row];
    if (!image) {
        inst.report(say('canvas.crop-needs-image'));
        return;
    }
    let crop: CropFrame;
    try {
        crop = cropFrame(graph, image);
    } catch (error) {
        inst.report(shown(error));
        return;
    }
    const world = cropWorld(graph, image);
    const view = cropView(inst, image, row, crop, world);
    const page = inst.pages[image.page]!;
    bindCrop({ inst, gestures, image, crop, world, page, view, active: null });
}

// A part's key among the installation's starts: the image's key and the part, found again by a
// press that waited on the same image of a publication on its way.
const partKey = (image: Image, part: CropPart) =>
    `${objectKey(image)}/${part.kind === 'inside' ? 'inside' : part.kind === 'edge' ? part.edge : part.corner}`;

function bindCrop(c: Cropping) {
    const { layer } = c.view;
    const signal = c.inst.signal;
    for (const part of c.view.parts.values())
        c.gestures.starts.set(partKey(c.image, part), (press) => taken(c, part, press));
    layer.addEventListener('pointerdown', (event) => press(c, event), { capture: true, signal });
    layer.addEventListener('pointermove', (event) => move(c, event), { signal });
    layer.addEventListener('pointerup', (event) => finish(c, event), { signal });
    for (const type of ['pointercancel', 'lostpointercapture'])
        layer.addEventListener(type, () => lost(c), { signal });
    // Escape ends the crop under way without a word: the person ended it.
    c.inst.context.root.addEventListener(
        'keydown',
        (event) => {
            if (event.key === 'Escape' && c.gestures.crop) settle(c);
        },
        { signal },
    );
}

function settle(c: Cropping) {
    c.gestures.crop = null;
    c.active = null;
    c.view.behind?.removeAttribute('transform');
    c.view.rest();
}

function lost(c: Cropping) {
    if (!c.gestures.crop) return;
    settle(c);
    c.inst.report(say('canvas.drag-interrupted'));
}

function press(c: Cropping, event: PointerEvent) {
    if (!event.isTrusted || event.button !== 0) return;
    const part = c.view.parts.get(event.target as Element);
    if (!part) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    // What the crop reads of the page's layout it reads now, before anything is drawn.
    placesOf(c.gestures).press(c.inst, c.page, event);
    // A read in flight refuses no press: the crop goes on, and its change waits the read out. A
    // publication on its way to the page is waited for: the press, or the drag made meanwhile, is
    // taken by the same image's part when it arrives.
    if (!c.inst.kept())
        return waitPress(c.gestures, c.inst, c.view.layer, partKey(c.image, part), event);
    begin(c, part, event.pointerId, event);
    // Carried, a page drawn anew while it runs takes it up where its pointer is
    // (waiting_press.ts `carryStarted`).
    if (c.gestures.crop)
        carryStarted(c.gestures, c.inst, c.view.layer, partKey(c.image, part), event, carrier(c));
}

/** The crop a press carries (waiting_press.ts `carryPress`). */
const carrier = (c: Cropping) => ({
    live: () => !!c.gestures.crop,
    move: (e: PointerEvent) => move(c, e),
    end: (e: PointerEvent) => finish(c, e),
    cancel: () => lost(c),
});

function begin(
    c: Cropping,
    part: CropPart,
    pointer: number,
    at: { clientX: number; clientY: number },
    carry?: () => void,
) {
    try {
        const p = pointOn(c, at);
        c.gestures.crop = { pointer, x: p.x, y: p.y };
        c.active = part;
        // A press taken still down is carried, whether or not the layer could take the pointer;
        // any other pointer the layer cannot capture was released.
        const held = captured(c.view.layer, pointer);
        if (carry) carry();
        else if (!held) settle(c);
    } catch (error) {
        settle(c);
        c.inst.report(shown(error));
    }
}

// A press that waited, taken by this installation's part: still down, the crop starts from it;
// released meanwhile, the drag it made is committed here.
function taken(c: Cropping, part: CropPart, press: ObjectPress) {
    if (c.gestures.crop) return c.inst.report(say('canvas.finish-gesture'));
    if (press.down) {
        // Its pointer is followed on the page and around it (waiting_press.ts `carryPress`).
        const carry = () => carryPress(c.gestures, c.view.layer.ownerDocument, press, carrier(c));
        const at = { clientX: press.x, clientY: press.y };
        return begin(c, part, press.pointer, at, carry);
    }
    if (!press.to) return;
    try {
        const from = pointOn(c, { clientX: press.x, clientY: press.y });
        const { dx, dy } = localSteps(
            c.world,
            from,
            pointOn(c, { clientX: press.to.x, clientY: press.to.y }),
        );
        if (!dx && !dy) return;
        c.inst.report('');
        void c.inst.ports.change(intention(c, part, dx, dy), c.inst.context);
    } catch (error) {
        c.inst.report(shown(error));
    }
}

function move(c: Cropping, event: PointerEvent) {
    const start = c.gestures.crop;
    if (!start || !c.active || start.pointer !== event.pointerId) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    try {
        const { dx, dy } = localSteps(c.world, start, pointOn(c, event));
        c.view.preview(c.active, dx, dy);
    } catch (error) {
        c.inst.report(shown(error));
    }
}

function finish(c: Cropping, event: PointerEvent) {
    const start = c.gestures.crop,
        part = c.active;
    if (!start || !part || start.pointer !== event.pointerId) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    let steps = { dx: 0, dy: 0 };
    try {
        steps = localSteps(c.world, start, pointOn(c, event));
    } catch (error) {
        c.inst.report(shown(error));
    }
    settle(c);
    if (c.view.layer.hasPointerCapture(event.pointerId))
        c.view.layer.releasePointerCapture(event.pointerId);
    if (!steps.dx && !steps.dy) return;
    try {
        if (!c.inst.kept()) throw refusal('editor.changed-meanwhile');
        c.inst.report('');
        void c.inst.ports.change(intention(c, part, steps.dx, steps.dy), c.inst.context);
    } catch (error) {
        c.inst.report(shown(error));
    }
}

/** Point `at` of the view on the image's page, in its inches, as the press read the page. */
const pointOn = (c: Cropping, at: { clientX: number; clientY: number }) =>
    placesOf(c.gestures).point(c.inst, c.page, at);

function intention(c: Cropping, part: CropPart, dx: number, dy: number): PublishingChange {
    return { ...cropped(c, part, dx, dy), given: 'dragged' };
}

function cropped(c: Cropping, part: CropPart, dx: number, dy: number) {
    if (part.kind === 'inside') return cropMove(c.image, c.crop, dx, dy);
    if (part.kind === 'edge') {
        const steps = part.edge === 'left' || part.edge === 'right' ? dx : dy;
        return cropEdge(c.image, c.crop, part.edge, steps);
    }
    return cropScale(c.image, c.crop, part.corner, dx);
}
