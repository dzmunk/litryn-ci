import { assert, test } from '../../testing/browser_harness';
import { switchControl } from './switch';

test('a switch turns on and off, and a mixed switch turns on', (root) => {
    const seen: boolean[] = [];
    const s = switchControl({
        label: 'Hyphenate',
        checked: 'mixed',
        onChange: (on) => seen.push(on),
    });
    root.append(s);
    assert.equal(s.getAttribute('role'), 'switch', 'role');
    assert.ok(s.hasAttribute('data-mixed'), 'mixed shown');
    assert.equal(s.getAttribute('aria-label'), 'Hyphenate (mixed)', 'mixed named');
    s.click();
    assert.equal(s.getAttribute('aria-checked'), 'true', 'on');
    assert.ok(!s.hasAttribute('data-mixed'), 'no longer mixed');
    s.click();
    assert.equal(s.getAttribute('aria-checked'), 'false', 'off');
    assert.equal(seen.join(), 'true,false', 'each change reported');
});
