// A page's decorations (LANGUAGE §7): the whole artworks a declared page or a paginate paints
// before its content, in paint order, and the changes Properties makes of them: one more at the
// end, the last one off, a copy detached into a designed page, or a running head or the page
// count written at the end of an artwork frame's text.
import { say } from '../messages/say';
import type { HeadShow, PublishingChange, PublishingState } from '../protocol';

/** What decorates a page: itself when declared, else the flow that generated it. */
export function decorationOwnerOf(graph: PublishingState, pageId: string) {
    const page = graph.pages.find((row) => row.id === pageId);
    return !page ? '' : page.flow === null ? page.id : graph.flows[page.flow].id;
}

/** A declared page's or a flow's decorations, artwork names in paint order: its top-level
 * instance nodes with no id of their own, other than its headers and footers (`@headerN`,
 * `@footerN`, which `header:` and `footer:` write). Null when they are by page (`first:`,
 * `rest:`): those are edited in source. */
export function decorationsOf(graph: PublishingState | null, ownerId: string): string[] | null {
    if (!graph || graph.outcome !== 0) return [];
    const owner = graph.owners.findIndex(
        (row) => (row.kind === 'page' || row.kind === 'flow') && row.id === ownerId,
    );
    if (owner < 0) return [];
    const margin = (artwork: number | undefined) =>
        artwork !== undefined &&
        /^@(?:header|footer)[1-9][0-9]*$/.test(graph.owners[artwork]?.id ?? '');
    const rows = graph.nodes.filter(
        (node) =>
            node.owner === owner &&
            node.kind === 'instance' &&
            !node.id &&
            node.depth === 0 &&
            !margin(node.artwork),
    );
    if (rows.some((node) => node.on !== 'all')) return null;
    return rows.map((node) => (node.artwork === undefined ? '' : graph.owners[node.artwork].id));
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
    if (from) return say('publishing.decorations-inherited', { paginate: from });
    if (!current) return say('publishing.decorations-by-page');
    return current.length
        ? say('publishing.decorations-list', { artworks: current.join(', ') })
        : say('publishing.decorations-none');
}

/** A change of a page's decorations as Properties asks it. */
export type DecorationAction = 'add' | 'remove-last' | 'detach';

/** The change `action` makes on the decorations of page `pageId`, or why it is refused. */
export function decorationChange(
    graph: PublishingState,
    pageId: string,
    action: DecorationAction,
    artwork: string,
): PublishingChange | string {
    const owner = decorationOwnerOf(graph, pageId);
    if (!owner) return say('publishing.decorations-no-owner');
    if (action === 'detach') {
        // A copy of the artwork on this page, where it painted (LANGUAGE §7).
        if (!graph.pages.some((page) => page.id === owner && page.flow === null))
            return say('publishing.detach-designed');
        if (!decorationsOf(graph, owner)?.includes(artwork))
            return say('publishing.choose-artwork');
        return { kind: 'page-tree', action: 'detach', ids: [], target: owner, name: artwork };
    }
    const current = decorationsOf(graph, owner);
    if (!current) return say('publishing.decorations-by-page');
    if (action === 'remove-last') {
        if (!current.length) return say('publishing.decorations-none');
        return { kind: 'owner-decorations', owner, decorations: current.slice(0, -1) };
    }
    if (!artworksOf(graph).includes(artwork)) return say('publishing.choose-artwork');
    return { kind: 'owner-decorations', owner, decorations: [...current, artwork] };
}

/** A running head or the page count, at the end of an artwork frame's text (LANGUAGE §8). */
export interface DecorationField {
    artwork: string;
    /** The frame's id, or `*` for the artwork's first frame with no id. */
    frame: string;
    field: 'running-head' | 'page-count';
    level?: number;
    which?: '' | 'first' | 'last';
    show?: HeadShow;
}

/** The change that writes the field, or why it is refused. */
export function decorationFieldChange(
    graph: PublishingState,
    asked: DecorationField,
): PublishingChange | string {
    if (!artworkFrames(graph, asked.artwork).some((f) => f.value === asked.frame))
        return say('publishing.choose-artwork');
    const base = {
        kind: 'decoration-field',
        artwork: asked.artwork,
        frame: asked.frame === '*' ? '' : asked.frame,
    } as const;
    return asked.field === 'page-count'
        ? { ...base, field: 'page-count' }
        : {
              ...base,
              field: 'running-head',
              level: asked.level ?? 1,
              which: asked.which ?? '',
              show: asked.show ?? 'title',
          };
}
