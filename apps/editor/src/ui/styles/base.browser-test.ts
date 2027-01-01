// The element rules every part of the app shares (base.css), where a page can show them.
import { assert, test } from '../../testing/browser_harness';

test('what stands out past the window is never scrolled to, and the app stays where it is', async (root) => {
    for (const position of ['relative', 'absolute']) {
        const out = document.createElement('button');
        Object.assign(out.style, {
            position,
            left: `${innerWidth + 200}px`,
            top: `${innerHeight + 200}px`,
        });
        root.append(out);
        out.scrollIntoView({ block: 'center', inline: 'center' });
        out.focus();
        await new Promise((done) => requestAnimationFrame(done));
        const { left, top } = document.body.getBoundingClientRect();
        assert.equal(`${scrollX},${scrollY}`, '0,0', `${position}: the window`);
        assert.equal(`${left},${top}`, '0,0', `${position}: the app in it`);
        out.remove();
    }
});
