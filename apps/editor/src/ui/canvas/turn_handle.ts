// The pointer moves in the parent of the group that will turn. Its own
// scale, skew and fit are inside the rotation. Native sets the exact pivot.
import {
    contentOf,
    matrixAttribute,
    objectKey,
    toLocal,
    worldOf,
    type Matrix,
} from '../../edits/geometry';
import { transformTarget, type CanvasObject } from '../../edits/object_change';
import { rotationEdit } from '../../edits/object_transform';
import { refusal } from '../../messages/say';
import type { Box } from './object_handles';
import type { Installation } from './installation';
import { inchesOf, setAttributes, setStyle } from './svg';

type Point = { x: number; y: number };

export function degreesBetween(center: Point, from: Point, to: Point, snap: boolean) {
    const x = from.x - center.x,
        y = from.y - center.y;
    const u = to.x - center.x,
        v = to.y - center.y;
    if ((!x && !y) || (!u && !v)) return 0;
    const degrees = (Math.atan2(y * u - x * v, x * u + y * v) * 180) / Math.PI;
    const step = snap ? 15 : 1;
    return Math.round(degrees / step) * step;
}

const matrix = (m: Matrix | null) =>
    m ? new DOMMatrix([m.a, m.b, m.c, m.d, m.e, m.f]) : new DOMMatrix();

function addGrip(inst: Installation, layer: SVGGElement, key: string, box: Box) {
    const grip = inst.take(layer, 'turn', 'circle');
    setAttributes(grip, {
        cx: box.x + box.shift[0] + box.width / 2,
        cy: box.y + box.shift[1] - 0.22,
        r: 0.07,
        fill: '#fff',
        stroke: 'currentColor',
        'stroke-width': 0.02,
        'data-publishing-turn': key,
    });
    setStyle(grip, { cursor: 'grab' });
    return grip;
}

export function turnHandle(
    inst: Installation,
    object: CanvasObject,
    layer: SVGGElement,
    world: Matrix | null,
    box: Box,
) {
    const { graph } = inst.context;
    if (object.node === null || !graph.nodes?.[object.node]?.values) return null;
    const target = transformTarget(graph, object.node);
    if (!target) return null;
    const owner = target.group ?? target.node;
    const values = owner.values;
    if (!values || owner.effects.matrix || (!target.group && owner.layer !== null)) return null;
    const key = objectKey(object);
    const grip = addGrip(inst, layer, key, box);
    const x = box.x + box.shift[0] + box.width / 2,
        top = box.y + box.shift[1];
    const parent = contentOf(graph, owner.parent);
    // A fitted group turns about its own box. An existing transform with
    // no written origin keeps the implicit local (0,0).
    const pivot = () => {
        let local = { x, y: top + box.height / 2 };
        if (values.origin) local = { x: inchesOf(values.origin[0]), y: inchesOf(values.origin[1]) };
        else if (values.rotation || values.scale || values.skew) local = { x: 0, y: 0 };
        else if (values.box)
            local = { x: inchesOf(values.box[0]) / 2, y: inchesOf(values.box[1]) / 2 };
        const page = matrix(
            target.group ? worldOf(graph, target.node.parent) : world,
        ).transformPoint(local);
        return toLocal(parent, page.x, page.y);
    };
    return {
        grip,
        preview(from: Point, to: Point, snap: boolean) {
            const center = pivot();
            const angle = degreesBetween(
                center,
                toLocal(parent, from.x, from.y),
                toLocal(parent, to.x, to.y),
                snap,
            );
            showTurn(layer, parent, world, center, angle);
            return angle;
        },
        commit(angle: number) {
            if (!inst.kept()) throw refusal('canvas.select-again');
            void inst.ports.change(
                {
                    kind: 'page-tree',
                    action: 'transform',
                    ids: [key],
                    ...rotationEdit(values.rotation, angle),
                },
                inst.context,
            );
        },
    };
}

function showTurn(
    layer: SVGGElement,
    parent: Matrix | null,
    world: Matrix | null,
    center: Point,
    angle: number,
) {
    const base = matrix(parent);
    const m = base
        .translate(center.x, center.y)
        .rotate(-angle)
        .translate(-center.x, -center.y)
        .multiply(base.inverse())
        .multiply(matrix(world));
    setAttributes(layer, { transform: matrixAttribute(m) });
}
