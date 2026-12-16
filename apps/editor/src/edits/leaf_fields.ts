// What Properties writes on a selected picture or drawn shape (LANGUAGE §5): each field's text,
// planned as the one checked change the session makes of it, or the reason the text is refused
// before the session sees it. A shape's place and size rewrite its own call with that one length
// changed; its fill is a swatch by name or a colour as `#rrggbb`; its stroke's parts, print
// colour and text wrap each change one option; a rectangle's box options (its stroke's paint,
// corners and edges) are its box's. A picture's place and size rewrite its own placement, at most
// one size written (the other follows its natural aspect); its fit is the group holding it.
import { say } from '../messages/say';
import type {
    BoxCorner,
    BoxEdge,
    BoxField,
    PublishingChange,
    PublishingState,
    SignedInches,
    StrokePart,
} from '../protocol';
import { objectKey } from './geometry';
import { boxRefusal, styledPart } from './box_parts';
import { parseLength } from './pages';

type Image = PublishingState['images'][number];
type Graphic = PublishingState['graphics'][number];

/** The lengths a picture's or a shape's call writes, in the graph's order. */
const LEAF_LENGTHS = ['x', 'y', 'width', 'height'] as const;
type LeafLength = (typeof LEAF_LENGTHS)[number];
/** The fields Properties writes on a shape or a picture. */
type LeafField =
    | LeafLength
    | 'fill'
    // Its stroke's width: `width` is its own.
    | 'stroke-width'
    | Exclude<StrokePart, 'width'>
    | 'fit'
    | 'content-align'
    | 'fit-once'
    | 'file'
    | Extract<BoxField, 'stroke' | 'corner' | 'edge-paint' | 'edge-width'>;
/** One field of a shape or a picture as Properties commits it. */
export interface LeafProperty {
    key: string;
    field: LeafField;
    value: string;
    edge?: BoxEdge;
    corner?: BoxCorner;
    /** A new file's bytes in base64 (its SHA-256 the value): the picture's place is kept. */
    png?: string;
}

/** The picture `key` names. */
export const imageOf = (graph: PublishingState, key: string): Image | undefined =>
    graph.images.find((image) => objectKey(image) === key);
/** The drawn shape `key` names. */
export const graphicOf = (graph: PublishingState, key: string): Graphic | undefined =>
    graph.graphics.find((graphic) => objectKey(graphic) === key);

/** A length as typed, signed where `signed` allows it. */
function length(text: string, signed: boolean): SignedInches | string {
    const typed = text.trim();
    const negative = typed.startsWith('-');
    if (negative && !signed) return say('publishing.size-positive');
    const exact = parseLength(negative ? typed.slice(1) : typed);
    if (typeof exact === 'string') return exact;
    return { ...exact, negative: negative && exact.numerator !== '0' };
}

const signedOf = (
    q: SignedInches | { numerator: string; denominator: string; negative?: boolean },
) => ({ ...q, negative: q.negative === true }) as SignedInches;

/** A rectangle's, an ellipse's or a line's own call with one length changed: a line's ends may
 * lie either side of its start; a box's size is more than zero. */
function graphicLength(graph: PublishingState, g: Graphic, field: LeafLength, text: string) {
    if (g.shape !== 'rectangle' && g.shape !== 'ellipse' && g.shape !== 'line')
        return say(g.shape === 'path' ? 'edits.path-size' : 'edits.shape-size');
    const at = LEAF_LENGTHS.indexOf(field);
    if (at >= 2 && g.shape !== 'line' && text.trim().startsWith('-'))
        return say('publishing.negative-line');
    const typed = length(text, at < 2 || g.shape === 'line');
    if (typeof typed === 'string') return typed;
    if (at >= 2 && g.shape !== 'line' && typed.numerator === '0')
        return say('publishing.size-positive');
    const lengths = g.lengths.map(signedOf);
    lengths[at] = typed;
    if (g.shape === 'line' && lengths[2]!.numerator === '0' && lengths[3]!.numerator === '0')
        return say('edits.line-ends');
    return {
        kind: 'graphic-edit',
        operation: 'update',
        graphicId: objectKey(g),
        pageId: graph.pages[g.page]!.id,
        shape: g.shape,
        lengths,
        rgb: [...g.rgb],
    } satisfies PublishingChange;
}

