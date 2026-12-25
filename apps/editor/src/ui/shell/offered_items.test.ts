import assert from 'node:assert/strict';
import { test } from 'node:test';
import type { MenuItem } from '../kit/menu';
import { offered } from './offered_items';

const item = (label: string, disabled = false, hidden = false): MenuItem => ({
    label,
    disabled,
    hidden,
    onSelect: () => {},
});

test('a right click menu offers only what the object takes, without stray separators', () => {
    const labels = (items: MenuItem[]) =>
        offered(items).map((i) => (i === 'separator' ? '-' : i.label));
    assert.deepEqual(
        labels([
            item('Duplicate', false, true),
            item('Delete'),
            'separator',
            item('Bring to Front', true),
            'separator',
            item('Group', true),
            'separator',
            item('Show in Source'),
        ]),
        ['Delete', '-', 'Show in Source'],
    );
    assert.deepEqual(labels(['separator', item('Delete'), 'separator']), ['Delete']);
    // One that says why it cannot be chosen stays in view.
    assert.deepEqual(labels([{ label: 'Text wrap', disabled: true, says: true, items: [] }]), [
        'Text wrap',
    ]);
    assert.deepEqual(labels([item('Delete'), 'separator', 'separator', item('Group', true)]), [
        'Delete',
    ]);
});
