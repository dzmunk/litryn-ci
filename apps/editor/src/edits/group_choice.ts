// What a press on a page chooses among the objects its groups hold (EDITOR_APP "Groups on the
// page"), as InDesign chooses: the outermost group holding the object pressed, which a drag moves
// whole. A double click goes into the group chosen: inside it a press chooses what it holds, a
// group within it whole. A choice outside it comes back out, and Escape chooses the group holding
// the choice. A picture's own group, the one its fit or crop made around it alone, is the
// picture's: it is never chosen apart from it.
import type { PublishingState } from '../protocol';

/** A group on a page, chosen and moved whole on the canvas: its id, its node and its page. */
export type CanvasGroup = { kind: 'group'; id: string; node: number; page: number };

/** Whether what a press chose is a group, not a frame, a shape or a picture. */
export const isGroup = (object: CanvasGroup | { node: number | null }): object is CanvasGroup =>
    'kind' in object;

/** The node `key` names (its id, or `#N`), or -1. */
export function nodeNamed(graph: PublishingState, key: string) {
    const nodes = graph.nodes ?? [];
    if (!key.startsWith('#')) return key ? nodes.findIndex((node) => node.id === key) : -1;
    const at = Number(key.slice(1));
    return Number.isInteger(at) && nodes[at] ? at : -1;
}

/** Whether the group at `node` is a picture's own: it holds that picture alone, its fit or crop. */
const pictureOwn = (graph: PublishingState, node: number) =>
    graph.nodes[node]?.end === node + 2 && graph.nodes[node + 1]?.kind === 'image';

/** The group on a page `key` names, as a press there chooses it, never a picture's own; else
 * undefined. */
export function groupNamed(graph: PublishingState, key: string): CanvasGroup | undefined {
    const node = nodeNamed(graph, key);
    const group = graph.nodes?.[node];
    if (group?.kind !== 'group' || graph.owners?.[group.owner]?.kind !== 'page') return undefined;
    const page = graph.layers?.find((layer) => layer.node === node)?.page;
    if (page === undefined || pictureOwn(graph, node)) return undefined;
    return { kind: 'group', id: group.id, node, page };
}

/** The groups holding the node `node` on its page, innermost first: none for a node no page owns,
 * and never a picture's own group. */
export function groupsHolding(graph: PublishingState, node: number) {
    const held: number[] = [];
    const own = graph.nodes?.[node];
    if (!own || graph.owners?.[own.owner]?.kind !== 'page') return held;
    let at = own.parent;
    if (own.kind === 'image' && at !== null && pictureOwn(graph, at)) at = graph.nodes[at]!.parent;
    for (; at !== null && graph.nodes[at]?.kind === 'group'; at = graph.nodes[at]!.parent)
        held.push(at);
    return held;
}

/** The groups the objects `keys` names stand inside together, innermost first: those a double
 * click went into. */
export function enteredGroups(graph: PublishingState, keys: readonly string[]) {
    let entered: number[] | null = null;
    for (const key of keys) {
        const node = nodeNamed(graph, key);
        const held = node < 0 ? [] : groupsHolding(graph, node);
        entered = entered ? entered.filter((group) => held.includes(group)) : held;
    }
    return entered ?? [];
}

/** What a press on the object or group at `node` chooses, by its node, standing inside the groups
 * `entered`: the outermost group holding it that is not one of them, or itself. */
export function pressChooses(graph: PublishingState, node: number, entered: readonly number[]) {
    const held = groupsHolding(graph, node);
    for (let at = held.length - 1; at >= 0; --at)
        if (!entered.includes(held[at]!)) return held[at]!;
    return node;
}

/** Whether a press on the object or group at `node` chooses it, inside the groups `entered`. */
export const pressable = (graph: PublishingState, node: number, entered: readonly number[]) =>
    !entered.includes(node) && pressChooses(graph, node, entered) === node;

/** What a double click going into the group `group` chooses on the object at `node` it holds: the
 * group within it holding that object, or the object. */
export const goneInto = (graph: PublishingState, group: number, node: number) =>
    pressChooses(graph, node, [group, ...groupsHolding(graph, group)]);

/** The group holding `object` (by its node) that Escape chooses, InDesign's Select Container, or
 * -1 at the top of its page. */
export const containerOf = (graph: PublishingState, object: { node: number | null }) =>
    object.node === null ? -1 : (groupsHolding(graph, object.node)[0] ?? -1);
