import { assert, test } from '../../testing/browser_harness';
import { bar } from './barred';
import { button } from './button';
import { dialog } from './dialog';
import { dropdown } from './dropdown';

const rested = () => new Promise((resolve) => setTimeout(resolve, 650));
const over = (at: Element) => at.dispatchEvent(new PointerEvent('pointerover', { bubbles: true }));
const press = (at: Element) => at.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true }));
const shown = () => document.body.querySelector<HTMLElement>('.kit-tooltip');
const said = () => [...(shown()?.children ?? [])].map((line) => line.textContent).join('|');

test('a control says its name and why it is off once the pointer rests on it', async (root) => {
    const wrap = button({ label: 'Text wrap', icon: 'pages', iconOnly: true });
    root.append(wrap);
    over(wrap);
    assert.equal(shown(), null, 'not as the pointer passes');
    await rested();
    assert.equal(said(), 'Text wrap', 'its name');
    over(root);
    assert.equal(shown(), null, 'gone as the pointer leaves');
    wrap.setDisabled('Choose another Anchor first.');
    over(wrap);
    await rested();
    assert.equal(said(), 'Text wrap|Choose another Anchor first.', 'and why it is off');
    document.dispatchEvent(new KeyboardEvent('keydown', { key: 'a' }));
    assert.equal(shown(), null, 'a key hides it');
    over(root);
});

test('a press on a control that is off says why at once, any other press hides it', (root) => {
    const wrap = button({ label: 'Wrap', disabled: 'Choose another Anchor first.' });
    const free = button({ label: 'Free' });
    root.append(wrap, free);
    press(wrap);
    assert.equal(said(), 'Choose another Anchor first.', 'the reason');
    press(free);
    assert.equal(shown(), null, 'hidden');
});

test('each control of a barred group says the group’s reason', (root) => {
    const group = document.createElement('fieldset');
    const make = button({ label: 'Download PDF' });
    group.append(make);
    root.append(group);
    bar(group, 'Trust this document first.');
    press(make);
    assert.equal(said(), 'Trust this document first.', 'the group’s');
    bar(group, '');
    press(make);
    assert.equal(shown(), null, 'usable again');
});

test('a control that cuts a text short says it whole while it does', async (root) => {
    const style = dropdown({
        label: 'Paragraph style',
        choices: () => [{ value: 'a', label: 'press.subsection-title-with-rule' }],
        value: 'a',
    });
    const value = style.trigger.querySelector('.kit-dropdown__value')!;
    root.append(style);
    style.style.width = '90px';
    over(value);
    await rested();
    assert.equal(said(), 'Paragraph style|press.subsection-title-with-rule', 'its value whole');
    over(root);
    style.style.width = '500px';
    over(value);
    await rested();
    assert.equal(said(), 'Paragraph style', 'its name alone where the value fits');
    over(root);
});

test('a tooltip in a dialog stands in it, over the page behind', async () => {
    const choose = button({ label: 'Choose', icon: 'pages', iconOnly: true });
    const d = dialog({ title: 'Reference', body: [choose] });
    d.open();
    try {
        over(choose);
        await rested();
        const r = shown()!.getBoundingClientRect();
        shown()!.style.pointerEvents = 'auto';
        const top = document.elementFromPoint(r.x + r.width / 2, r.y + r.height / 2);
        assert.ok(shown()!.contains(top), 'nothing covers it');
    } finally {
        over(document.body);
        d.close();
    }
});
