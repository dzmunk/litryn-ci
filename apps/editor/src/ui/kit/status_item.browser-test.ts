import { assert, test } from '../../testing/browser_harness';
import { statusItem } from './status_item';
import { toaster } from './toast';

test('a status item is a button only when it acts, and opens its detail', (root) => {
    const plain = statusItem({ label: 'Page', text: 'Page 1 of 2' });
    const acting = statusItem({ label: 'Problems', text: '2', detail: 'Two frames are overset' });
    root.append(plain, acting);
    assert.equal(plain.firstElementChild!.tagName, 'SPAN', 'a plain item is text');
    const control = acting.firstElementChild as HTMLButtonElement;
    assert.equal(control.tagName, 'BUTTON', 'an item with detail is a button');
    const detail = acting.querySelector<HTMLElement>('[role=dialog]')!;
    assert.ok(!control.contains(detail), 'the detail is beside the button');
    assert.ok(detail.hidden, 'detail closed');
    control.click();
    assert.ok(!detail.hidden, 'detail open');
    assert.equal(control.getAttribute('aria-expanded'), 'true', 'expanded');
    detail.click();
    assert.ok(!detail.hidden, 'a click inside keeps it open');
    control.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }));
    assert.ok(detail.hidden, 'Escape closes it');
    plain.setText('Page 2 of 2');
    assert.equal(plain.textContent, 'Page 2 of 2', 'text updates');
});

test('a toast runs its action once and leaves', (root) => {
    const t = toaster();
    root.append(t.root);
    let runs = 0;
    const toast = t.show({ text: 'Saved', action: { label: 'Open', run: () => runs++ } });
    assert.equal(t.root.getAttribute('aria-live'), 'polite', 'a polite live region');
    toast.querySelector('button')!.click();
    assert.equal(runs, 1, 'ran');
    assert.ok(!toast.isConnected, 'left');
});
