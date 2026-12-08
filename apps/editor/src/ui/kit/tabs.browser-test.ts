import { assert, test } from '../../testing/browser_harness';
import { tabs } from './tabs';

test('tabs show one panel, move with arrows and carry counts', (root) => {
    const seen: string[] = [];
    const t = tabs({
        label: 'Review',
        tabs: [
            { value: 'p', label: 'Problems', count: 3 },
            { value: 'h', label: 'History' },
        ],
        onChange: (v) => seen.push(v),
    });
    root.append(t);
    const list = t.querySelector('[role=tablist]')!;
    const [first, second] = [...list.children] as HTMLButtonElement[];
    assert.equal(t.value, 'p', 'first chosen');
    assert.ok(!t.panel('p').hidden && t.panel('h').hidden, 'one panel shown');
    assert.equal(first.textContent, 'Problems3', 'count shown');
    assert.equal(second.tabIndex, -1, 'one Tab stop');
    list.dispatchEvent(new KeyboardEvent('keydown', { key: 'ArrowRight', bubbles: true }));
    assert.equal(t.value, 'h', 'moved');
    assert.equal(document.activeElement, second, 'focus follows');
    assert.ok(t.panel('p').hidden && !t.panel('h').hidden, 'panel follows');
    t.setCount('p', null);
    assert.equal(first.textContent, 'Problems', 'count cleared');
    t.value = 'p';
    assert.equal(seen.join(), 'h', 'only the person’s choice reported');
});
