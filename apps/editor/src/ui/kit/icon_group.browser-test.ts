import { assert, test } from '../../testing/browser_harness';
import { iconGroup } from './icon_group';

test('an icon group toggles each button and is one Tab stop', (root) => {
    const seen: string[] = [];
    const g = iconGroup({
        label: 'Character',
        items: [
            { value: 'strong', label: 'Strong', icon: 'bold', keys: 'Ctrl+B', test: 'kit.strong' },
            { value: 'emph', label: 'Emphasis', icon: 'italic', keys: 'Ctrl+I' },
            { value: 'strike', label: 'Strike', icon: 'strikethrough' },
        ],
        onToggle: (value, on) => seen.push(`${value}:${on}`),
    });
    root.append(g);
    const [strong, emph, strike] = [...g.querySelectorAll('button')];
    assert.equal(g.getAttribute('role'), 'toolbar', 'a toolbar');
    assert.equal(strong.getAttribute('aria-label'), 'Strong', 'named');
    assert.equal(strong.dataset.tooltip, 'Strong (Ctrl+B)', 'the keys in the tooltip');
    assert.equal([strong, emph, strike].map((b) => b.tabIndex).join(), '0,-1,-1', 'one Tab stop');
    strong.focus();
    strong.dispatchEvent(new KeyboardEvent('keydown', { key: 'ArrowLeft', bubbles: true }));
    assert.equal(document.activeElement, strike, 'arrows wrap');
    strike.click();
    assert.equal(seen.join(), 'strike:true', 'a press reported');
    g.show({ strong: true, emph: 'mixed' });
    const states = [strong, emph, strike].map((b) => b.getAttribute('aria-pressed'));
    assert.equal(states.join(), 'true,mixed,false', 'shows the selection');
});
