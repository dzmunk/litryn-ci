import { assert, test } from '../../testing/browser_harness';
import { button, toggleButton } from './button';

test('a button carries its hook, its name and its states', (root) => {
    let clicks = 0;
    const b = button({ label: 'Apply', test: 'kit.button', onClick: () => clicks++ });
    root.append(b);
    assert.equal(b.dataset.test, 'kit.button', 'hook');
    assert.equal(b.textContent, 'Apply', 'visible name');
    b.click();
    assert.equal(clicks, 1, 'a click acts');
    b.setLoading(true);
    const turns = () => getComputedStyle(b, '::after').content !== 'none';
    assert.ok(b.disabled && b.ariaBusy === 'true' && turns(), 'loading is busy and inert');
    b.click();
    assert.equal(clicks, 1, 'a loading button does not act');
    b.setLoading(false);
    assert.ok(!b.disabled && !b.hasAttribute('aria-busy') && !turns(), 'loading ends');
    b.ariaBusy = 'false';
    assert.ok(!turns(), 'said not to be at work, it shows none');
});

test('an icon-only button is named by its label', (root) => {
    const b = button({ label: 'Find', icon: 'search', iconOnly: true });
    root.append(b);
    assert.equal(b.getAttribute('aria-label'), 'Find', 'accessible name');
    assert.ok(b.querySelector('svg'), 'icon drawn');
    assert.ok(b.getBoundingClientRect().width > 0, 'laid out with the stylesheet');
});

test('a toggle reports pressed, unpressed and mixed', (root) => {
    const seen: boolean[] = [];
    const t = toggleButton({ label: 'Strong', pressed: 'mixed', onToggle: (p) => seen.push(p) });
    root.append(t);
    assert.equal(t.getAttribute('aria-pressed'), 'mixed', 'mixed');
    t.click();
    assert.equal(t.getAttribute('aria-pressed'), 'true', 'a click from mixed presses');
    t.click();
    assert.equal(t.getAttribute('aria-pressed'), 'false', 'a second click releases');
    assert.equal(seen.join(), 'true,false', 'each toggle reported');
});
