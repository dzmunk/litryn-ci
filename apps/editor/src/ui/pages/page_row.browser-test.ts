import type { PublishingState } from '../../protocol';
import { assert, test } from '../../testing/browser_harness';
import { pageRow } from './page_row';
import { type PageThumbnails, pageThumbnails } from './page_thumbnails';

const none = { add: () => undefined } as unknown as PageThumbnails;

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
            pageRow(graph, index, () => null, none).li.querySelector<HTMLElement>(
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
    const row = pageRow(graph, 5, () => null, none);
    assert.equal(
        row.button.title,
        'Laid out from text flow 1. Set its pages in Properties.',
        'the page names its unnamed flow by number',
    );
    assert.ok(row.head!.title.startsWith('Text flow 1'), 'the flow head uses the same number');
});

test('a page’s thumbnail greeks its lines once in view and at rest, a heading’s darker', async () => {
    let reads = 0;
    // A one-inch page: a heading's tall line, then two of text.
    const lines = [
        [0.1, 0.9, 0.2, 0.12],
        [0.1, 0.9, 0.5, 0.05],
        [0.1, 0.6, 0.6, 0.05],
    ];
    const view = {
        litrynPreview: { publication: '7' },
        litrynPageLines: (publication: string, page: number) =>
            publication === '7' && page === 0 && ++reads ? lines : null,
    };
    const thumbnails = pageThumbnails(
        () => ({ contentWindow: view }) as unknown as HTMLIFrameElement,
    );
    const miniature = document.createElement('span');
    miniature.style.cssText = 'display: block; position: relative; width: 52px; height: 52px';
    document.body.append(miniature);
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
