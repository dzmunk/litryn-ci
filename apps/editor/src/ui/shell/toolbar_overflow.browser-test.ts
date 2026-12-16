import { assert, test } from '../../testing/browser_harness';
import { toolbarOverflow } from './toolbar_overflow';

/** Two frames: the resize observer has fitted the row. */
const fitted = () =>
    new Promise((done) => requestAnimationFrame(() => requestAnimationFrame(done)));

function row() {
    const r = document.createElement('div');
    r.style.display = 'flex';
    for (const name of ['a', 'b', '|', 'c', 'd']) {
        const item = document.createElement('span');
        item.textContent = name;
        item.style.flex = 'none';
        item.style.width = '60px';
        if (name === '|') item.dataset.rule = '';
        r.append(item);
    }
    return r;
}

test('what does not fit moves into the » panel, and back as the row widens', async (root) => {
    const box = document.createElement('div');
    box.style.display = 'flex';
    box.style.width = '200px';
    const { root: bar, destroy } = toolbarOverflow(row());
    box.append(bar);
    root.append(box);
    await fitted();
    const [strip, more, panel] = [...bar.children] as HTMLElement[];
    assert.ok(!more.hidden, 'the » button stands');
    const kept = [...strip.children].map((e) => e.textContent).join('');
    assert.ok(kept.length < 5 && !kept.endsWith('|'), `kept ${kept}, no rule at its end`);
    assert.equal(
        [...strip.children, ...panel.children].map((e) => e.textContent).join(''),
        'ab|cd',
        'every item once, in order',
    );
    more.click();
    assert.ok(!panel.hidden, 'opens');
    panel.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }));
    assert.ok(panel.hidden, 'Escape closes');
    box.style.width = '600px';
    await fitted();
    assert.ok(more.hidden, 'all fit');
    assert.equal(panel.childElementCount, 0, 'all back');
    assert.equal([...strip.children].map((e) => e.textContent).join(''), 'ab|cd', 'in order');
    destroy();
});
