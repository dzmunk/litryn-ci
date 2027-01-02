// What the person reads when the session refuses a change by name (the wire's treeRefusal,
// fit outcome or editRefusal): each name's catalogue key, and the refusal it throws or shows; and
// what a change refused for a document's problem gave.
import { type MessageKey, type Refusal, refusal } from '../messages/say';
import { lineField } from '../edits/line_way';
import type { PublishingChange, ShadePart, TreeField } from '../protocol';
import type { EDIT_REFUSALS, FIT_OUTCOMES, TREE_REFUSALS } from '../../host/protocol_constants.mjs';

// Each name the engine gives one key: a name it adds is a type error here until it has words.
type Named<T extends readonly (string | null)[]> = Record<Exclude<T[number], null>, MessageKey>;

const TREE = {
    unknown: 'refusals.tree-unknown',
    derived: 'refusals.tree-derived',
    'not-group': 'refusals.tree-not-group',
    'cross-owner': 'refusals.tree-cross-owner',
    cycle: 'refusals.tree-cycle',
    'not-siblings': 'refusals.tree-not-siblings',
    noncontiguous: 'refusals.tree-noncontiguous',
    ancestor: 'refusals.tree-ancestor',
    duplicate: 'refusals.tree-duplicate',
    depth: 'refusals.tree-depth',
    referenced: 'refusals.tree-referenced',
    'name-invalid': 'refusals.tree-name-invalid',
    'name-taken': 'refusals.tree-name-taken',
    comment: 'refusals.tree-comment',
    geometry: 'refusals.tree-geometry',
    empty: 'refusals.tree-empty',
    stale: 'editor.changed-meanwhile',
    effect: 'refusals.tree-effect',
    relationship: 'refusals.tree-relationship',
    'value-invalid': 'refusals.tree-value-invalid',
    coordinates: 'refusals.tree-coordinates',
    'not-shared': 'refusals.tree-not-shared',
    'no-fit': 'refusals.tree-no-fit',
    included: 'refusals.tree-included',
    'not-copyable': 'refusals.tree-not-copyable',
    'decoration-order': 'refusals.tree-decoration-order',
    layered: 'refusals.tree-layered',
    spread: 'refusals.tree-spread',
} as const satisfies Named<typeof TREE_REFUSALS>;

/** What a group's field, or a part of its shadow or glow, takes: said where the engine refuses what
 * it was given for its geometry. */
const TAKES: Partial<Record<TreeField | ShadePart, MessageKey>> = {
    rotation: 'refusals.tree-rotation',
    skew: 'refusals.tree-skew',
    scale: 'refusals.tree-scale',
    opacity: 'refusals.tree-opacity',
    box: 'refusals.tree-box',
    gap: 'refusals.tree-length',
    feather: 'refusals.tree-length',
    blur: 'refusals.tree-length',
    paint: 'refusals.tree-paint',
};

const FIT = {
    'no-frame': 'refusals.fit-no-frame',
    generated: 'refusals.fit-generated',
    'no-text': 'refusals.fit-no-text',
    'no-room': 'refusals.fit-no-room',
    'page-bound': 'refusals.fit-page-bound',
    'page-ceiling': 'refusals.fit-page-ceiling',
    composition: 'refusals.fit-composition',
    unauthorized: 'refusals.fit-unauthorized',
    source: 'refusals.fit-source',
    work: 'refusals.fit-work',
    stale: 'refusals.fit-stale',
} as const satisfies Omit<Named<typeof FIT_OUTCOMES>, 'ready' | 'unchanged'>;

const EDIT = {
    'cell-boundary': 'refusals.edit-cell-boundary',
    profile: 'refusals.edit-profile',
    source: 'refusals.edit-source',
    caption: 'refusals.edit-caption',
    problem: 'refusals.edit-problem',
    'table-no-cell': 'text.table-needs-caret',
    'table-one-cell': 'text.merge-needs-cells',
    'table-across': 'refusals.table-across',
    'table-problem': 'refusals.table-problem',
    'table-number': 'refusals.table-number',
    'table-columns': 'refusals.table-columns',
    'table-last-row': 'refusals.table-last-row',
    'table-last-column': 'refusals.table-last-column',
    'heading-named': 'refusals.heading-named',
    'link-none': 'edits.link-none',
    'link-target': 'edits.link-target',
    'link-place': 'edits.link-place',
    'link-comment': 'format.refused.10',
    'insert-place': 'edits.insert-place',
    'insert-source': 'edits.insert-source',
    'heading-none': 'edits.heading-caret',
    'heading-top': 'edits.heading-top',
    'heading-bottom': 'edits.heading-bottom',
    'level-none': 'edits.level-needs-item',
    'level-outermost': 'edits.level-outermost',
    'level-first': 'edits.level-first-item',
    'level-deep': 'edits.level-deep',
    'element-none': 'edits.element-caret',
    'code-text': 'edits.code-select',
    'code-lines': 'edits.listing-lines',
    'reference-caret': 'outline.reference-caret',
    'reference-outside': 'edits.reference-outside',
    'reference-target': 'edits.target-no-id',
} as const satisfies Named<typeof EDIT_REFUSALS>;

