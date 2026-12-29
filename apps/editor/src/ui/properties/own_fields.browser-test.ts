import { assert, test } from '../../testing/browser_harness';
import { settings, settle, setup } from '../../testing/text_properties_fixture';
import type { KitChoice } from '../kit/dropdown';
import { createTextProperties } from './text_properties';

test('a choice nothing writes is made with the keys, its list without an empty row', async (root) => {
    const { ui, ran, caret, read } = setup();
    const text = createTextProperties(ui);
    root.append(text.root);
    caret();
    read(settings, {}, [], null, null, {}, { 'font-weight': '700' });
    await settle();
    const field = text.root.querySelector<HTMLElement>(
        '[data-test="paragraph.field"][data-test-key="font-weight"]',
    )!;
    field.querySelector<KitChoice>('.kit-dropdown__trigger')!.click();
    const rows = [...field.querySelectorAll('.kit-menu__item')].map((row) => row.textContent);
    assert.ok(rows.length > 1 && rows.every(Boolean), `each names a weight: ${rows.join()}`);
    const press = (key: string) =>
        document.activeElement!.dispatchEvent(new KeyboardEvent('keydown', { key, bubbles: true }));
    assert.equal(document.activeElement!.textContent, '700 Bold', 'opens on the one in force');
    press('ArrowDown');
    press('Enter');
    await settle();
    assert.equal(
        JSON.stringify(ran.map((r) => [r.id, r.arg.field, r.arg.value])),
        JSON.stringify([['paragraph.set', 'font-weight', '800']]),
        'and the next one is set',
    );
    text.destroy();
});
