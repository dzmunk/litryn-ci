import { assert, test } from '../../testing/browser_harness';
import { whyAt } from './barred';
import { segmented } from './segmented';

const choices = ['start', 'center', 'end'].map((value) => ({ value, label: value }));

test('a segmented control is one Tab stop and arrows move the choice', (root) => {
    const seen: string[] = [];
    const g = segmented({
        label: 'Alignment',
        choices,
        value: 'start',
        onChange: (v) => seen.push(v),
    });
    root.append(g);
    const buttons = [...g.children] as HTMLButtonElement[];
    assert.equal(buttons.filter((b) => b.tabIndex === 0).length, 1, 'one Tab stop');
    buttons[0].dispatchEvent(new KeyboardEvent('keydown', { key: 'ArrowRight', bubbles: true }));
    assert.equal(g.value, 'center', 'moved');
    assert.equal(document.activeElement, buttons[1], 'focus follows');
    buttons[1].dispatchEvent(new KeyboardEvent('keydown', { key: 'ArrowLeft', bubbles: true }));
    buttons[0].dispatchEvent(new KeyboardEvent('keydown', { key: 'ArrowLeft', bubbles: true }));
    assert.equal(g.value, 'end', 'wraps');
    assert.equal(seen.join(), 'center,start,end', 'each move reported');
});

test('a choice that cannot be made is passed by and says why', (root) => {
    const seen: string[] = [];
    const g = segmented({
        label: 'Alignment',
        choices: choices.map((each) => ({ ...each, title: `Align ${each.label}` })),
        value: 'start',
        onChange: (v) => seen.push(v),
    });
    root.append(g);
    const [start, center] = [...g.children] as HTMLButtonElement[];
    g.refuse('center', 'Nothing to center in.');
    assert.ok(center!.disabled && !start!.disabled, 'that one alone');
    assert.equal(whyAt(center!), 'Nothing to center in.', 'why');
    g.disabled = true;
    assert.ok(start!.disabled, 'the whole of it off');
    g.disabled = false;
    assert.ok(center!.disabled && !start!.disabled, 'and on again but for that one');
    start!.dispatchEvent(new KeyboardEvent('keydown', { key: 'ArrowRight', bubbles: true }));
    assert.equal(seen.join(), 'end', 'the arrows pass it by');
    g.refuse('center', '');
    assert.ok(!center!.disabled && !whyAt(center!), 'free again');
    assert.equal(center!.dataset.tooltip, 'Align center', 'its name stands throughout');
});

test('a mixed segmented control chooses nothing and is still reachable', (root) => {
    const g = segmented({ label: 'Alignment', choices, value: null });
    root.append(g);
    const buttons = [...g.children] as HTMLButtonElement[];
    assert.ok(g.hasAttribute('data-mixed'), 'mixed');
    assert.ok(!buttons.some((b) => b.getAttribute('aria-checked') === 'true'), 'none chosen');
    assert.equal(buttons[0].tabIndex, 0, 'reachable');
});
