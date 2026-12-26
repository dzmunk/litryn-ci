// Two pages with a threaded story's frame on each, and the canvas's handles drawn over them as an
// installation draws them (ui/canvas/overlay.ts), for the component tests of what is pressed there.
import type { PublishingState } from '../protocol';
import { installHandles, installStandIns } from '../ui/canvas/frame_tools';
import {
    gestureState,
    type CanvasContext,
    type CanvasPorts,
    type Installation,
} from '../ui/canvas/installation';
import { KeptElements } from '../ui/canvas/kept';
import { svgFactory } from '../ui/canvas/svg';

const NS = 'http://www.w3.org/2000/svg';
const inches = (value: number) => ({ numerator: String(value), denominator: '1' });

/** Frame `id` of the story `article` on page `page`, the tree's node `node`: an inch from the
 * page's corner, three wide and one high. */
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
    owners: [
        { kind: 'page', id: 'opening' },
        { kind: 'page', id: 'continuation' },
    ],
    nodes: [
        { kind: 'frame', owner: 0, parent: null, id: 'lead' },
        { kind: 'frame', owner: 1, parent: null, id: 'continued' },
    ],
    pages: [{ id: 'opening' }, { id: 'continuation' }],
} as unknown as PublishingState;

/** A page as a publication paints it: eight inches by ten, ten pixels to the inch. */
export function page(root: HTMLElement) {
    const svg = document.createElementNS(NS, 'svg');
    svg.setAttribute('class', 'page');
    svg.setAttribute('viewBox', '0 0 8 10');
    svg.setAttribute('width', '80');
    svg.setAttribute('height', '100');
    root.append(svg);
    return svg;
}

/** The select tool's canvas on two pages in `root`, `lead` its selected object or none; `draw` draws
 * it over `pages` as the graph's installation does, or standing in on those that stand (`stands`). */
export function canvas(root: HTMLElement, ports: Partial<CanvasPorts> = {}, selected = '') {
    const kept = new KeptElements();
    const g = gestureState(() => {});
    let lifetime = new AbortController();
    const context = {
        ...{ key: 'p', document: 'd', revision: '1', graph, root: document, tool: 'select' },
        selected,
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
            ports: { select() {}, ...ports } as unknown as Installation['ports'],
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
    return { pages: [page(root), page(root)], draw, g, context, layers: () => kept.layers() };
}

export const handle = (svg: SVGSVGElement, key: string) =>
    svg.querySelector<SVGGElement>(`[data-publishing-object="${key}"]`);
