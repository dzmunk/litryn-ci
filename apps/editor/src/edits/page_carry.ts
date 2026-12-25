// An object a drag carries onto another page (EDITOR_APP "Objects stay on their page"): whether it
// can go there, and how the object it then is in the next revision is found again.
import { refusal } from '../messages/say';
import type { ExactInches, PublishingChange, PublishingState } from '../protocol';
import { fittingGroup, objectKey, rational, subtract, worldOf } from './geometry';
import type { CanvasObject } from './object_change';

type Graphic = PublishingState['graphics'][number];
type Image = PublishingState['images'][number];
type Signed = ExactInches & { negative?: boolean };

/** Why a drag cannot carry `object` onto page `page` (its index) of `graph`, as the refusal that
 * says so, or null where it goes: a drawn rectangle, ellipse or line, or a picture, that no group
 * turns, scales, places or fits, goes to the end of that page's body, on a page written in source
 * (the session's graphic and image edits move its declaration there). A frame, a drawn outline
 * (which moves by the page tree's translate) and what a group places stay on their own page. */
export function staysOnPage(graph: PublishingState, object: CanvasObject, page: number) {
    const target = graph.pages[page];
    if (!target || target.flow !== null || target.opening === 'blank')
        return refusal('canvas.stays-text-page', { page: page + 1 });
    if ('story' in object) return refusal('canvas.stays-frame');
    if ('shape' in object && (object.shape === 'shape' || object.shape === 'path'))
        return refusal('canvas.stays-outline');
    if (worldOf(graph, object.node) || ('digest' in object && fittingGroup(graph, object) !== null))
        return refusal('canvas.stays-grouped');
    return null;
}

/** A drawn shape or picture with no id carried onto another page is `#N` there no more: its
 * declaration goes to the end of that page's body, so in the next revision it is the last object
 * that page holds, of the same kind, at the place sent (a shape) or of the same picture. */
export function followCarried(
    graph: PublishingState,
    change: PublishingChange,
    live: { document: string; revision: string },
) {
    if (
        (change.kind !== 'graphic-edit' && change.kind !== 'image-edit') ||
        change.operation !== 'update'
    )
        return null;
    const from = change.kind === 'graphic-edit' ? change.graphicId : change.imageId;
    const rows: (Graphic | Image)[] = [...graph.graphics, ...graph.images];
    const object = from.startsWith('#') ? rows.find((o) => objectKey(o) === from) : undefined;
    if (!object || graph.pages[object.page]?.id === change.pageId) return null;
    const kind = graph.nodes[object.node]?.kind;
    const picture = 'digest' in object ? object.digest : null;
    const { pageId, lengths } = change;
    const expected = live.document + ':' + (BigInt(live.revision) + 1n);
    function followed(next: PublishingState, key: string) {
        if (key !== expected || next.outcome !== 0) return null;
        const page = next.pages.findIndex((p) => p.id === pageId);
        const rows: (Graphic | Image)[] = picture === null ? next.graphics : next.images;
        const moved = rows.find((row) => {
            const node = next.nodes[row.node];
            const owner = node && next.owners[node.owner];
            return (
                row.page === page &&
                node?.parent === null &&
                !node.id &&
                node.kind === kind &&
                owner?.kind === 'page' &&
                node.end === owner.end &&
                ('digest' in row ? row.digest === picture : samePlace(row.lengths, lengths))
            );
        });
        return moved ? { from, to: `#${moved.node}` } : null;
    }
    followed.fromKey = live.document + ':' + live.revision;
    return followed;
}

// Whether a shape's x and y are those a change sent, each at the step of its unit nearest there
// (EDITING "Written source"), none wider than a hundredth of an inch.
const samePlace = (place: (Signed | null)[], sent: (Signed | null)[]) =>
    [0, 1].every((i) => {
        const p = place[i],
            q = sent[i];
        if (!p || !q) return !p && !q;
        const off = subtract(rational(p), rational(q));
        return (off.n < 0n ? -off.n : off.n) * 100n <= off.d;
    });
