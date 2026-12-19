import { assert, test } from '../../testing/browser_harness';
import { dropdown } from './dropdown';

const key = (target: Element, k: string) =>
    target.dispatchEvent(new KeyboardEvent('keydown', { key: k, bubbles: true }));

test('a dropdown shows its value, lists its choices as it opens and reports a new one', (root) => {
    let choices = [
        { value: '', label: 'No style' },
        { value: 'body', label: 'body' },
    ];
    const d = dropdown({ label: 'Paragraph style', choices: () => choices, value: 'body' });
    root.append(d);
    assert.equal(d.trigger.textContent, 'body', 'the value by its label');
    assert.equal(d.trigger.getAttribute('aria-label'), 'Paragraph style', 'named');
    choices = [...choices, { value: 'lead', label: 'lead' }];
    d.trigger.click();
    const menu = d.querySelector('[role="menu"]') as HTMLElement;
    assert.ok(!menu.hidden, 'open');
    const items = [...menu.querySelectorAll('[role="menuitemcheckbox"]')] as HTMLElement[];
    assert.equal(items.map((i) => i.textContent).join(), 'No style,body,lead', 'asked anew');
    assert.equal(items[1]!.getAttribute('aria-checked'), 'true', 'the value ticked');
    assert.equal(document.activeElement, items[1], 'focus on the value');
    key(menu, 'Escape');
    assert.ok(menu.hidden, 'Escape closes');
    assert.equal(document.activeElement, d.trigger, 'and returns to the trigger');
});

test('choosing reports the value once; a mixed value says so', (root) => {
    const seen: string[] = [];
    const d = dropdown({
        label: 'Weight',
        choices: () => [
            { value: '400', label: 'Regular' },
            { value: '700', label: 'Bold' },
        ],
        value: null,
        onChange: (v) => seen.push(v),
    });
    root.append(d);
    assert.equal(d.trigger.textContent, 'Mixed', 'mixed');
    assert.ok(d.classList.contains('kit-dropdown--mixed'), 'shown as mixed');
    d.trigger.click();
    (d.querySelectorAll('[role="menuitemcheckbox"]')[1] as HTMLElement).click();
    assert.equal(seen.join(), '700', 'chosen');
    assert.equal(d.value, '700', 'now the value');
    assert.equal(d.trigger.textContent, 'Bold', 'shown by its label');
    d.trigger.click();
    (d.querySelectorAll('[role="menuitemcheckbox"]')[1] as HTMLElement).click();
    assert.equal(seen.join(), '700', 'the same value is not reported again');
    d.value = '550';
    assert.equal(d.trigger.textContent, '550', 'a value no choice lists, as written');
    d.setDisabled(true, 'Place the caret in text');
    assert.ok(d.trigger.disabled, 'disabled');
    assert.equal(d.trigger.dataset.tooltip, 'Place the caret in text', 'with its reason');
});

test('an open menu stands over a clipping row and changes no layout; scrolling closes it', (root) => {
    const row = document.createElement('div');
    row.style.cssText = 'width: 120px; height: 24px; overflow: hidden; display: flex';
    const d = dropdown({
        label: 'Fit',
        choices: () => [
            { value: 'none', label: 'None: placed as written' },
            { value: 'cover', label: 'Cover' },
        ],
        value: 'none',
    });
    row.append(d);
    root.append(row);
    const width = row.scrollWidth;
    const height = row.scrollHeight;
    d.trigger.click();
    const menu = d.querySelector('[role="menu"]') as HTMLElement;
    assert.ok(!menu.hidden, 'open');
    assert.equal(row.scrollWidth, width, 'the row as wide as before');
    assert.equal(row.scrollHeight, height, 'and as high');
    const item = menu.querySelector('[role="menuitemcheckbox"]') as HTMLElement;
    const at = item.getBoundingClientRect();
    assert.equal(
        document
            .elementFromPoint(at.x + at.width / 2, at.y + at.height / 2)
            ?.closest('[role="menu"]'),
        menu,
        'its items shown, not clipped by the row',
    );
    menu.dispatchEvent(new Event('scroll'));
    assert.ok(!menu.hidden, 'scrolling the menu keeps it open');
    document.dispatchEvent(new Event('scroll'));
    assert.ok(menu.hidden, 'scrolling the page closes it');
});