/** A fill as typed: a colour `#rrggbb` writes the shape's colour; a name, the swatch it names. */
function graphicFill(graph: PublishingState, g: Graphic, text: string): PublishingChange | string {
    const typed = text.trim();
    const hex = /^#([0-9a-f]{2})([0-9a-f]{2})([0-9a-f]{2})$/i.exec(typed);
    // Black on a shape writing no such paint: its colour already reads black, and is no change.
    if (hex && /^#000000$/.test(typed) && (g.fill.kind === 'none' || !g.fillWritten))
        return { kind: 'graphic-paint', graphic: objectKey(g), color: 'black' };
    if (hex) {
        const change = graphicLength(graph, g, 'x', '0');
        if (typeof change === 'string') return change;
        return {
            ...change,
            lengths: g.lengths.map(signedOf),
            rgb: hex.slice(1).map((h) => parseInt(h, 16)),
        };
    }
    if (!/^[A-Za-z][A-Za-z0-9-]*$/.test(typed)) return say('publishing.colour-refused');
    return { kind: 'graphic-paint', graphic: objectKey(g), color: typed };
}

/** A shape's stroke parts and its options written as its line record's (`graphic-line`); its
 * stroke's width is the field `stroke-width`. */
const LINE_PARTS: readonly StrokePart[] = [
    'dash',
    'cap',
    'join',
    'position',
    'start',
    'end',
    'cmyk',
    'overprint',
    'wrap',
    'wrap-gap',
    'wrap-side',
];

function graphicInk(g: Graphic, value: string) {
    // Four shares, each a percent with up to two decimals, spelled as source writes a number.
    const shares = value.trim().split(/[\s,]+/);
    if (
        shares.length !== 4 ||
        shares.some((v) => !/^\d{1,3}(?:\.\d{1,2})?$/.test(v) || Number(v) > 100)
    )
        return say('publishing.cmyk-values');
    return {
        kind: 'graphic-line',
        graphic: objectKey(g),
        part: 'cmyk',
        value: shares.map((v) => String(Number(v))).join(' '),
    } satisfies PublishingChange;
}

/** The change a shape's field makes, or why its text is refused. */
function graphicChange(graph: PublishingState, g: Graphic, p: LeafProperty) {
    const { field, value, edge, corner } = p;
    if ((LEAF_LENGTHS as readonly string[]).includes(field))
        return graphicLength(graph, g, field as LeafLength, value);
    if (field === 'fill') return graphicFill(graph, g, value);
    if (field === 'cmyk') return graphicInk(g, value);
    if (field === 'wrap-gap') {
        const gap = value.trim().replace(/pt$/, '');
        if (!/^\d{1,4}(?:\.\d{1,2})?$/.test(gap)) return say('publishing.wrap-gap-value');
        return {
            kind: 'graphic-line',
            graphic: objectKey(g),
            part: 'wrap-gap',
            value: String(Number(gap)),
        } satisfies PublishingChange;
    }
    if (field === 'stroke-width' || (LINE_PARTS as readonly string[]).includes(field)) {
        const typed = value.trim();
        if (!typed) return say('publishing.stroke-refused');
        return {
            kind: 'graphic-line',
            graphic: objectKey(g),
            part: field === 'stroke-width' ? 'width' : (field as StrokePart),
            value: field === 'stroke-width' ? typed.replace(/pt$/, '') : typed,
        } satisfies PublishingChange;
    }
    if (
        field === 'stroke' ||
        field === 'corner' ||
        field === 'edge-paint' ||
        field === 'edge-width'
    ) {
        const part = value.trim();
        if (!part && value) return say(boxRefusal(field, value));
        if (!part && styledPart(graph.nodes[g.node]?.box, field, edge, corner))
            return say('publishing.clear-from-style');
        return {
            kind: 'box-edit',
            box: objectKey(g),
            field,
            value:
                field === 'corner' || field === 'edge-width' ? part.replace(/(\d)pt$/, '$1') : part,
            ...(edge ? { edge } : {}),
            ...(corner ? { corner } : {}),
        } satisfies PublishingChange;
    }
    return say('publishing.choose-graphic');
}

/** A picture's own placement with one length changed; a size written clears the other. */
function imageLength(graph: PublishingState, image: Image, field: LeafLength, text: string) {
    const at = LEAF_LENGTHS.indexOf(field);
    const typed = text.trim() === '' && at >= 2 ? null : length(text, at < 2);
    if (typeof typed === 'string') return typed;
    if (typed && at >= 2 && typed.numerator === '0') return say('publishing.size-positive');
    const lengths: (SignedInches | null)[] = image.lengths.map((q) => (q ? signedOf(q) : null));
    lengths[at] = typed;
    if (at >= 2 && typed) lengths[at === 2 ? 3 : 2] = null;
    return {
        kind: 'image-edit',
        operation: 'update',
        imageId: objectKey(image),
        pageId: graph.pages[image.page]!.id,
        digest: image.digest,
        lengths,
    } satisfies PublishingChange;
}

const FITS: readonly string[] = ['none', 'contain', 'cover', 'stretch'];
const ALIGNS: readonly string[] = [
    'top-left',
    'top',
    'top-right',
    'left',
    'center',
    'right',
    'bottom-left',
    'bottom',
    'bottom-right',
];

/** The change a picture's field makes, or why its text is refused. */
function imageChange(graph: PublishingState, image: Image, p: LeafProperty) {
    const imageId = objectKey(image);
    if ((LEAF_LENGTHS as readonly string[]).includes(p.field))
        return imageLength(graph, image, p.field as LeafLength, p.value);
    if (p.field === 'file' && p.png && /^[0-9a-f]{64}$/.test(p.value))
        return {
            kind: 'image-edit',
            operation: 'update',
            imageId,
            pageId: graph.pages[image.page]!.id,
            digest: p.value,
            lengths: image.lengths.map((q) => (q ? signedOf(q) : null)),
            png: p.png,
        } satisfies PublishingChange;
    if (p.field === 'fit-once')
        return { kind: 'image-edit', imageId, operation: 'fit-once' } as const;
    const group = image.parent === null ? null : graph.nodes[image.parent]?.values;
    if (p.field === 'fit' && FITS.includes(p.value))
        return {
            kind: 'image-edit',
            imageId,
            operation: 'fit',
            fit: p.value,
            ...(p.value === 'none' ? {} : { contentAlign: group?.contentAlign ?? 'center' }),
        } as PublishingChange;
    if (p.field === 'content-align' && ALIGNS.includes(p.value) && group?.fit)
        return {
            kind: 'image-edit',
            imageId,
            operation: 'fit',
            fit: group.fit,
            contentAlign: p.value,
        } as PublishingChange;
    return say('publishing.choose-image');
}

/** Why the session refuses a shape's field, as its rule reads; undefined where the session's own
 * reason stands (a length, a picture's field). */
export function leafRefusal(graph: PublishingState, property: LeafProperty): string | undefined {
    if (!graphicOf(graph, property.key)) return undefined;
    const field = property.field;
    if (field === 'fill') return say('publishing.colour-refused');
    if (field === 'cmyk') return say('publishing.cmyk-refused');
    if (field === 'overprint') return say('publishing.overprint-refused');
    if (field === 'wrap') return say('publishing.wrap-refused');
    if (field === 'wrap-side') return say('publishing.wrap-side-refused');
    if (field === 'wrap-gap') return say('publishing.wrap-gap-refused');
    if (field === 'stroke-width' || (LINE_PARTS as readonly string[]).includes(field))
        return say('publishing.stroke-refused');
    if (
        field === 'stroke' ||
        field === 'corner' ||
        field === 'edge-paint' ||
        field === 'edge-width'
    )
        return say(boxRefusal(field, property.value.trim()));
    return undefined;
}

/** The change a picture's or a shape's field makes, or why its text is refused; undefined when
 * `key` names neither. */
export function leafChange(
    graph: PublishingState,
    property: LeafProperty,
): PublishingChange | string | undefined {
    const image = imageOf(graph, property.key);
    if (image) return imageChange(graph, image, property);
    const graphic = graphicOf(graph, property.key);
    return graphic ? graphicChange(graph, graphic, property) : undefined;
}
