// Group selects the group it made, as InDesign and Affinity do, so Rotate, Flip or a move right
// after act on it: in the graph read after the change, the one new group whose members are the
// nodes grouped (by kind and id: an id-less one's `#N` moves when the group is written before
// it), chosen once Layers has pruned the names the new tree renumbered.
import type { PublishingState } from '../../protocol';

/** What Group was asked to wrap: the node count it leaves and its members. */
export interface Grouping {
    nodes: number;
    members: string;
}

const members = (graph: PublishingState, nodes: readonly number[]) =>
    nodes
        .map((i) => `${graph.nodes[i]!.kind}:${graph.nodes[i]!.id}`)
        .sort()
        .join('|');

export const grouping = (graph: PublishingState, nodes: readonly number[]): Grouping => ({
    nodes: graph.nodes.length + 1,
    members: members(graph, nodes),
});

/** The group `wanted` made, by its node's index in `graph`; undefined while `graph` is not yet the
 * one after it, null when it is and no one group answers. */
export function madeGroup(graph: PublishingState, wanted: Grouping) {
    if (graph.outcome !== 0 || graph.nodes.length !== wanted.nodes) return undefined;
    const children = (group: number) =>
        graph.nodes.flatMap((node, i) => (node.parent === group ? [i] : []));
    const made = graph.nodes.flatMap((node, i) =>
        node.kind === 'group' && members(graph, children(i)) === wanted.members ? [i] : [],
    );
    return made.length === 1 ? made[0]! : null;
}
