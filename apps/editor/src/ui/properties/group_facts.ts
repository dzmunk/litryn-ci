// What Properties shows for a group, or for the turn, scale and effects of one selected object
// (LANGUAGE §5), from the publishing graph the selection was read on: each value spelled as its
// field shows it and writes it back, its lengths in one unit.
import { declaredArtwork } from '../../edits/geometry';
import { selectedTransform } from '../../edits/object_transform';
import { lengthTexts, numberText } from '../../edits/pages';
import type { EditorState, ModelKey, ObjectSubject } from '../../state/slices';
import type { DropdownChoice as Choice } from '../kit/dropdown';

type Held = NonNullable<ReturnType<typeof selectedTransform>>;
type Shade = NonNullable<Held['values']['shadow']>;

export interface GroupFacts {
    key: string;
    document: string;
    /** A whole group: its place, box, arrangement and fitting are its to change too. */
    group: boolean;
    /** A matrix stands in place of the named operations until it is removed. */
    matrix: boolean;
    arrange: string;
    /** It has a width and height, into which a fit scales what it holds. */
    boxed: boolean;
    /** Each field's value by its name, '' where the group writes none; of an effect it has, the
     * value in force. */
    values: Record<string, string>;
    shadow: boolean;
    glow: boolean;
    clips: Choice[];
    masks: Choice[];
    /** Where it was read, by which a change is made on it. */
    at: ModelKey;
    subject: ObjectSubject;
}

const LENGTHS = [
    'x',
    'y',
    'width',
    'height',
    'origin-x',
    'origin-y',
    'gap',
    'feather',
    'shadow-x',
    'shadow-y',
    'shadow-blur',
    'glow-blur',
] as const;

function lengthsOf({ values: v }: Held) {
    const none = [null, null];
    const texts = lengthTexts([
        ...(v.position ?? none),
        ...(v.box ?? none),
        ...(v.origin ?? none),
        v.gap,
        v.feather,
        ...(v.shadow?.offset ?? none),
        v.shadow?.blur,
        v.glow?.blur,
    ]);
    return Object.fromEntries(LENGTHS.map((name, i) => [name, texts[i]!]));
}

const hex = (shade: Shade | null) =>
    shade ? '#' + shade.paint.map((c) => c.toString(16).padStart(2, '0')).join('') : '';

/** Its numbers and names. */
function ownValues({ values: v }: Held) {
    const [skewX, skewY] = v.skew ?? [];
    return {
        rotation: numberText(v.rotation),
        skew: numberText(skewX),
        'skew-y': skewY?.numerator === '0' ? '' : numberText(skewY),
        'scale-x': numberText(v.scale?.[0], 100n),
        'scale-y': numberText(v.scale?.[1], 100n),
        opacity: numberText(v.opacity, 100n),
        arrange: v.arrange === 'none' ? '' : v.arrange,
        columns: String(v.columns ?? ''),
        rows: String(v.rows ?? ''),
        fit: v.fit ?? '',
        'content-align': v.contentAlign,
        blend: v.blend ?? '',
        clip: v.clipBounds ? 'bounds' : v.clipOutline ? 'outline' : v.clipId,
        mask: v.maskId,
        'shadow-paint': hex(v.shadow),
        'shadow-opacity': numberText(v.shadow?.opacity, 100n),
        'glow-paint': hex(v.glow),
        'glow-opacity': numberText(v.glow?.opacity, 100n),
    };
}

/** None, or what stands in its place written in Source, then the names it may take. */
const choices = (none: string, names: readonly string[]): Choice[] => [
    { value: '', label: none },
    ...names.map((value) => ({ value, label: value })),
];

/** What may clip and mask it. */
function covers({ graph, node, values }: Held, { clip, mask }: { clip: string; mask: string }) {
    const { effects } = node;
    const bounds = values.box || values.clipBounds ? ['bounds'] : [];
    const artworks = graph.owners.filter((o) => o.kind === 'artwork' && declaredArtwork(o.id));
    return {
        clips: choices(effects.clip && !clip ? 'A geometry call, from source' : 'None', [
            ...graph.shapes.map((shape) => shape.id),
            ...bounds,
            'outline',
        ]),
        masks: choices(
            effects.mask && !mask ? 'An inline mask, from source' : 'None',
            artworks.map((artwork) => artwork.id),
        ),
    };
}

/** The facts of the group or object selected; null when it is neither. */
export function groupFacts(state: EditorState): GroupFacts | null {
    const held = selectedTransform(state);
    if (!held) return null;
    const { at, subject, node, values } = held;
    const own = ownValues(held);
    return {
        key: subject.key,
        document: at.document,
        group: !!subject.group,
        matrix: node.effects.matrix,
        arrange: values.arrange,
        boxed: !!values.box,
        values: { ...own, ...lengthsOf(held) },
        shadow: !!values.shadow,
        glow: !!values.glow,
        ...covers(held, own),
        at,
        subject,
    };
}

/** A reading of the publication shown shows nothing new. */
export const sameGroup = (a: GroupFacts | null, b: GroupFacts | null) =>
    a?.at === b?.at && a?.subject === b?.subject;
