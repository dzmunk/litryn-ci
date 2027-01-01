import { assert, test } from '../../testing/browser_harness';
import { mountRecoveryItem } from '../shell/recovery_item';
import type { RecoveryRow } from './recovery_panel';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));

/** The item in a status bar of its own, over a recording service; `opened` clicks it and waits
 * for its panel, which loads on that first click. */
function mounted(root: HTMLElement) {
    const acted: string[] = [];
    const service = {
        on: false,
        get enabled() {
            return this.on;
        },
        enable: (on: boolean) => void acted.push(`enable ${on}`),
        retry: () => void acted.push('retry'),
        copies: async (): Promise<RecoveryRow[]> => [
            { id: 'a', label: 'Kept.litryn — checkpoint', restorable: true, downloadable: true },
            {
                id: 'b',
                label: 'Unknown document — corrupt',
                restorable: false,
                downloadable: false,
            },
        ],
        restore: async (copy: RecoveryRow) => void acted.push(`restore ${copy.id}`),
        download: (copy: RecoveryRow) => void acted.push(`download ${copy.id}`),
        discard: async (copy: RecoveryRow) => void acted.push(`discard ${copy.id}`),
    };
    const slot = document.createElement('div'),
        bar = document.createElement('div');
    root.append(bar, slot);
    const recovery = mountRecoveryItem(service, slot, bar);
    const item = bar.querySelector<HTMLButtonElement>('[data-test="recovery.item"]')!;
    const panel = () => root.querySelector<HTMLElement>('[data-test="recovery.panel"]');
    async function opened() {
        item.click();
        for (let i = 0; i < 20 && !panel(); i++) await settle();
        await settle();
        const shown = panel()!;
        return {
            panel: shown,
            hook: (name: string) => shown.querySelector<HTMLElement>(`[data-test="${name}"]`)!,
        };
    }
    return { acted, service, recovery, item, panel, opened };
}

test('the recovery item says its state and opens its panel, loaded when first opened', async (root) => {
    const { service, recovery, item, panel: loaded, opened } = mounted(root);
    assert.equal(item.textContent, 'Recovery off', 'the item says recovery is off');
    // Said before the panel loads, the state line is the panel's once it does.
    recovery.report('Recovery checkpoint persisted locally.');
    assert.ok(!loaded(), 'the panel waits for the item');
    const { panel, hook } = await opened();
    assert.ok(!panel.hidden, 'the item opens the panel in the slot');
    assert.equal(item.getAttribute('aria-expanded'), 'true', 'and says so');
    assert.equal(item.getAttribute('aria-controls'), panel.id, 'which it controls');
    assert.equal(
        hook('recovery.status').textContent,
        'Recovery checkpoint persisted locally.',
        'what was said before it loaded',
    );
    service.on = true;
    recovery.report('Recovery checkpoint kept in this browser. It is not a saved file.');
    assert.ok(
        /^Recovery copy \d/.test(item.textContent ?? ''),
        `the item names the last copy's time: ${item.textContent}`,
    );
    assert.equal(item.dataset.tooltip, hook('recovery.status').textContent, 'its tip is the state');
    item.click();
    await settle();
    assert.ok(panel.hidden, 'the item closes the panel');
});

test('the recovery panel lists each kept copy and acts on the one chosen', async (root) => {
    const { acted, service, recovery, opened } = mounted(root);
    const { hook } = await opened();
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
    service.on = false;
    recovery.changed();
    await settle();
    assert.equal(choice.checked, false, 'the choice follows the service turning itself off');
    hook('recovery.refresh').click();
    assert.equal(acted.at(-1), 'retry', 'Refresh reads the files again');
});
