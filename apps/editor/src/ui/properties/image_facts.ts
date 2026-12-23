// What Properties shows for a selected picture (LANGUAGE §5), from the publishing graph the
// selection was read on: its place and size (a size not written follows the picture's natural
// aspect, shown empty), and its fitting, which is the group's that holds it alone: its fit, the
// alignment in its box, and what Fit and Crop change.
import { lengthText } from '../../edits/pages';
import { imageOf } from '../../edits/geometry';
import type { PublishingState } from '../../protocol';
import type { EditorState, ModelKey, ObjectSubject } from '../../state/slices';

type Image = PublishingState['images'][number];

export interface ImageFacts {
    kind: 'image';
    key: string;
    document: string;
    lengths: { x: string; y: string; width: string; height: string };
    fit: string;
    contentAlign: string;
    /** Fit once sizes the picture to its group's box: only a fit that keeps its aspect has one. */
    fitsOnce: boolean;
    /** What Fit and Crop change: the group holding the picture, or a new one wrapping it. */
    grouping: string;
    /** Where it is placed. Stating it never converts it: moving between a picture placed on a
     * page and a figure that follows text stays an explicit Source edit. */
    placement: string;
    ppi: Image['ppi'];
    alt: Image['alt'];
    at: ModelKey;
    /** The graph it was read on, by which a change pressed on it is planned (commands/pressed.ts). */
    seen: PublishingState;
    subject: ObjectSubject;
}

const signed = (q: Image['lengths'][number]) => (q ? (q.negative ? '-' : '') + lengthText(q) : '');

/** Which group Fit and Crop change, as the person reads it. */
function grouping(image: Image, boxed: boolean) {
    if (image.group !== null)
        return `Fit and Crop change the group holding this image${boxed ? ', and its box' : ''}. Its clip is in Layers.`;
    if (image.parent !== null && boxed)
        return 'Fit changes the group holding this image. That group turns, scales, masks or clips by a shape, so Crop wraps the image in a new group inside it.';
    if (image.parent !== null)
        return 'Its group turns, scales, masks or clips by a shape, so Fit and Crop wrap the image in a new group inside it.';
    return 'Fit and Crop wrap this image in a new group, so nothing moves.';
}

/** The selected picture's facts; null when the subject is no picture. */
export function imageFacts(state: EditorState): ImageFacts | null {
    const subject = state.selection.subject;
    const read = state.model.publishing;
    if (
        subject.kind !== 'object' ||
        !read ||
        read.key.document !== state.session.document ||
        read.key.publication !== subject.publication
    )
        return null;
    const graph = read.graph;
    const image = graph.outcome === 0 ? imageOf(graph, subject.key) : undefined;
    if (!image) return null;
    const group = image.parent === null ? null : graph.nodes[image.parent]?.values;
    const [x, y, width, height] = image.lengths.map(signed);
    return {
        kind: 'image',
        key: subject.key,
        document: read.key.document,
        lengths: { x: x ?? '', y: y ?? '', width: width ?? '', height: height ?? '' },
        fit: group?.fit ?? 'none',
        contentAlign: group?.fit ? group.contentAlign : 'center',
        fitsOnce: group?.fit === 'contain' || group?.fit === 'cover',
        grouping: grouping(image, !!group?.box),
        ppi: image.ppi,
        alt: image.alt,
        at: read.key,
        seen: graph,
        subject,
        placement: `Placed on page ${image.page + 1}; it moves only with its page.`,
    };
}

export const sameImage = (a: ImageFacts | null, b: ImageFacts | null) =>
    a?.at === b?.at && a?.subject === b?.subject;
