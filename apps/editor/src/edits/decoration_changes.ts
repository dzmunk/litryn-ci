// The changes Properties makes of a page's decorations (LANGUAGE §7): one more at the end, the
// last one off, a copy detached into a designed page, or a running head or the page count written
// at the end of an artwork frame's text. Loaded with the first such change.
import { say } from '../messages/say';
import type { HeadShow, PublishingChange, PublishingState } from '../protocol';
import { artworkFrames, artworksOf, decorationOwnerOf, decorationsOf } from './decorations';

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
