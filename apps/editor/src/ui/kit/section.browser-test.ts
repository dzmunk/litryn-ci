import { assert, test } from '../../testing/browser_harness';
import { panelSection } from './section';

test('a section collapses and tells its container', (root) => {
    const s = panelSection({ title: 'Character', overrides: 2, test: 'kit.section' });
    root.append(s);
    let told = 0;
    root.addEventListener('kit-section-toggle', () => told++);
    const head = s.querySelector('button')!;
    head.click();
    assert.equal(head.getAttribute('aria-expanded'), 'false', 'collapsed');
    assert.ok(s.body.hidden, 'body hidden');
    assert.equal(told, 1, 'told');
    assert.equal(s.dataset.overrides, '2', 'overrides counted');
});

test('an Enabled switch sits beside the header and dims the body while off', (root) => {
    const seen: boolean[] = [];
    const s = panelSection({
        title: 'Drop cap',
        enabled: false,
        enabledTest: 'kit.drop-cap',
        onEnabled: (on) => seen.push(on),
    });
    root.append(s);
    const head = s.querySelector('.kit-section__head')!;
    assert.ok(!head.contains(s.enabled!), 'not inside the header button');
    assert.equal(s.enabled!.getAttribute('aria-label'), 'Drop cap enabled', 'named');
    assert.ok(s.hasAttribute('data-off'), 'off');
    s.enabled!.click();
    assert.ok(!s.hasAttribute('data-off'), 'on');
    assert.equal(seen.join(), 'true', 'reported');
    s.enabled!.checked = 'mixed';
    assert.ok(!s.hasAttribute('data-off'), 'a mixed section is not off');
    s.enabled!.checked = false;
    assert.ok(s.hasAttribute('data-off'), 'set off by the model');
    assert.equal(seen.length, 1, 'a set state is not reported');
});
