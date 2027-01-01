import { assert, test } from '../../testing/browser_harness';
import { tree } from './tree';

const nodes = [
    { key: 'a', label: 'A', children: [{ key: 'a1', label: 'A1' }] },
    { key: 'b', label: 'B' },
];
const key = (t: HTMLElement, k: string) =>
    t.dispatchEvent(new KeyboardEvent('keydown', { key: k, bubbles: true }));
const rows = (t: HTMLElement) => [...t.children].map((r) => (r as HTMLElement).dataset.testKey);

test('a tree moves with arrows and opens and closes with Right and Left', (root) => {
    const seen: string[] = [];
    const t = tree({
        label: 'Layers',
        onSelect: (k) => seen.push(k),
        onOpen: (k) => seen.push('open ' + k),
    });
    root.append(t);
    t.setNodes(nodes);
    assert.equal(rows(t).join(), 'a,b', 'collapsed');
    assert.equal(t.getAttribute('role'), 'tree', 'role');
    key(t, 'ArrowDown');
    assert.equal(t.selected, 'a', 'first row');
    assert.equal(
        t.getAttribute('aria-activedescendant'),
        t.firstElementChild!.id,
        'the selected row is the active descendant',
    );
    key(t, 'ArrowRight');
    assert.equal(rows(t).join(), 'a,a1,b', 'expanded');
    assert.equal(t.firstElementChild!.getAttribute('aria-expanded'), 'true', 'expanded state');
    key(t, 'ArrowRight');
    assert.equal(t.selected, 'a1', 'into the child');
    assert.equal(t.children[1].getAttribute('aria-level'), '2', 'child level');
    key(t, 'ArrowLeft');
    assert.equal(t.selected, 'a', 'to the parent');
    key(t, 'ArrowLeft');
    assert.equal(rows(t).join(), 'a,b', 'collapsed again');
    key(t, 'End');
    key(t, 'Enter');
    assert.equal(seen.join(), 'a,a1,a,b,open b', 'selections and open reported');
});

test('a node given open shows open, and stays closed once the person closes it', (root) => {
    const t = tree({ label: 'Outline' });
    root.append(t);
    const given = [{ ...nodes[0]!, open: true }, nodes[1]!];
    t.setNodes(given);
    assert.equal(rows(t).join(), 'a,a1,b', 'open at first');
    t.selected = 'a';
    key(t, 'ArrowLeft');
    t.setNodes(given);
    assert.equal(rows(t).join(), 'a,b', 'closed by the person, it stays closed');
});
