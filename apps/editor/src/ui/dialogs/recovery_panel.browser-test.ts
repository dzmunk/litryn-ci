import { assert, test } from '../../testing/browser_harness';
import { createRecoveryPanel, type RecoveryRow } from './recovery_panel';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));

test('the recovery panel lists each kept copy and acts on the one chosen', async (root) => {
    const acted: string[] = [];
    let enabled = false;
    const kept: RecoveryRow[] = [
        { id: 'a', label: 'Kept.litryn — checkpoint', restorable: true, downloadable: true },
        { id: 'b', label: 'Unknown document — corrupt', restorable: false, downloadable: false },
    ];
    const panel = createRecoveryPanel({
        get enabled() {
            return enabled;
        },
        enable: (on) => acted.push(`enable ${on}`),
        retry: () => acted.push('retry'),
        copies: async () => kept,
        restore: async (copy) => void acted.push(`restore ${copy.id}`),
        download: (copy) => acted.push(`download ${copy.id}`),
        discard: async (copy) => void acted.push(`discard ${copy.id}`),
    });
    root.append(panel.item, panel.root);
    await settle();
    const hook = (name: string) => panel.root.querySelector<HTMLElement>(`[data-test="${name}"]`)!;
    assert.equal(panel.root.dataset.test, 'recovery.panel', 'hook');
    assert.equal(panel.item.dataset.test, 'recovery.item', 'item hook');
    assert.equal(panel.item.textContent, 'Recovery off', 'the item says recovery is off');
    assert.ok(panel.root.hidden, 'the panel waits for the item');
    panel.item.click();
    assert.ok(!panel.root.hidden, 'the item opens the panel');
    assert.equal(panel.item.getAttribute('aria-expanded'), 'true', 'and says so');
    const rows = hook('recovery.records').querySelectorAll<HTMLElement>('[data-recovery-id]');
    assert.equal(rows.length, 2, 'one row per kept copy');
    assert.ok(rows[0].textContent!.startsWith('Kept.litryn — checkpoint'), 'the label first');
    const [restore, download, discard] = rows[1].querySelectorAll('button');
    assert.ok(restore.disabled && download.disabled && !discard.disabled, 'a corrupt copy stays');
    rows[0].querySelector('button')!.click();
    await settle();
    assert.equal(acted.at(-1), 'restore a', 'Restore acts on its own row');
    const choice = hook('recovery.enabled') as HTMLInputElement;
    choice.click();
    assert.equal(acted.at(-1), 'enable true', 'the choice turns persistence on');
    enabled = false;
    await panel.refresh();
    assert.equal(choice.checked, false, 'the choice follows the service turning itself off');
    hook('recovery.refresh').click();
    assert.equal(acted.at(-1), 'retry', 'Refresh reads the files again');
    panel.report('Recovery checkpoint persisted locally.');
    assert.equal(
        hook('recovery.status').textContent,
        'Recovery checkpoint persisted locally.',
        'state',
    );
    enabled = true;
    panel.report('Recovery checkpoint kept in this browser. It is not a saved file.');
    assert.ok(
        /^Recovery copy \d/.test(panel.item.textContent ?? ''),
        `the item names the last copy's time: ${panel.item.textContent}`,
    );
    assert.equal(panel.item.title, hook('recovery.status').textContent, 'its tip is the state');
    panel.item.click();
    assert.ok(panel.root.hidden, 'the item closes the panel');
});
