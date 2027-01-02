import { assert, test } from '../../testing/browser_harness';
import { rowsInView } from './rows_in_view';

/** Two frames: what a size or a scroll changes has been told by then. */
const drawn = () => new Promise((done) => requestAnimationFrame(() => requestAnimationFrame(done)));

/** `count` rows of 20px in a list its parent scrolls, 100px high; `told` are the rows told last,
 * `read` how many boxes were read. */
function longList(root: HTMLElement, count: number) {
    const scroller = document.createElement('div'),
        list = document.createElement('ol');
    scroller.style.cssText = 'height: 100px; width: 200px; overflow: hidden auto';
    list.style.cssText = 'margin: 0; padding: 0; list-style: none';
    for (let i = 0; i < count; ++i) {
        const row = document.createElement('li');
        row.style.height = '20px';
        row.textContent = String(i);
        list.append(row);
    }
    scroller.append(list);
    root.append(scroller);
    const state = { told: '', times: 0 };
    const view = rowsInView(list, (rows) => {
        state.told = rows.map((row) => row.textContent).join();
        ++state.times;
    });
    return { scroller, list, state, view };
}

test('the rows in view are told as the list scrolls and its sizes change', async (root) => {
    const { scroller, list, state, view } = longList(root, 300);
    await drawn();
    assert.equal(state.told, '0,1,2,3,4', 'those at the top');
    scroller.scrollTop = 1010;
    await drawn();
    assert.equal(state.told, '50,51,52,53,54,55', 'those scrolled to');
    scroller.style.height = '40px';
    await drawn();
    assert.equal(state.told, '50,51,52', 'fewer in a lower view');
    // Rows folded away take no place.
    scroller.scrollTop = 0;
    for (const row of [...list.children].slice(1, 200)) (row as HTMLElement).hidden = true;
    await drawn();
    assert.equal(state.told, '0,200', 'the rows folded away left out');
    // One in another's place changes no size: it is told when asked.
    list.append(list.firstElementChild!);
    await drawn();
    assert.equal(state.told, '0,200', 'the same size');
    view.again();
    await drawn();
    assert.equal(state.told, '200,201', 'found anew');
    scroller.hidden = true;
    await drawn();
    assert.equal(state.told, '', 'none of a list not shown');
});

test('rows that make no box themselves are found by what stands in them', async (root) => {
    const { scroller, list, state } = longList(root, 300);
    // As the Pages list: two to a line, a head over the first.
    list.style.display = 'grid';
    list.style.gridTemplateColumns = '1fr 1fr';
    for (const [i, row] of [...list.children].entries()) {
        const content = document.createElement('div');
        content.style.height = '20px';
        content.textContent = row.textContent;
        row.replaceChildren(content);
        (row as HTMLElement).style.display = 'contents';
        if (i) continue;
        const head = document.createElement('div');
        head.style.cssText = 'height: 30px; grid-column: 1 / -1';
        row.prepend(head);
    }
    await drawn();
    assert.equal(state.told, '0,1,2,3,4,5,6,7', 'under the head at the top');
    scroller.scrollTop = 1040;
    await drawn();
    assert.equal(state.told, '100,101,102,103,104,105,106,107,108,109,110,111', 'scrolled to');
});

test('a long list costs a frame nothing, and a scroll a few rows’ places', async (root) => {
    const counted = { boxes: 0 };
    const box = Element.prototype.getBoundingClientRect;
    Element.prototype.getBoundingClientRect = function () {
        ++counted.boxes;
        return box.call(this);
    };
    try {
        const costs: number[] = [];
        for (const count of [300, 3000]) {
            const { scroller, state } = longList(root, count);
            await drawn();
            const { times } = state;
            counted.boxes = 0;
            root.append(document.createElement('hr'));
            await drawn();
            assert.equal(state.times, times, 'none is told again');
            assert.equal(counted.boxes, 0, 'another layout asks for nothing');
            scroller.scrollTop = 1010;
            await drawn();
            costs.push(counted.boxes);
        }
        assert.ok(costs[0]! > 0 && costs[1]! - costs[0]! <= 5, `places read: ${costs}`);
    } finally {
        Element.prototype.getBoundingClientRect = box;
    }
});
