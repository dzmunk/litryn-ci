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
import type { Gestures, Installation } from './installation';
import { pagePoint } from './svg';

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

function bindCrop(c: Cropping) {
    const { layer } = c.view;
    const signal = c.inst.signal;
    layer.addEventListener('pointerdown', (event) => press(c, event), { capture: true, signal });
    layer.addEventListener('pointermove', (event) => move(c, event), { signal });
    layer.addEventListener('pointerup', (event) => finish(c, event), { signal });
    for (const type of ['pointercancel', 'lostpointercapture'])
        layer.addEventListener(type, () => c.gestures.crop && interrupted(c), { signal });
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

function interrupted(c: Cropping) {
    settle(c);
    c.inst.report(say('canvas.drag-interrupted'));
}

function press(c: Cropping, event: PointerEvent) {
    if (!event.isTrusted || event.button !== 0) return;
    const part = c.view.parts.get(event.target as Element);
    if (!part) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    // A read in flight refuses no press: the crop goes on, and its change waits the read out.
    if (!c.inst.kept()) {
        c.inst.report(say('editor.still-updating'));
        return;
    }
    try {
        const p = pagePoint(c.page, event);
        c.gestures.crop = { pointer: event.pointerId, x: p.x, y: p.y };
        c.active = part;
        c.view.layer.setPointerCapture(event.pointerId);
    } catch (error) {
        c.gestures.crop = null;
        c.inst.report(shown(error));
    }
}

function move(c: Cropping, event: PointerEvent) {
    const start = c.gestures.crop;
    if (!start || !c.active || start.pointer !== event.pointerId) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    try {
        const { dx, dy } = localSteps(c.world, start, pagePoint(c.page, event));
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
        steps = localSteps(c.world, start, pagePoint(c.page, event));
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

function intention(c: Cropping, part: CropPart, dx: number, dy: number): PublishingChange {
    if (part.kind === 'inside') return cropMove(c.image, c.crop, dx, dy);
    if (part.kind === 'edge') {
        const steps = part.edge === 'left' || part.edge === 'right' ? dx : dy;
        return cropEdge(c.image, c.crop, part.edge, steps);
    }
    return cropScale(c.image, c.crop, part.corner, dx);
}
