import { assert, test } from '../../testing/browser_harness';
import { whyAt } from './barred';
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
    d.setDisabled('Place the caret in text');
    assert.ok(d.trigger.disabled, 'disabled');
    assert.equal(whyAt(d.trigger), 'Place the caret in text', 'with its reason');
});

test('a list opens on the value in force while nothing is chosen, else on the first to choose', (root) => {
    const seen: string[] = [];
    const d = dropdown({
        label: 'Direction',
        choices: () => [
            { value: 'auto', label: 'From its text', disabled: 'It is so already.' },
            { value: 'ltr', label: 'Left to right' },
            { value: 'rtl', label: 'Right to left' },
        ],
        placeholder: 'Right to left',
        onChange: (v) => seen.push(v),
    });
    root.append(d);
    const at = () => document.activeElement!.textContent;
    d.trigger.click();
    assert.equal(at(), 'Right to left', 'the one in force');
    key(document.activeElement!, 'Escape');
    d.value = 'auto';
    d.trigger.click();
    assert.equal(at(), 'Left to right', 'the one chosen cannot be chosen again');
    key(document.activeElement!, 'ArrowDown');
    key(document.activeElement!, 'Enter');
    assert.equal(seen.join(), 'rtl', 'chosen with the keys');
});

const fit = () =>
    dropdown({
        label: 'Fit',
        choices: () => [
            { value: 'none', label: 'None: placed as written' },
            { value: 'cover', label: 'Cover' },
        ],
        value: 'none',
    });

/** The open menu's place against its trigger: the gap below it, or above it when negative, and
 * how far its left edge stands from the trigger's. */
const against = (d: ReturnType<typeof fit>) => {
    const menu = d.querySelector('[role="menu"]') as HTMLElement;
    const m = menu.getBoundingClientRect();
    const t = d.trigger.getBoundingClientRect();
    return { below: m.top - t.bottom, above: t.top - m.bottom, left: m.left - t.left, menu };
};

test('an open menu stands over a clipping row and changes no layout', (root) => {
    const row = document.createElement('div');
    row.style.cssText = 'width: 120px; height: 24px; overflow: hidden; display: flex';
    const d = fit();
    row.append(d);
    root.append(row);
    const width = row.scrollWidth;
    const height = row.scrollHeight;
    d.trigger.click();
    const { menu, below, left } = against(d);
    assert.ok(!menu.hidden, 'open');
    assert.equal(row.scrollWidth, width, 'the row as wide as before');
    assert.equal(row.scrollHeight, height, 'and as high');
    assert.ok(below >= 0 && below < 8 && Math.abs(left) < 1, 'under its trigger');
    const item = menu.querySelector('[role="menuitemcheckbox"]') as HTMLElement;
    const at = item.getBoundingClientRect();
    assert.equal(
        document
            .elementFromPoint(at.x + at.width / 2, at.y + at.height / 2)
            ?.closest('[role="menu"]'),
        menu,
        'its items shown, not clipped by the row',
    );
});

test('an open menu follows its trigger as its pane scrolls, and stays open', (root) => {
    const pane = document.createElement('div');
    pane.style.cssText = 'height: 80px; overflow: auto';
    const tall = document.createElement('div');
    tall.style.cssText = 'height: 400px; padding-top: 30px';
    const d = fit();
    tall.append(d);
    pane.append(tall);
    root.append(pane);
    d.trigger.click();
    pane.scrollTop = 20;
    pane.dispatchEvent(new Event('scroll'));
    const { menu, below, left } = against(d);
    assert.ok(!menu.hidden, 'still open');
    assert.ok(below >= 0 && below < 8 && Math.abs(left) < 1, 'under its trigger where it moved');
    menu.dispatchEvent(new Event('scroll'));
    assert.ok(!menu.hidden, 'scrolling the menu keeps it open');
});

test('inside a transformed box the menu stands against its trigger', (root) => {
    const moved = document.createElement('div');
    moved.style.cssText = 'transform: translate(37px, 23px)';
    const d = fit();
    moved.append(d);
    root.append(moved);
    d.trigger.click();
    const { below, left } = against(d);
    assert.ok(below >= 0 && below < 8 && Math.abs(left) < 1, 'under its trigger');
});

test('at the foot of the window the menu opens over its trigger, within the window', (root) => {
    const foot = document.createElement('div');
    foot.style.cssText = 'position: fixed; left: 10px; bottom: 2px';
    const d = fit();
    foot.append(d);
    root.append(foot);
    d.trigger.click();
    const { above, left, menu } = against(d);
    assert.ok(above >= 0 && above < 8 && Math.abs(left) < 1, 'over its trigger');
    assert.ok(menu.getBoundingClientRect().top >= 0, 'within the window');
});

test('its tooltip says what a choice is for, and disabled also why it cannot be made', (root) => {
    const d = dropdown({ label: 'Font', choices: () => [] });
    root.append(d);
    const said = () => d.trigger.dataset.tooltip;
    assert.equal(said(), 'Font', 'its name');
    d.setUse('for the selected text');
    assert.equal(said(), 'Font, for the selected text', 'and what a choice is for');
    d.setDisabled('Select text first');
    assert.equal(said(), 'Font, for the selected text', 'still its name');
    assert.equal(whyAt(d.trigger), 'Select text first', 'and why it is off');
    d.setDisabled('');
    assert.equal(whyAt(d.trigger), '', 'usable again');
});
