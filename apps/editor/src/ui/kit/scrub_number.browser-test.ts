import { assert, test } from '../../testing/browser_harness';
import { scrubNumber } from './scrub_number';

const pointer = (type: string, x: number, extra: PointerEventInit = {}) =>
    new PointerEvent(type, { clientX: x, button: 0, pointerId: 1, bubbles: true, ...extra });

test('dragging the label steps the value and commits once', (root) => {
    const seen: string[] = [];
    const f = scrubNumber({
        label: 'Size',
        value: '12pt',
        unit: 'pt',
        onCommit: (v) => seen.push(v),
    });
    root.append(f.element);
    const label = f.element.querySelector('label')!;
    // Pointer capture needs a real pointer: these synthetic events skip it.
    label.setPointerCapture = () => {};
    label.hasPointerCapture = () => false;
    label.dispatchEvent(pointer('pointerdown', 100));
    assert.ok(f.element.hasAttribute('data-scrubbing'), 'scrubbing');
    label.dispatchEvent(pointer('pointermove', 112));
    assert.equal(f.control.value, '15pt', 'three steps right');
    label.dispatchEvent(pointer('pointermove', 92, { shiftKey: true }));
    assert.equal(f.control.value, '-8pt', 'two tens left');
    label.dispatchEvent(pointer('pointermove', 108));
    label.dispatchEvent(pointer('pointerup', 108));
    assert.equal(seen.join(), '14pt', 'committed once');
    label.dispatchEvent(pointer('pointerdown', 100));
    label.dispatchEvent(pointer('pointermove', 140));
    label.dispatchEvent(pointer('pointercancel', 140));
    assert.equal(f.control.value, '14pt', 'a cancelled drag restores');
    label.dispatchEvent(pointer('pointerdown', 100));
    label.dispatchEvent(pointer('pointermove', 112, { altKey: true }));
    assert.equal(f.control.value, '14.3pt', 'Alt steps a tenth');
    document.body.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }));
    assert.equal(f.control.value, '14pt', 'Escape restores');
    assert.ok(!f.element.hasAttribute('data-scrubbing'), 'and ends the drag');
    label.dispatchEvent(pointer('pointerup', 112));
    assert.equal(seen.length, 1, 'neither commits');
});
