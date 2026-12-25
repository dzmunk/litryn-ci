// The handles standing in while a publication's graph is read (frame_tools.ts `installStandIns`):
// on a page that stands as the graph drew it, the page's objects keep their handles, the elements
// drawn before with the keyboard where it was, for an installation never kept, where a press waits
// for the next; on a page drawn anew none, since only the unread graph places them there.
import type { PublishingState } from '../../protocol';
import { assert, test } from '../../testing/browser_harness';
import { installHandles, installStandIns } from './frame_tools';
import { gestureState, type CanvasContext, type Installation } from './installation';
import { KeptElements } from './kept';
import { svgFactory } from './svg';

const NS = 'http://www.w3.org/2000/svg';
const inches = (value: number) => ({ numerator: String(value), denominator: '1' });

/** Frame `id` of the story `article` on page `page`, the tree's node `node`. */
const frame = (id: string, page: number, node: number) => ({
    id,
    story: 'article',
    node,
    page,
    paint: 0,
    generated: false,
    lengths: [inches(1), inches(1), inches(3), inches(1)],
});
/** A graph of two pages, the article threaded from `lead` on the first to `continued`. */
const graph = {
    outcome: 0,
    frames: [frame('lead', 0, 0), frame('continued', 1, 1)],
    graphics: [],
    images: [],
    layers: [],
    stories: [{ id: 'article' }],
    owners: [{ kind: 'page' }, { kind: 'page' }],
    nodes: [
        { kind: 'frame', owner: 0, parent: null, id: 'lead' },
        { kind: 'frame', owner: 1, parent: null, id: 'continued' },
    ],
    pages: [{ id: 'opening' }, { id: 'continuation' }],
} as unknown as PublishingState;

/** A page as a publication paints it: eight inches by ten, ten pixels to the inch. */
function page(root: HTMLElement) {
    const svg = document.createElementNS(NS, 'svg');
    svg.setAttribute('class', 'page');
    svg.setAttribute('viewBox', '0 0 8 10');
    svg.setAttribute('width', '80');
    svg.setAttribute('height', '100');
    root.append(svg);
    return svg;
}

/** The select tool's canvas on two pages in `root`; `draw` draws it over `pages` as the graph's
 * installation does, or standing in on those that stand (`stands`), as overlay.ts does. */
function canvas(root: HTMLElement) {
    const kept = new KeptElements();
    const g = gestureState(() => {});
    let lifetime = new AbortController();
    const context = {
        ...{ key: 'p', document: 'd', revision: '1', graph, root: document, tool: 'select' },
    } as unknown as CanvasContext;
    const draw = (pages: SVGSVGElement[], stands?: Set<SVGSVGElement>) => {
        lifetime.abort();
        lifetime = new AbortController();
        const current = () => !stands;
        const inst: Installation = {
            context,
            pages,
            near: new Set(pages),
            held: new Set(),
            signal: lifetime.signal,
            svg: svgFactory(document),
            ports: { select() {} } as unknown as Installation['ports'],
            report() {},
            current,
            kept: current,
            take: (parent, key, name) => kept.take(parent, key, name),
            keepCopy: (parent, key, copy) => kept.keepCopy(parent, key, copy),
            add() {},
            ...(stands ? { standIn: stands } : {}),
        };
        kept.begin(inst.svg);
        if (stands) installStandIns(inst, g, false);
        else installHandles(inst, g);
        kept.settle();
    };
    return { pages: [page(root), page(root)], draw, g };
}

const handle = (svg: SVGSVGElement, key: string) =>
    svg.querySelector<SVGGElement>(`[data-publishing-object="${key}"]`);

test("standing in, a page that stands keeps its objects' handles, the keyboard with them, and a page drawn anew has none", (root) => {
    const c = canvas(root);
    const [first, second] = c.pages as [SVGSVGElement, SVGSVGElement];
    c.draw(c.pages);
    const lead = handle(first, 'lead')!;
    assert.ok(lead && handle(second, 'continued'), "the graph's installation draws both");
    lead.focus();
    assert.equal(document.activeElement, lead, 'lead has the keyboard');
    // The quiet completion paints the second page anew; its graph is still read.
    const fresh = document.createElementNS(NS, 'svg');
    for (const name of ['class', 'viewBox', 'width', 'height'])
        fresh.setAttribute(name, second.getAttribute(name)!);
    second.replaceWith(fresh);
    c.draw([first, fresh], new Set([first]));
    assert.equal(handle(first, 'lead'), lead, "lead's handle is the one drawn before");
    assert.equal(document.activeElement, lead, 'with the keyboard');
    assert.equal(lead.getAttribute('tabindex'), '0', 'still one the keyboard reaches');
    assert.equal(handle(fresh, 'continued'), null, 'none on the page drawn anew');
    // The installation of the graph read draws both again, lead's still the same.
    c.draw([first, fresh]);
    assert.equal(handle(first, 'lead'), lead, 'kept by the installation that follows');
    assert.ok(handle(fresh, 'continued'), 'and the new page has its handle');
});

test("standing in where a page was added before them, no page stands: none of the page's objects has a handle", (root) => {
    const c = canvas(root);
    const [first, second] = c.pages as [SVGSVGElement, SVGSVGElement];
    c.draw(c.pages);
    const before = page(root);
    first.before(before);
    // Each page stands at another index than the graph names: none stands.
    c.draw([before, first, second], new Set());
    assert.equal(root.querySelectorAll('[data-publishing-object]').length, 0, 'no handle drawn');
});
