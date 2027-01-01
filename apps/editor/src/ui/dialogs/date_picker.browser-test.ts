import { assert, test } from '../../testing/browser_harness';
import { createDatePicker } from './date_picker';

test('the Date dialog offers each format, writes text unless it updates, and inserts', async () => {
    const chosen: [number, boolean][] = [];
    const picker = createDatePicker();
    const open = () =>
        picker.open({
            rows: ['December 14, 2026', 'December 2026', '2026-12-14'],
            choose: (i, update) => void chosen.push([i, update]),
        });
    open();
    const d = picker.root;
    const hook = (name: string) => d.querySelector<HTMLElement>(`[data-test="${name}"]`)!;
    const update = hook('date.update').querySelector('input')!;
    const rows = [...d.querySelectorAll<HTMLElement>('[data-test="date.format"]')];
    assert.ok(d.open, 'open');
    assert.equal(
        rows.map((r) => r.textContent).join(' | '),
        'December 14, 2026 | December 2026 | 2026-12-14',
        'a row for each format',
    );
    assert.ok(!update.checked, 'it writes the date as text unless asked to update');
    hook('date.insert').click();
    assert.equal(JSON.stringify(chosen), '[[0,false]]', 'Insert writes the first, the long date');
    assert.ok(!d.open, 'and closes');
    open();
    rows[2]!.click();
    update.click();
    hook('date.insert').click();
    assert.equal(JSON.stringify(chosen[1]), '[2,true]', 'the chosen format, updating');
    open();
    assert.ok(!update.checked, 'opened again, it writes text');
    d.remove();
});
