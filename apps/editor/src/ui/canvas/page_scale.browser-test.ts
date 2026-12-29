import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import { pageSizes, zoomFit } from './page_scale';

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
    const page = (width: number, height: number) => ({ paper: { width, height } });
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

test('a page is as large as its paper, whatever stands off it', () => {
    const doc = document.implementation.createHTMLDocument('');
    const main = doc.createElement('main');
    main.id = 'document';
    doc.body.append(main);
    const drawn = (attributes: Record<string, string>) => {
        const svg = doc.createElementNS('http://www.w3.org/2000/svg', 'svg');
        for (const [name, value] of Object.entries(attributes)) svg.setAttribute(name, value);
        main.append(svg);
    };
    drawn({ class: 'page', width: '559', height: '794' });
    drawn({ class: 'page', width: '560', height: '809', 'data-paper': '559 794' });
    const [plain, wide] = pageSizes(doc);
    for (const page of [plain!, wide!])
        assert.equal(`${page.paper.width} by ${page.paper.height}`, '559 by 794', 'its paper');
    assert.equal(wide!.height, 809, 'and its drawing');
});
