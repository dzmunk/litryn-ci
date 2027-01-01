// A move names the sibling immediately after the new position. Descendants stay
// with their parent and never count as a step.
import type { PublishingState } from '../protocol';

export function siblings(graph: PublishingState, node: number) {
    const row = graph.nodes[node];
    const owner = graph.owners[row.owner];
    const out: number[] = [];
    const first = row.parent === null ? owner.first : row.parent + 1;
    const end = row.parent === null ? owner.end : graph.nodes[row.parent].end;
    for (let at = first; at < end; at = graph.nodes[at].end) out.push(at);
    return out;
}

export function stepTarget(graph: PublishingState, node: number, forward: boolean) {
    const list = siblings(graph, node);
    const at = list.indexOf(node);
    if (at < 0 || (forward ? at === list.length - 1 : at === 0)) return null;
    const key = (n: number | null | undefined) => (n == null ? '' : graph.nodes[n].id || '#' + n);
    return { target: key(graph.nodes[node].parent), before: key(list[forward ? at + 2 : at - 1]) };
}

/** A page's rows in Layers. A line's label has none: it goes with its line. */
export const rowsOf = (graph: PublishingState, page: number) =>
    graph.layers.filter((row) => row.page === page && !graph.nodes[row.node ?? -1]?.label);
