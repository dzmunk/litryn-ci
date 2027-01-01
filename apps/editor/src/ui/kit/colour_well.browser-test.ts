import { assert, test } from '../../testing/browser_harness';
import { whyAt } from './barred';
import { colourWell } from './colour_well';

const swatches = [
    { name: 'Ink', colour: 'black' },
    { name: 'Accent', colour: 'rgb(42, 95, 204)' },
];
const key = (target: Element, k: string) =>
    target.dispatchEvent(new KeyboardEvent('keydown', { key: k, bubbles: true }));

test('a well opens its swatches, chooses one and closes', (root) => {
    const seen: (string | null)[] = [];
    const w = colourWell({
        label: 'Fill',
        kind: 'fill',
        value: 'Ink',
        swatches,
        none: true,
        test: 'kit.fill',
        onChange: (v) => seen.push(v),
    });
    root.append(w);
    const button = w.querySelector('button')!;
    assert.equal(button.getAttribute('aria-label'), 'Fill: Ink', 'named with its value');
    button.click();
    const pop = w.querySelector<HTMLElement>('[role="dialog"]')!;
    assert.ok(!pop.hidden, 'open');
    assert.equal(button.getAttribute('aria-expanded'), 'true', 'expanded');
    const all = [...pop.querySelectorAll<HTMLButtonElement>('[role="group"] button')];
    assert.equal(
        all.map((b) => b.getAttribute('aria-label')).join(),
        'None,Ink,Accent',
        'swatches',
    );
    assert.equal(document.activeElement, all[1], 'focus on the current swatch');
    key(all[1], 'ArrowRight');
    assert.equal(document.activeElement, all[2], 'arrows move');
    all[2].click();
    assert.ok(pop.hidden, 'closed');
    assert.equal(document.activeElement, button, 'focus returns');
    button.click();
    pop.querySelector<HTMLButtonElement>('[data-none]')!.click();
    assert.equal(seen.map(String).join('|'), 'Accent|null', 'each choice reported; None is null');
    assert.ok(w.hasAttribute('data-none'), 'None shown');
});

test('the hex field takes a colour and refuses what is not one', (root) => {
    const seen: (string | null)[] = [];
    const w = colourWell({
        label: 'Text colour',
        kind: 'text',
        swatches,
        onChange: (v) => seen.push(v),
    });
    root.append(w);
    w.querySelector('button')!.click();
    const hex = w.querySelector<HTMLInputElement>('input')!;
    hex.value = 'blue';
    key(hex, 'Enter');
    assert.ok(hex.hasAttribute('aria-invalid'), 'refused');
    const message = w.querySelector(`#${hex.getAttribute('aria-describedby')}`);
    assert.equal(message?.textContent, 'Not a colour: blue', 'and says why');
    hex.value = '#AA3300';
    key(hex, 'Enter');
    assert.equal(seen.join(), '#aa3300', 'taken, as Litryn writes it');
    assert.equal(w.value, '#aa3300', 'the value');
});

test('a well shows mixed and disabled, and Escape closes it', (root) => {
    const w = colourWell({ label: 'Stroke', kind: 'stroke', value: 'Ink', swatches });
    root.append(w);
    const button = w.querySelector('button')!;
    w.setMixed(true);
    assert.ok(w.hasAttribute('data-mixed'), 'mixed');
    assert.equal(button.getAttribute('aria-label'), 'Stroke: Mixed', 'says mixed');
    assert.equal(w.value, null, 'no one value');
    button.click();
    const pop = w.querySelector<HTMLElement>('[role="dialog"]')!;
    key(document.activeElement!, 'Escape');
    assert.ok(pop.hidden, 'Escape closes');
    button.click();
    w.setDisabled('');
    assert.ok(!pop.hidden, 'told again that it is enabled, it stays open');
    w.setDisabled('Select text first.');
    assert.ok(pop.hidden, 'disabled, it closes');
    assert.ok(button.disabled, 'disabled');
    assert.equal(whyAt(button), 'Select text first.', 'and says why');
});

test('its tooltip names the colour and what a choice is for', (root) => {
    const w = colourWell({ label: 'Colour', kind: 'text', value: 'Ink', swatches });
    root.append(w);
    const button = w.querySelector('button')!;
    w.setUse('for the selected text');
    assert.equal(button.dataset.tooltip, 'Colour: Ink, for the selected text', 'both');
    w.value = 'Accent';
    assert.equal(button.dataset.tooltip, 'Colour: Accent, for the selected text', 'as it changes');
    assert.equal(button.getAttribute('aria-label'), 'Colour: Accent', 'its name is the colour');
});
