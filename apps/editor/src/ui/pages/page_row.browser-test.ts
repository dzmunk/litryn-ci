import type { PublishingState } from '../../protocol';
import { assert, test } from '../../testing/browser_harness';
import { pageRow } from './page_row';
import { type PageThumbnails, pageThumbnails } from './page_thumbnails';

const none = { add: () => undefined } as unknown as PageThumbnails;

/** A list of one page, its miniature yet to be given to the thumbnails. */
function oneRow() {
    const list = document.createElement('ol'),
        row = document.createElement('li'),
        miniature = document.createElement('span');
    miniature.className = 'page-row__miniature';
    row.append(miniature);
    list.append(row);
    return { list, miniature };
}

const inch = { numerator: '1', denominator: '1' };
const page = (id: string, flow: number | null, written: number | null = null) => ({
    id,
    width: inch,
    height: inch,
    flow,
    written,
    occurrence: 1,
    label: '',
    side: null,
    opening: null,
    spread: null,
});

test('a text flow’s run of pages and a designed page each stand under their head', () => {
    const graph = {
        pages: [
            page('cover', null),
            page('@p', 0),
            page('plate', null, 0),
            page('@q', 0),
            page('@page5', null),
            page('@@paginate1/1', 1),
        ],
        flows: [{ id: 'report' }, { id: '@paginate1' }],
        frames: [],
        images: [],
        graphics: [],
    } as unknown as PublishingState;
    const heads = graph.pages.map(
        (_, index) =>
            pageRow(graph, index, [[], [], []], new Map(), none).li.querySelector<HTMLElement>(
                '[data-test="pages.group"]',
            )?.textContent ?? null,
    );
    assert.equal(
        JSON.stringify(heads),
        JSON.stringify([
            'cover · page',
            // No break inside "Text flow" or the count.
            'Text\u00a0flow · report · 3\u00a0pages',
            null,
            null,
            'Page 5 · page',
            'Text\u00a0flow 1 · 1\u00a0page',
        ]),
        'an embedded page shares its text flow’s heading',
    );
    const row = pageRow(graph, 5, [[], [], []], new Map(), none);
    assert.equal(
        row.button.dataset.tooltip,
        'Laid out from text flow 1. Set its pages in Properties.',
        'the page names its unnamed flow by number',
    );
    assert.ok(
        row.head!.dataset.tooltip!.startsWith('Text flow 1'),
        'the flow head uses the same number',
    );
});

test('a page’s thumbnail greeks its lines once in view and at rest, a heading’s darker', async () => {
    let reads = 0;
    // A one-inch page: a heading's tall line, then two of text.
    const lines = [
        [0.1, 0.9, 0.2, 0.12, 'black'],
        [0.1, 0.9, 0.5, 0.05, 'black'],
        [0.1, 0.6, 0.6, 0.05, 'black'],
    ];
    const view = {
        litrynPreview: { publication: '7' },
        litrynPageLines: (publication: string, page: number) =>
            publication === '7' && page === 0 && ++reads ? lines : null,
    };
    const { list, miniature } = oneRow();
    const thumbnails = pageThumbnails(
        list,
        () => ({ contentWindow: view }) as unknown as HTMLIFrameElement,
    );
    miniature.style.cssText = 'display: block; position: relative; width: 52px; height: 52px';
    document.body.append(list);
    thumbnails.add(miniature, 0, [1, 1]);
    assert.equal(reads, 0, 'nothing is read before the publications rest');
    await new Promise((done) => setTimeout(done, 700));
    assert.equal(reads, 1, 'read once, at rest');
    const canvas = miniature.querySelector('canvas')!;
    const pixel = (y: number) =>
        canvas.getContext('2d')!.getImageData(canvas.width / 2, Math.floor(y * canvas.height), 1, 1)
            .data[3];
    assert.ok(pixel(0.19) > 0 && pixel(0.49) > 0, 'the heading and the text are drawn');
    assert.equal(pixel(0.35), 0, 'nothing between lines');
    // The same publication again draws nothing.
    thumbnails.drop(miniature);
    thumbnails.add(miniature, 0, [1, 1]);
    await new Promise((done) => setTimeout(done, 700));
    assert.equal(reads, 1, 'a page shown already is not read again');
    miniature.remove();
});

test('a page’s thumbnail shows its shapes and its pictures under its lines', async (root) => {
    // A picture red above and blue below, defined as the preview holds it.
    const halves = document.createElement('canvas');
    [halves.width, halves.height] = [8, 8];
    for (const [half, colour] of ['#ff0000', '#0000ff'].entries()) {
        const context = halves.getContext('2d')!;
        context.fillStyle = colour;
        context.fillRect(0, 4 * half, 8, 4);
    }
    const id = `litryn-image-${'0123456789abcdef'.repeat(4)}`;
    const definition = new DOMParser().parseFromString(
        `<svg width="0" height="0" aria-hidden="true"><defs><symbol id="${id}" viewBox="0 0 8 8" preserveAspectRatio="none"><image width="8" height="8" style="image-orientation:none" preserveAspectRatio="none" href="${halves.toDataURL()}"/></symbol></defs></svg>`,
        'text/html',
    ).body.firstElementChild!;
    // On a one-inch page the picture fills the left half; at the right a green shape stands under
    // a white line, in a group that takes it a quarter down.
    const markup =
        '<rect class="paper" x="0" y="0" width="1" height="1" fill="white" pointer-events="none"/><g data-glyphs=""/>' +
        `<svg data-image="1" x="0" y="0" width="0.5" height="1" viewBox="0 0 0.5 1" overflow="hidden"><use x="0" y="0" width="0.5" height="1" href="#${id}"/></svg>` +
        '<g data-scope="1" transform="matrix(1 0 0 1 0 0.25)"><path data-graphic="1" d="M 0.5 0 L 1 0 L 1 0.5 L 0.5 0.5 Z" fill="#008000"/></g>';
    const view = {
        litrynPreview: { publication: '7' },
        litrynPageLines: () => [[0.6, 0.9, 0.5, 0.05, 'white']],
        litrynPageShapes: () => ({ markup, pictures: new Map([[id, definition]]) }),
    };
    const { list, miniature } = oneRow();
    const thumbnails = pageThumbnails(
        list,
        () => ({ contentWindow: view }) as unknown as HTMLIFrameElement,
    );
    miniature.style.cssText = 'display: block; position: relative; width: 60px; height: 60px';
    root.append(list);
    thumbnails.add(miniature, 0, [1, 1]);
    const canvas = miniature.querySelector('canvas')!;
    const at = (x: number, y: number) =>
        canvas
            .getContext('2d')!
            .getImageData(Math.floor(x * canvas.width), Math.floor(y * canvas.height), 1, 1)
            .data.slice(0, 3);
    for (let tries = 0; tries < 40 && at(0.25, 0.25).join() !== '255,0,0'; ++tries)
        await new Promise((done) => setTimeout(done, 100));
    assert.equal(at(0.25, 0.25).join(), '255,0,0', 'the picture’s upper half');
    assert.equal(at(0.25, 0.75).join(), '0,0,255', 'and its lower half');
    assert.equal(at(0.75, 0.65).join(), '0,128,0', 'the shape, where its group takes it');
    assert.equal(at(0.75, 0.1).join(), '255,255,255', 'the paper beside it');
    const [red, green, blue] = at(0.75, 0.49);
    assert.ok(red! > 50 && green! > 128 && blue! > 50, 'a line in its own colour over the shape');
});
