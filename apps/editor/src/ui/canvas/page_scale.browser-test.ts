import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import { scalePages, zoomFit } from './page_scale';

test('the pages fit their pane from the opening on, until a scale is chosen', async (root) => {
    const { store, writers } = createStore(initialState());
    writers.session.set({ document: '1' });
    const fitting = zoomFit(store);
    const view = document.createElement('iframe');
    view.style.border = '0';
    const sized = (width: number, height: number) => {
        view.style.width = `${width + 48}px`;
        view.style.height = `${height + 48}px`;
    };
    sized(800, 1000);
    root.append(view);
    const page = (width: number, height: number) => ({
        viewport: { paper: { width, height } },
    });
    const pages = [page(800, 1000)];
    assert.equal(fitting.scale(pages, view), 1, 'the page whole, a margin round it');
    assert.equal(fitting.scale(pages, view), null, 'made once for pages of that size');
    assert.equal(fitting.resized(view), false, 'the pane as it was');
    sized(400, 1000);
    assert.equal(fitting.resized(view), true, 'a narrower pane, as beside Source');
    assert.equal(fitting.scale(pages, view), 0.5, 'half as wide');
    sized(400, 250);
    assert.equal(fitting.resized(view), false, 'as Problems opens under it');
    const more = [...pages, page(1600, 100)];
    assert.equal(fitting.scale(more, view), 0.25, 'a wider page is fitted too');
    // The width alone, whatever the height.
    fitting.choose('width');
    assert.equal(fitting.scale(pages, view), 0.5, 'the page wider than the pane is high');
    assert.equal(fitting.fit, 'width', 'and it is told');
    // A scale chosen stays through any change of the pane.
    fitting.choose(null);
    sized(100, 100);
    assert.equal(fitting.resized(view), false, 'the pane follows nothing');
    assert.equal(fitting.scale(pages, view), null, 'the scale chosen');
    // Until another document opens.
    writers.session.set({ document: '2' });
    await Promise.resolve();
    assert.equal(fitting.fit, 'page', 'whole again');
    assert.equal(fitting.scale(pages, view), 0.1, 'in the pane as it is');
    view.remove();
});

test('a page is scaled when it is drawn, its size or its place changes, and left alone else', () => {
    const section = document.createElement('section'),
        svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg'),
        size = (width: number, height: number) => ({
            width,
            height,
            paper: { width: 559, height: 794 },
        });
    section.dataset.spread = 'last';
    section.setAttribute('style', '--spread-left:40px'); // As native output writes it.
    section.append(svg);
    const page = { section, svg, viewport: size(560, 810), attributes: {} };
    const shown = () =>
        [svg.style.width, svg.style.height, section.style.getPropertyValue('--spread-left')].join();
    scalePages([page], 2);
    assert.equal(shown(), '1120px,1620px,80px', 'the drawing and its place in the spread');
    svg.style.width = '7px';
    scalePages([{ ...page }], 2);
    assert.equal(shown(), '7px,1620px,80px', 'not written again');
    scalePages([{ ...page, viewport: size(600, 810) }], 2);
    assert.equal(shown(), '1200px,1620px,80px', 'a larger drawing');
    // An edit gave the section its place again.
    section.setAttribute('style', '--spread-left:30px');
    scalePages([{ ...page, viewport: size(600, 810), attributes: {} }], 2);
    assert.equal(shown(), '1200px,1620px,60px', 'its new place');
    scalePages([page], 1);
    assert.equal(shown(), '560px,810px,30px', 'another zoom');
});