const keyOf = <T extends Record<string, MessageKey>>(
    table: T,
    name: string,
    otherwise: MessageKey,
): MessageKey => (Object.hasOwn(table, name) ? table[name as keyof T] : otherwise) as MessageKey;

// Every key here takes no placeholder.
const refused = (key: MessageKey) => refusal(key as 'refusals.tree');

/** A page tree action the session refused, by its reason and the field it gave a value. */
export function treeRefusal(reason: string, intention: PublishingChange): Refusal {
    const { field, part, value = null } = intention.kind === 'page-tree' ? intention : {};
    const given = reason === 'geometry' && value !== null ? (part ?? field) : undefined;
    return refused((given && TAKES[given]) ?? keyOf(TREE, reason, 'refusals.tree'));
}

/** Fit or Extend to fit, refused with the session's outcome. */
export function fitRefusal(outcome: string): Refusal {
    return refused(keyOf(FIT, outcome, 'refusals.fit'));
}

/** A typed edit on the page, a table's or a link's command, an insert, a paragraph's kind or a
 * level the session refused, by its reason. */
export function editRefusal(reason: string): Refusal {
    return refused(keyOf(EDIT, reason, 'refusals.edit'));
}

/** The labels of a paragraph box's line paints, as Properties shows them. */
const LINE_LABELS: Readonly<Record<string, string>> = {
    stroke: 'Stroke',
    'rule-top': 'Rule above',
    'rule-bottom': 'Rule below',
};

/** The page tree's fields that are one option, a line's beside them. */
const ALONE: readonly string[] = ['wrap', 'wrap-side', 'wrap-gap', 'auto-size', 'grow'];

/** The labels of an object's options that are not their names, as Properties shows them. */
const OPTION_LABELS: Readonly<Record<string, string>> = {
    alt: 'Alternative text',
    'wrap-side': 'Side',
    'wrap-gap': 'Gap',
    'turn-at': 'First turn',
    'label-at': 'Label at',
    'label-side': 'Label side',
    'label-style': 'Label style',
    'auto-size': 'Automatic size',
    grow: 'Grows',
};
const titled = (name: string) => name.charAt(0).toUpperCase() + name.slice(1);
/** An object's option by its field's label: `wrap-gap.left`, its gap at one edge, is Left gap. */
function optionLabel(option: string) {
    const [name = '', edge] = option.split('.');
    const label = OPTION_LABELS[name] ?? titled(name);
    return edge ? `${titled(edge)} ${label.toLowerCase()}` : label;
}

/** The option of an object a change sets, and its value, '' emptying it: one of an object in text,
 * a figure's, or an object's wrap or how a line goes on a page. */
function optionSet(intention: PublishingChange): readonly [string, string] | undefined {
    if (intention.kind === 'text-object-set') return intention.options[0];
    if (intention.kind === 'figure-set') return [intention.field, intention.value];
    if (intention.kind !== 'page-tree' || intention.action !== 'set') return undefined;
    const { field, edge, value } = intention;
    return field && (ALONE.includes(field) || lineField(field))
        ? [edge ? `${field}.${edge}` : field, String(value ?? '')]
        : undefined;
}

/** What a change refused with a problem gave: a fill's value (the problem names what a fill
 * accepts), a field bound to a shared value, an element's style, a line's paint or a first line's
 * style, a language's hyphenation exceptions, a placed use, a paper, the image it placed, an
 * object's option, else the change itself. */
export function refusedValue(intention: PublishingChange, problem: string) {
    const fill =
        intention.kind === 'box-edit' && intention.field === 'fill'
            ? intention.value
            : intention.kind === 'paragraph-fields' && intention.box?.field === 'fill'
              ? intention.box.value
              : undefined;
    if (fill !== undefined) return refusal('session.fill-refused', { value: fill, problem });
    if (intention.kind === 'paragraph-fields' && intention.bound)
        return refusal('session.bound-refused', { ...intention.bound, problem });
    if (intention.kind === 'paragraph-fields' && intention.counted?.field === 'style')
        return refusal('session.style-refused', { value: intention.counted.value, problem });
    // A line's paint, and the style a first line takes, by the field's label.
    const box = intention.kind === 'paragraph-fields' ? intention.box : undefined;
    const line = box && LINE_LABELS[box.field];
    if (line) return refusal('session.field-refused', { field: line, value: box.value, problem });
    const lined = intention.kind === 'paragraph-fields' ? intention.paragraph : undefined;
    if (lined?.field === 'first-line-style')
        return refusal('session.field-refused', {
            field: 'First line style',
            value: lined.name ?? '',
            problem,
        });
    if (intention.kind === 'use-place')
        return refusal('session.use-refused', { artwork: intention.artwork, problem });
    if (intention.kind === 'hyphenate-exceptions')
        return refusal('session.field-refused', {
            field: `Exceptions in ${intention.language}`,
            value: intention.words,
            problem,
        });
    const set = optionSet(intention);
    if (set) {
        const [name, value] = set;
        const field = optionLabel(name);
        return value
            ? refusal('session.field-refused', { field, value, problem })
            : refusal('session.field-emptied-refused', { field, problem });
    }
    if (intention.kind === 'flow-set') return refusal('session.paper-refused', { problem });
    if (intention.kind === 'image-edit') return refusal('session.image-refused', { problem });
    return refusal('session.change-refused-because', { problem });
}
