// A page's decorations (LANGUAGE §7): the whole artworks a declared page or a paginate paints
// before its content, in paint order, as Properties shows them; the changes it makes of them are
// planned in decoration_changes.ts.
import { flowName } from './pages';
import { say } from '../messages/say';
import type { PublishingState } from '../protocol';

/** What decorates a page: itself when declared, else the flow that generated it. */
export function decorationOwnerOf(graph: PublishingState, pageId: string) {
    const page = graph.pages.find((row) => row.id === pageId);
    return !page ? '' : page.flow === null ? page.id : graph.flows[page.flow].id;
}

/** Each declared page's and flow's decorations by its id, artwork names in paint order: its
 * top-level instance nodes with no id of their own, other than its headers and footers (`@headerN`,
 * `@footerN`, which `header:` and `footer:` write). Null when they are by page (`first:`,
 * `rest:`): those are edited in source. One that has none is left out. */
export function decorationsIn(graph: PublishingState | null) {
    const byId = new Map<string, string[] | null>();
    if (!graph || graph.outcome !== 0) return byId;
    const { owners } = graph;
    for (const node of graph.nodes) {
        if (node.kind !== 'instance' || node.id || node.depth !== 0) continue;
        const owner = owners[node.owner];
        const name = node.artwork === undefined ? '' : (owners[node.artwork]?.id ?? '');
        if (!owner || owner.kind === 'artwork' || /^@(?:header|footer)[1-9][0-9]*$/.test(name))
            continue;
        const before = byId.get(owner.id);
        byId.set(owner.id, before === null || node.on !== 'all' ? null : [...(before ?? []), name]);
    }
    return byId;
}

/** The decorations of the declared page or flow `ownerId` (`decorationsIn`). */
export function decorationsOf(graph: PublishingState | null, ownerId: string) {
    const found = decorationsIn(graph).get(ownerId);
    return found === undefined ? [] : found;
}

/** The artworks a page may paint: those declared in this document (an id-less one is `@N`). */
export const artworksOf = (graph: PublishingState) =>
    graph.owners
        .filter((o) => o.kind === 'artwork' && o.id !== '' && !o.id.startsWith('@'))
        .map((o) => o.id);

/** An artwork's text frames by id, where a running head or the page count goes; `*` is its first
 * frame when that one has no id. */
export function artworkFrames(graph: PublishingState, artwork: string) {
    const owner = graph.owners.findIndex((row) => row.kind === 'artwork' && row.id === artwork);
    if (owner < 0) return [];
    const frames = graph.nodes.filter((n) => n.owner === owner && n.kind === 'frame');
    const named = frames.flatMap((n) => (n.id ? [{ value: n.id, label: n.id }] : []));
    return frames.length && !frames[0]!.id
        ? [...named, { value: '*', label: 'First text frame' }]
        : named;
}

/** What the page's decorations are, as Properties says it. */
export function decorationsText(graph: PublishingState, pageId: string) {
    const owner = decorationOwnerOf(graph, pageId);
    const current = decorationsOf(graph, owner);
    // A page written in a paginate's text with no list of its own paints the paginate's.
    const page = graph.pages.find((row) => row.id === pageId);
    const from = page?.inherits && page.written !== null ? graph.flows[page.written]!.id : '';
    if (!owner) return say('publishing.decorations-no-owner');
    if (from) return say('publishing.decorations-inherited', { flow: flowName(from) });
    if (!current) return say('publishing.decorations-by-page');
    return current.length
        ? say('publishing.decorations-list', { artworks: current.join(', ') })
        : say('publishing.decorations-none');
}
