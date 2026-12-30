import { test } from 'node:test';
import assert from 'node:assert/strict';
import { STEPS } from '../../edits/geometry';
import {
    GRIPS,
    dragWord,
    draggedBox,
    draggedRun,
    freeMode,
    gripsOf,
    sentDisplacement,
    vanishedBox,
    vanishedRun,
    type FreeDrag,
} from './free_drag';

const box = { x: 1, y: 2, width: 2, height: 1 };
const grip = (name: string) => GRIPS.find((g) => g.name === name)!;
const drag = (name: string, dx: number, dy: number, more: Partial<FreeDrag> = {}): FreeDrag => ({
    grip: grip(name),
    centred: false,
    proportional: false,
    dx: dx * STEPS,
    dy: dy * STEPS,
    ...more,
});

test('the mode follows the command: a line by its ends, an image or a use by one length', () => {
    assert.equal(freeMode('move', 'path'), 'move');
    assert.equal(freeMode('size', 'rectangle'), 'size');
    assert.equal(freeMode('size', 'group'), 'size');
    assert.equal(freeMode('size', 'line'), 'run');
    assert.equal(freeMode('size', 'image'), 'scale');
    assert.equal(freeMode('size', 'badge'), 'scale');
    assert.equal(freeMode('size', undefined), 'size');
    assert.deepEqual(
        gripsOf('size').map((g) => g.name),
        ['nw', 'n', 'ne', 'e', 'se', 's', 'sw', 'w'],
    );
    assert.deepEqual(
        gripsOf('run').map((g) => g.name),
        ['nw', 'se'],
    );
    assert.deepEqual(gripsOf('move'), []);
});

test('a corner or an edge moves only what it holds, the opposite side fixed', () => {
    assert.deepEqual(draggedBox(box, drag('se', 0.5, 0.25), 'size'), {
        x: 1,
        y: 2,
        width: 2.5,
        height: 1.25,
    });
    assert.deepEqual(draggedBox(box, drag('nw', 0.5, 0.25), 'size'), {
        x: 1.5,
        y: 2.25,
        width: 1.5,
        height: 0.75,
    });
    assert.deepEqual(draggedBox(box, drag('e', 0.5, 0.25), 'size'), {
        x: 1,
        y: 2,
        width: 2.5,
        height: 1,
    });
    assert.deepEqual(draggedBox(box, drag('n', 0.5, -0.5), 'size'), {
        x: 1,
        y: 1.5,
        width: 2,
        height: 1.5,
    });
    assert.deepEqual(
        draggedBox(box, drag('se', 0, 0, { grip: { across: 0, down: 0 } }), 'size'),
        box,
    );
    assert.deepEqual(
        draggedBox(box, { ...drag('se', 1, 1), grip: { across: 0, down: 0 } }, 'size'),
        {
            ...box,
            x: 2,
            y: 3,
        },
    );
});

test('a corner dragged past the opposite one turns the box over, its anchor fixed', () => {
    // The right edge from 3 to 0.5: the box now spans 0.5 to 1, its old left edge fixed.
    assert.deepEqual(draggedBox(box, drag('se', -2.5, -1.5), 'size'), {
        x: 0.5,
        y: 1.5,
        width: 0.5,
        height: 0.5,
    });
    assert.deepEqual(draggedBox(box, drag('w', 3, 0), 'size'), {
        x: 3,
        y: 2,
        width: 1,
        height: 1,
    });
    assert.equal(vanishedBox(draggedBox(box, drag('se', -2, 0), 'size')), true);
    assert.equal(vanishedBox(draggedBox(box, drag('se', -2 + 1 / 64, 0), 'size')), false);
});

test('Shift keeps the proportions by the larger scale; Alt sizes about the centre', () => {
    assert.deepEqual(draggedBox(box, drag('se', 2, 0.25, { proportional: true }), 'size'), {
        x: 1,
        y: 2,
        width: 4,
        height: 2,
    });
    // An image or a use keeps them unasked.
    assert.deepEqual(
        draggedBox(box, drag('se', 2, 0.25), 'scale'),
        draggedBox(box, drag('se', 2, 0.25, { proportional: true }), 'size'),
    );
    // An edge with Shift: the other side grows about its centre.
    assert.deepEqual(draggedBox(box, drag('e', 2, 0, { proportional: true }), 'size'), {
        x: 1,
        y: 1.5,
        width: 4,
        height: 2,
    });
    assert.deepEqual(draggedBox(box, drag('se', 0.5, 0.25, { centred: true }), 'size'), {
        x: 0.5,
        y: 1.75,
        width: 3,
        height: 1.5,
    });
});

test("a line's end goes where it is dragged, over its start too", () => {
    const run = { x1: 1, y1: 1, x2: 2, y2: 1.5 };
    assert.deepEqual(draggedRun(run, drag('se', -2, -1)), { x1: 1, y1: 1, x2: 0, y2: 0.5 });
    assert.deepEqual(draggedRun(run, drag('nw', 0.5, 1)), { x1: 1.5, y1: 2, x2: 2, y2: 1.5 });
    assert.deepEqual(draggedRun(run, drag('se', 0.5, 0.25, { centred: true })), {
        x1: 0.5,
        y1: 0.75,
        x2: 2.5,
        y2: 1.75,
    });
    // Shift: along its own direction.
    assert.deepEqual(draggedRun(run, drag('se', 1, 0.5, { proportional: true })), {
        x1: 1,
        y1: 1,
        x2: 3,
        y2: 2,
    });
    assert.equal(vanishedRun(draggedRun(run, drag('se', -1, -0.5))), true);
});

test("the session's word names the grip, Alt and Shift; an edge sends its own axis", () => {
    assert.equal(dragWord(drag('se', 1, 1), 'size'), 2 | (2 << 2));
    assert.equal(dragWord(drag('nw', 1, 1, { centred: true }), 'size'), 1 | (1 << 2) | 16);
    assert.equal(dragWord(drag('e', 1, 1, { proportional: true }), 'scale'), 2);
    assert.equal(dragWord(drag('e', 1, 1, { proportional: true }), 'size'), 2 | 32);
    assert.equal(dragWord({ ...drag('se', 1, 1), grip: { across: 0, down: 0 } }, 'scale'), 0);
    assert.deepEqual(sentDisplacement(drag('e', 1, 1)), { dx: STEPS, dy: 0 });
    assert.deepEqual(sentDisplacement(drag('s', 1, 1)), { dx: 0, dy: STEPS });
    assert.deepEqual(sentDisplacement({ ...drag('se', 1, 1), grip: { across: 0, down: 0 } }), {
        dx: STEPS,
        dy: STEPS,
    });
});
