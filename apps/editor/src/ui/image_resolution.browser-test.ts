import { assert, test } from '../testing/browser_harness';
import { showResolution } from './image_resolution';

test('effective resolution rates the weaker axis and clears when no reading exists', (root) => {
    const reading = document.createElement('span');
    root.append(reading);
    for (const [x, y, text, quality] of [
        [200, 200, '200 ppi', 'good'],
        [310, 199, '310 × 199 ppi · Check size', 'check'],
        [150, 460, '150 × 460 ppi · Check size', 'check'],
        [300, 149, '300 × 149 ppi · Low', 'low'],
        [0, 0, '0 ppi · Low', 'low'],
    ] as const) {
        showResolution(reading, [x, y]);
        assert.equal(reading.hidden, false, 'measurable placement');
        assert.equal(reading.textContent, 'Effective resolution ' + text, 'shown axes');
        assert.equal(reading.dataset.quality, quality, 'weakest axis');
    }
    showResolution(reading, undefined);
    assert.equal(reading.hidden, true, 'no reading');
    assert.equal(reading.textContent, '', 'no old text');
    assert.equal(reading.dataset.quality, undefined, 'no old rating');
});
