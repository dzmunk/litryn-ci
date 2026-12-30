import { assert, test } from '../../testing/browser_harness';
import { paintField } from './paint_field';

test('a paint field commits a typed paint or a chosen swatch, its well showing it', (root) => {
    const seen: string[] = [];
    const f = paintField({ label: 'Colour', onCommit: (v) => seen.push(v) });
    f.setSwatches([
        { name: 'black', colour: '#000' },
        { name: 'tide', colour: '#1e3c5a' },
    ]);
    root.append(f.element);
    assert.equal(f.element.querySelector('input'), f.control, 'the text is the first input');
    f.control.value = 'linen';
    f.control.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter' }));
    assert.equal(seen.join(), 'linen', 'typed, committed as typed');
    f.value = 'tide';
    const well = f.element.querySelector<HTMLElement>('.kit-colour-well')!;
    assert.equal(well.style.getPropertyValue('--kit-paint'), '#1e3c5a', 'the well shows it');
    const list = f.element.querySelector<HTMLButtonElement>('.kit-paint-field__list button')!;
    list.click();
    const black = [
        ...root.ownerDocument.querySelectorAll<HTMLButtonElement>('.kit-menu__item'),
    ].find((b) => b.textContent?.includes('black'))!;
    black.click();
    assert.equal(seen.join(), 'linen,black', 'a swatch chosen from the list');
    assert.equal(f.value, 'black', 'shown');
    f.value = '';
    f.setInForce('tide');
    assert.equal(f.control.placeholder, 'tide', 'empty, the paint in force stands muted');
    assert.ok(well.hasAttribute('data-in-force'), 'in the well too');
    assert.equal(well.style.getPropertyValue('--kit-paint'), '#1e3c5a', 'in its colour');
    f.value = 'black';
    f.setInForce('');
    assert.ok(!well.hasAttribute('data-in-force'), 'a paint written is shown as one');
    f.setNone(true);
    f.element.querySelector<HTMLButtonElement>('.kit-paint-field__list button')!.click();
    const items = [...root.ownerDocument.querySelectorAll<HTMLButtonElement>('.kit-menu__item')];
    const none = items.filter((b) => b.textContent === 'None');
    assert.equal(none.length, 1, 'None where it is a choice');
    none[0].click();
    assert.equal(seen.join(), 'linen,black,none', 'committed as the document writes it');
    assert.ok(well.hasAttribute('data-none'), 'the well shows no paint');
    f.value = '';
    f.setInForce('none');
    well.querySelector<HTMLButtonElement>('.kit-colour-well__button')!.click();
    well.querySelector<HTMLButtonElement>('.kit-colour-well__swatch[data-none]')!.click();
    assert.equal(seen.length, 3, 'None where there is none already is no change');
    f.setNone(false);
    f.setDisabled('A line has no fill.');
    assert.ok(list.disabled || !list.isConnected, 'disabled with the field');
});
