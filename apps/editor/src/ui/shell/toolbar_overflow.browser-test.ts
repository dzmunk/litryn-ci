import { assert, test } from '../../testing/browser_harness';
import { toolbarOverflow } from './toolbar_overflow';

/** Two frames: the resize observer has fitted the row. */
const fitted = () =>
    new Promise((done) => requestAnimationFrame(() => requestAnimationFrame(done)));

/** A row 200px wide in the page, its bar's parts beside it. */
function placed(root: HTMLElement) {
    const box = document.createElement('div');
    box.style.display = 'flex';
    box.style.width = '200px';
    const items = row();
    const bar = toolbarOverflow(items);
    box.append(bar.root);
    root.append(box);
    const [strip, more, panel] = [...bar.root.children] as HTMLElement[];
    return { box, bar, strip: strip!, more: more!, panel: panel! };
}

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
    const { box, bar, strip, more, panel } = placed(root);
    await fitted();
    assert.ok(!more.hidden, 'the » button stands');
    const kept = [...strip.children].map((e) => e.textContent).join('');
    assert.ok(kept.length < 5 && !kept.endsWith('|'), `kept ${kept}, no rule at its end`);
    assert.equal(
        [...strip.children, ...panel.children].map((e) => e.textContent).join(''),
        'ab|cd',
        'every item once, in order',
    );
    assert.equal(more.getAttribute('aria-controls'), panel.id, 'the button names its panel');
    more.click();
    assert.ok(!panel.hidden, 'opens');
    panel.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }));
    assert.ok(panel.hidden, 'Escape closes');
    box.style.width = '600px';
    await fitted();
    assert.ok(more.hidden, 'all fit');
    assert.equal(panel.childElementCount, 0, 'all back');
    assert.equal([...strip.children].map((e) => e.textContent).join(''), 'ab|cd', 'in order');
    bar.destroy();
});

test('the row is fitted anew when other items show in it, not when their values change', async (root) => {
    const { bar, strip, more, panel } = placed(root);
    await fitted();
    bar.refit();
    await fitted();
    const shown = () => [...strip.children].map((e) => e.textContent).join('');
    const before = shown();
    more.click();
    bar.refit();
    await fitted();
    assert.ok(!panel.hidden, 'the same items showing: left as it is, in use');
    assert.equal(shown(), before, 'and as it was');
    for (const item of [...strip.children].slice(0, 2) as HTMLElement[]) item.hidden = true;
    bar.refit();
    assert.equal(shown(), before, 'fitted once laid out, not where its items were just hidden');
    await fitted();
    assert.ok(more.hidden, 'all fit once two of them are hidden');
    assert.equal(shown(), 'ab|cd', 'back in the row');
    bar.destroy();
});

test('a field that still fits keeps the keyboard when the toolbar is fitted again', async (root) => {
    const { box, bar, strip, more, panel } = placed(root);
    const input = document.createElement('input');
    input.style.width = '45px';
    const last = strip.lastElementChild as HTMLElement;
    last.hidden = true;
    strip.firstElementChild!.append(input);
    await fitted();
    assert.ok(!more.hidden && panel.childElementCount > 0, 'some controls are in the panel');
    input.focus();
    input.value = '108pt';
    input.setSelectionRange(1, 3);
    box.style.width = '600px';
    await fitted();
    assert.equal(document.activeElement, input, 'Enter will reach the field');
    assert.equal(input.value, '108pt', 'what was typed');
    assert.equal(input.selectionStart, 1, 'selection start');
    assert.equal(input.selectionEnd, 3, 'selection end');
    assert.equal(strip.textContent, 'ab|cd', 'items return before a hidden last item');
    assert.ok(more.hidden && !panel.childElementCount, 'every item fits now');
    bar.destroy();
});
