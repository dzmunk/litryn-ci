// The change a field of Properties for text writes on the caret's paragraph (LANGUAGE §6): a
// text property, a paragraph field or one of its box's fill, corner, inset and width, checked as
// the same field of a style is (style_change.ts) and written by the paragraph's own-fields
// operation. Reset removes what the paragraph writes, so its style's value applies again. A
// typed value that is no literal of the field's kind but an expression reading a `\let` value
// (`gutter`, `gutter * 2`) binds the field: it is written as that expression (LANGUAGE §5), and the
// session refuses one giving a kind the field does not take.
import { say } from '../messages/say';
import type { ParagraphBoxField, PublishingChange } from '../protocol';
import { styleChange, styleField, styleReset } from './style_change';
import { INSET_SIDES } from './stroke_parts';
import type { StyleField } from './style_fields';
import { bindsValues } from './value_reads';

type FieldsChange = Extract<PublishingChange, { kind: 'paragraph-fields' }>;
/** What a set writes: one of the operation's parts. */
type FieldSet = Pick<FieldsChange, 'property' | 'paragraph' | 'box' | 'bound'>;

/** A line's paint and width, the stroke's and its top and bottom edges' (the rules), removed as
 * a style's are (`none`, and the default width). */
const LINE_PARTS = new Set([
    'stroke',
    'stroke-width',
    'rule-top',
    'rule-top-width',
    'rule-bottom',
    'rule-bottom-width',
]);
/** The box options a paragraph writes itself: its fill, corner, inset (whole or by side) and
 * width, removed by an empty value, and its lines' parts. */
const PARAGRAPH_BOX = new Set([
    'fill',
    'corner',
    'inset',
    ...Object.keys(INSET_SIDES),
    'box-width',
    ...LINE_PARTS,
]);

/** Whether Properties for text writes `field` on the paragraph through the operation. */
export const paragraphWrites = (field: StyleField) =>
    field.target === 'property' ||
    field.target === 'paragraph' ||
    (field.target === 'box' && PARAGRAPH_BOX.has(field.name));

/** A style's change as the paragraph's set for `field`, or why there is none. */
function asSet(change: PublishingChange | string, field?: StyleField): FieldSet | string {
    if (typeof change === 'string') return change;
    if (change.kind === 'style-property') {
        const { kind: _kind, style: _style, ...property } = change;
        return { property };
    }
    if (change.kind === 'style-paragraph') {
        const { kind: _kind, style: _style, ...paragraph } = change;
        return { paragraph };
    }
    if (change.kind === 'box-edit' && field && PARAGRAPH_BOX.has(field.name) && !change.corner)
        return { box: { field: field.name as ParagraphBoxField, value: change.value } };
    return say('edits.paragraph-style-only');
}

/** What setting `field` to the typed text writes on the paragraph, or why it is refused: a
 * literal of its kind, else, typed as an expression reading one of `values`, the field bound to
 * it. */
export function paragraphSet(
    field: StyleField,
    typed: string,
    values: ReadonlySet<string> = new Set(),
): FieldSet | string {
    if (!paragraphWrites(field)) return say('edits.paragraph-style-only');
    const set = asSet(styleChange('', field, typed), field);
    const expression = typed.trim();
    return typeof set === 'string' && bindsValues(expression, values)
        ? { bound: { field: field.name, value: expression } }
        : set;
}

/** What resetting `field` removes from the paragraph, or why it cannot: a box option's empty
 * value takes the paragraph's own part away, a line's paint or width alone. */
const paragraphReset = (field: StyleField): FieldSet | string =>
    !paragraphWrites(field)
        ? say('edits.paragraph-style-only')
        : field.target === 'box'
          ? { box: { field: field.name as ParagraphBoxField, value: '' } }
          : asSet(styleReset('', field));

/** Resolve the setting by its native name. Reset is distinct from an empty field. */
export function paragraphSetting(
    name: string,
    reset: boolean,
    value: string,
    values: ReadonlySet<string>,
) {
    const field = styleField(name);
    if (!field) return say('paragraph.not-a-setting', { field: name });
    return reset ? paragraphReset(field) : paragraphSet(field, value, values);
}
