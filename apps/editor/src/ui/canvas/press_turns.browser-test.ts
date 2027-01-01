// A press made on a page the canvas has yet to draw over (press_turns.ts): nobody knows whose it is, so
// it waits as one in the text until its turn, asks the canvas to draw, and the handle then standing
// where it was made takes it as if pressed there (placed_press.ts); with none there the text does.
import type { PagePress } from '../../core/visual_text_press';
import type { CanvasChoice } from '../../edits/object_change';
import { assert, test } from '../../testing/browser_harness';
import { canvas } from '../../testing/canvas_pages';
import { PressTurns } from './press_turns';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));
const id = (object: CanvasChoice) => ('id' in object ? object.id : '');

/** The canvas of testing/canvas_pages.ts not drawn yet, a press on its first page at (`x`, `y`)
 * inches with Select handed over to wait its turn, and what became of it (`did`). */
async function pressed(root: HTMLElement, x: number, y: number, how: object = {}, selected = '') {
    const tools = await import('./frame_tools');
    const did: string[] = [];
    const ports = {
        context: () => c.context,
        awaited: () => true,
        draw: () => void did.push('draw'),
        select: (object: CanvasChoice) => void did.push(`select ${id(object)}`),
        toggleChosen: (object: CanvasChoice) => void did.push(`add ${id(object)}`),
        leaveInText: () => void did.push('leave'),
        report: (text: string) => void did.push(text),
        change: async () => (did.push('change'), true),
    };
    const c = canvas(root, ports, selected);
    const over = new Set<Element>();
    const drawn = () => ({
        ...{ tool: 'select', context: c.context, layers: c.layers(), over },
        flows: [true, true],
        tools,
    });
    const turns = new PressTurns(c.g, ports, drawn);
    const { left, top } = c.pages[0]!.getBoundingClientRect();
    const at = { clientX: left + 10 * x, clientY: top + 10 * y };
    const event = { type: 'pointerdown', isTrusted: true, button: 0, target: c.pages[0], ...at };
    turns.pressed(event as unknown as Event);
    const presses = turns.presses();
    const press: PagePress = {
        ...{ pointer: 7, client: [at.clientX, at.clientY], down: false, page: 0, x, y },
        keys: { shiftKey: false, altKey: false, ctrlKey: false, metaKey: false },
        ...how,
    };
    assert.ok(presses.unplaced(), 'the page hands it over');
    presses.wait(press, document, {
        released() {},
        placed: () => void did.push('placed'),
        ended: (why) => void did.push(`ended ${why}`),
    });
    /** The canvas draws, and gives the press to what it drew. */
    const draw = async () => {
        c.draw(c.pages);
        turns.take(c.context, () => true);
        await settle();
    };
    return { ...c, did, turns, presses, press, draw };
}

test('a press where the canvas has yet to draw waits its turn, then the handle drawn there takes it', async (root) => {
    const p = await pressed(root, 2, 1.5);
    await p.draw();
    assert.equal(p.did.join(), '', 'before its turn nothing takes it');
    assert.ok(p.presses.awaits(p.press), 'its turn come, it waits for the canvas');
    assert.ok(p.turns.placing(), 'and the typing for it alone');
    await settle();
    assert.equal(p.did.join(), 'draw', 'which is asked to draw');
    await p.draw();
    assert.equal(p.did.join(), 'draw,ended object,select lead', 'the frame there is chosen');
    assert.equal(p.g.waiting, null, 'nothing waits any more');
    assert.ok(!p.presses.awaits(p.press), 'nor for it');
});

test('where no handle is drawn after all, the text takes it', async (root) => {
    for (const drawn of [true, false]) {
        const p = await pressed(root, 6, 8);
        p.presses.awaits(p.press);
        if (drawn) await p.draw();
        else p.turns.undrawn(true);
        await settle();
        assert.equal(p.did.join(), 'draw,leave,placed', drawn ? 'drawn' : 'nothing drawn there');
        assert.ok(!p.presses.awaits(p.press), 'it waits for the canvas no more');
        assert.ok(p.presses.take(p.press), 'and is the text’s to take');
        root.replaceChildren();
    }
});

test('it is the part of the handle there, with the keys held, that takes it', async (root) => {
    const keys = { shiftKey: true, altKey: false, ctrlKey: false, metaKey: false };
    const added = await pressed(root, 2, 1.5, { keys });
    added.presses.awaits(added.press);
    await added.draw();
    assert.equal(added.did.slice(1).join(), 'ended object,add lead', 'Shift adds it');
    root.replaceChildren();
    // Still down on the corner of the frame chosen before, the pointer gone on meanwhile.
    const drag = await pressed(root, 4, 2, { down: true }, 'lead');
    drag.presses.awaits(drag.press);
    if (drag.g.waiting)
        drag.g.waiting.to = { x: drag.press.client[0] + 10, y: drag.press.client[1] };
    await drag.draw();
    const { box, dx } = drag.g.drag ?? {};
    assert.ok(box, 'its corner resizes the frame');
    assert.ok(dx, 'as far as the pointer went');
    assert.equal(drag.g.carried?.kind, 'object', 'and the drag goes on');
    drag.g.drag = null;
    if (drag.g.carried) drag.g.carried.ended.abort();
});
