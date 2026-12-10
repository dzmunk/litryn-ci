import type { PublishingState } from '../../protocol';
import { assert, test } from '../../testing/browser_harness';
import { pageRow } from './page_row';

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

test('a paginate’s run of pages and a designed page each stand under their head', () => {
    const graph = {
        pages: [
            page('cover', null),
            page('@p', 0),
            page('plate', null, 0),
            page('@q', 0),
            page('@page5', null),
        ],
        flows: [{ id: 'report' }],
        frames: [],
        images: [],
        graphics: [],
    } as unknown as PublishingState;
    const heads = graph.pages.map(
        (_, index) =>
            pageRow(graph, index, () => null).li.querySelector<HTMLElement>(
                '[data-test="pages.group"]',
            )?.textContent ?? null,
    );
    assert.equal(
        JSON.stringify(heads),
        JSON.stringify([
            'cover · page',
            'report · paginate · 3 pages',
            null,
            null,
            'Page 5 · page',
        ]),
        'one head per run; a page written in the text is in its paginate’s run',
    );
});
