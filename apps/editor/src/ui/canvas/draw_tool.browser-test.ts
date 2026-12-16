import { assert, test } from '../../testing/browser_harness';
import { installDrawTool } from './draw_tool';
import {
    holding,
    type CanvasContext,
    type Gestures,
    type Installation,
    type ObjectPress,
} from './installation';
import { svgFactory } from './svg';

function gestures(): Gestures {
    return {
        drag: null,
        crop: null,
        drawing: false,
        proposing: 0,
        waiting: null,
        carried: null,
        selected: '',
        focusFrame: '',
        starts: new Map(),
        release() {},
    };
}

/** One page of the Image tool's installation, its proposals given to `create`. */
function imageTool(root: HTMLElement, create: NonNullable<Installation['ports']['create']>) {
    const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
    svg.setAttribute('viewBox', '0 0 8 10');
    svg.setAttribute('width', '80');
    svg.setAttribute('height', '100');
    root.append(svg);
    const context = {
        key: 'k',
        document: 'd',
        revision: '1',
        graph: { pages: [{ id: 'p', flow: null }] },
        root: document,
        tool: 'image',
    } as unknown as CanvasContext;
    const reported: string[] = [];
    const inst: Installation = {
        context,
        pages: [svg],
        signal: new AbortController().signal,
        svg: svgFactory(document),
        ports: { create } as unknown as Installation['ports'],
        report: (message) => void reported.push(message),
        current: () => true,
        kept: () => true,
        add() {},
    };
    return { inst, svg, reported };
}

const frame = () => new Promise<void>((resolve) => requestAnimationFrame(() => resolve()));

test('an image drawn while a completion waits lands before the completion is adopted', async (root) => {
    const g = gestures();
    let read = () => {};
    const outcome = { adopted: false, placed: '' };
    // The session's side, as publishing.ts createObject is: the image's bytes are read after the
    // drag, then the change is refused if another publication was adopted meanwhile.
    const { inst, svg } = imageTool(root, (_page, _bounds, _context, handed) => {
        void new Promise<void>((resolve) => (read = resolve)).then(() => {
            outcome.placed = outcome.adopted ? 'cancelled' : 'placed';
            handed();
        });
    });
    installDrawTool(inst, g);
    // A drag made while the publication was on its way, released before it was taken.
    const box = svg.getBoundingClientRect();
    g.starts.get('draw/0')!({
        down: false,
        x: box.left + 10,
        y: box.top + 10,
        to: { x: box.left + 40, y: box.top + 30 },
    } as ObjectPress);
    // The completion's reply arrives now and is adopted once no gesture holds it.
    const completion = (async () => {
        while (holding(g)) await frame();
        outcome.adopted = true;
    })();
    await frame();
    await frame();
    assert.equal(outcome.adopted, false, 'the completion waits for the proposal');
    read();
    await completion;
    assert.equal(
        outcome.placed,
        'placed',
        'the image is placed on the publication it was drawn on',
    );
    assert.equal(g.proposing, 0, 'nothing holds the completion once the session has the change');
});
