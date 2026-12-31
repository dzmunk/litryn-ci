import { assert, test } from '../../testing/browser_harness';
import { sliderNumber } from './slider_number';

test('a slider number moves with its field and commits once on release', (root) => {
    const seen: string[] = [];
    const f = sliderNumber({
        label: 'Hyphen penalty',
        max: 1000,
        low: 'Better spacing',
        high: 'Fewer hyphens',
        onCommit: (v) => seen.push(v),
    });
    root.append(f.element);
    const slider = f.element.querySelector<HTMLInputElement>('input[type=range]')!;
    assert.equal(f.control.type, 'text', 'the field is the control');
    assert.equal(
        slider.getAttribute('aria-label'),
        'Hyphen penalty: Better spacing to Fewer hyphens',
        'the slider names both ends',
    );
    f.value = '100';
    assert.equal(slider.value, '32', 'a set value moves the slider on its square-root scale');
    f.value = '20000';
    assert.equal(slider.value, '100', 'a value past the high end stands there');
    assert.equal(f.value, '20000', 'and the field keeps it exactly');
    slider.value = '50';
    slider.dispatchEvent(new Event('input'));
    assert.equal(f.control.value, '250', 'dragging shows the value');
    assert.equal(seen.length, 0, 'nothing committed while dragging');
    slider.dispatchEvent(new Event('change'));
    assert.equal(seen.join(), '250', 'releasing commits once');
    f.control.value = '5';
    f.control.dispatchEvent(new Event('change'));
    assert.equal(slider.value, '7', 'a typed value moves the slider');
    f.setDisabled('This editor sets text line by line.');
    assert.ok(slider.disabled, 'disabled with its field');
    assert.ok(f.element.textContent!.includes('Fewer hyphens'), 'the high end is named');
});
