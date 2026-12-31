import { assert, test } from '../../testing/browser_harness';
import { settings, settle, setup, styleActions } from '../../testing/text_properties_fixture';
import { whyAt } from '../kit/barred';
import { createTextProperties } from './text_properties';

test('a library’s style takes no settings here; a style of the document’s own is made from it', async (root) => {
    const { ui, caret, read } = setup();
    const text = createTextProperties(ui);
    root.append(text.root);
    caret();
    read({ ...settings, style: 4 });
    await settle();
    const { item, close } = styleActions(text.root);
    const why = whyAt(item('style-bar.update-style'));
    assert.ok(why.startsWith('This style belongs to the library house '), why);
    const made = item('style-bar.new-from-selection');
    assert.ok(!made.disabled, 'a style of its own is made from it');
    close();
    text.destroy();
});
