import { assert, test } from '../../testing/browser_harness';
import { createSplitter } from './splitter';

test('the splitter shares the centre between a quarter and three quarters', (root) => {
    const splitter = createSplitter();
    root.append(splitter.root);
    splitter.show();
    const r = splitter.root;
    assert.equal(r.dataset.test, 'view.splitter', 'hook');
    assert.equal(r.getAttribute('role'), 'separator', 'role');
    assert.equal(r.getAttribute('aria-valuenow'), '45', 'starts at 45 %');
    assert.equal(root.style.getPropertyValue('--split'), '45%', 'the centre reads its width');
    r.dispatchEvent(new KeyboardEvent('keydown', { key: 'ArrowRight', bubbles: true }));
    assert.equal(r.getAttribute('aria-valuenow'), '47', '→ widens the pane two percent');
    for (let i = 0; i < 40; i++)
        r.dispatchEvent(new KeyboardEvent('keydown', { key: 'ArrowLeft', bubbles: true }));
    assert.equal(r.getAttribute('aria-valuenow'), '25', 'never narrower than a quarter');
    assert.equal(root.style.getPropertyValue('--split'), '25%', 'the centre follows');
});
