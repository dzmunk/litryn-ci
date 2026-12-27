import { assert, test } from '../../testing/browser_harness';
import { whenShown } from './dom';

/** Two frames: what a box change made the browser tell (a ResizeObserver's) has been told. */
const frames = () =>
    new Promise<void>((resolve) =>
        requestAnimationFrame(() => requestAnimationFrame(() => resolve())),
    );

test('a part whose code could not load when first shown loads when it is shown again', async (root) => {
    const part = document.createElement('div');
    part.style.height = '10px';
    part.hidden = true;
    root.append(part);
    let tries = 0;
    whenShown(part, async () => {
        if (++tries === 1) throw Error('connection dropped');
    });
    const show = async (shown: boolean) => {
        part.hidden = !shown;
        await frames();
    };
    await frames();
    assert.equal(tries, 0, 'nothing while hidden');
    await show(true);
    assert.equal(tries, 1, 'loaded once shown');
    await show(false);
    await show(true);
    assert.equal(tries, 2, 'loaded again once shown again');
    await show(false);
    await show(true);
    assert.equal(tries, 2, 'and once it has loaded, never again');
});
