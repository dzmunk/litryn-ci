// The options of a named style the Edit Style dialog writes (LANGUAGE §6), by section: each
// field's name (the option's, or the composition field's), its label, what it takes, and which
// change writes it. Literal data only.
import type { ParagraphField, TextStyleField } from '../protocol';
import { BREAKS, HYPHENATE_ACROSS } from '../../host/protocol_constants.mjs';
import { ALIGNMENT_CHOICES, COMPOSER_CHOICES, DIRECTION_CHOICES } from './typography_units';

/** What a field takes: an exact length, a whole number in a range, one of its choices, true or
 * false as a checkbox, the option's spelling as text, a composition value, or a list of
 * protrusion amounts. */
type StyleFieldKind = 'length' | 'count' | 'choice' | 'check' | 'text' | 'composition' | 'amounts';
/** Which change writes it: a character property, a paragraph field, a composition field, or a
 * part of the paragraph box. */
type StyleTarget = 'property' | 'paragraph' | 'composition' | 'box';

export interface StyleField {
    readonly name: string;
    readonly label: string;
    readonly section: string;
    readonly kind: StyleFieldKind;
    readonly target: StyleTarget;
    readonly choices?: readonly { value: string; label: string }[];
    /** A count's range. */
    readonly min?: number;
    readonly max?: number;
    /** What holds where nothing writes the field, as the option spells it (LANGUAGE §6). None for
     * one that depends on the element, as a heading's `keep-with-next` does. */
    readonly unset?: string;
    /** What the field takes, for one whose value alone does not tell. */
    readonly placeholder?: string;
}

/** What a field of a style says while the style leaves it empty: what it takes, or what holds. */
export const emptyText = ({ choices, unset, placeholder }: StyleField) =>
    placeholder ?? choices?.find((c) => c.value === unset)?.label ?? unset;

const OFF_ON = [
    { value: 'false', label: 'Off' },
    { value: 'true', label: 'On' },
];
/** A character property one of a closed set: the field lists it (`choices`) as a dropdown; a
 * value written otherwise shows as written. */
const pick = (field: StyleField, choices: readonly (readonly [string, string])[]): StyleField => ({
    ...field,
    kind: 'choice',
    choices: choices.map(([value, label]) => ({ value, label })),
});
const WEIGHTS = [
    ['100', '100 Thin'],
    ['200', '200 Extra Light'],
    ['300', '300 Light'],
    ['400', '400 Regular'],
    ['500', '500 Medium'],
    ['600', '600 Semibold'],
    ['700', '700 Bold'],
    ['800', '800 Extra Bold'],
    ['900', '900 Black'],
] as const;
const ON_OFF = [
    ['false', 'Off'],
    ['true', 'On'],
] as const;
const NUMBERED_OFF_ON = [
    { value: '0', label: 'Off' },
    { value: '1', label: 'On' },
];
const LINE = [
    { value: 'none', label: 'Off' },
    { value: 'true', label: 'On' },
    { value: '(skip: false)', label: 'Through descenders' },
];

const text = (
    name: TextStyleField,
    label: string,
    unset?: string,
    section = 'Character',
    placeholder?: string,
): StyleField => ({
    ...{ name, label, section, kind: 'text', target: 'property' },
    ...{ unset, placeholder },
});
const paragraph = (
    section: string,
    name: ParagraphField,
    label: string,
    kind: StyleFieldKind,
    extra: Partial<StyleField> = {},
): StyleField => ({ name, label, section, kind, target: 'paragraph', ...extra });
const composition = (
    section: string,
    name: string,
    label: string,
    extra: Partial<StyleField> = {},
): StyleField => ({ name, label, section, kind: 'composition', target: 'composition', ...extra });
const box = (
    name: string,
    label: string,
    kind: StyleFieldKind,
    unset?: string,
    placeholder?: string,
): StyleField => ({
    ...{ name, label, section: 'Paragraph rules and box', kind, target: 'box' },
    ...{ unset, placeholder },
});

/** The sections in their order (the workspace design's Properties for text). */
export const STYLE_SECTIONS = [
    'Character',
    'Underline and strike',
    'Scale and slant',
    'OpenType',
    'Language',
    'Paragraph',
    'Keeps and breaks',
    'Columns: span and split',
    'Drop cap',
    'First line',
    'Hyphenation',
    'Justification',
    'Paragraph rules and box',
    'Baseline grid',
] as const;

export const STYLE_FIELDS: readonly StyleField[] = [
    text('font-family', 'Font family', 'Tinos'),
    pick(text('font-weight', 'Weight', '400'), WEIGHTS),
    {
        ...text('italic', 'Italic', 'false'),
        kind: 'choice',
        choices: [...OFF_ON, { value: 'toggle', label: 'Toggle' }],
    },
    { ...text('font-size', 'Size', '12pt'), kind: 'length' },
    text('tracking', 'Tracking', '0em'),
    text('baseline-shift', 'Baseline shift', '0pt'),
    pick(text('caps', 'Capitals', 'none'), [
        ['none', 'None'],
        ['small', 'Small capitals'],
        ['all-small', 'All small capitals'],
        ['all', 'All capitals'],
    ]),
    text('color', 'Colour', 'black', 'Character', '#1e3c5a or a colour name'),
    pick(text('kerning', 'Kerning', 'metrics'), [
        ['metrics', 'Metrics'],
        ['optical', 'Optical'],
        ['none', 'None'],
    ]),
    {
        ...text('underline', 'Underline', 'none', 'Underline and strike'),
        kind: 'choice',
        choices: LINE,
    },
    text('strike', 'Strike', 'none', 'Underline and strike', 'none, true or a line'),
    {
        ...text('overline', 'Overline', 'none', 'Underline and strike'),
        kind: 'choice',
        choices: LINE,
    },
    text('text-stroke', 'Text stroke', 'none', 'Underline and strike', 'a paint or a line'),
    text('overprint', 'Overprint', undefined, 'Underline and strike', 'fill, stroke or both'),
    text('horizontal-scale', 'Horizontal scale', '100%', 'Scale and slant'),
    text('vertical-scale', 'Vertical scale', '100%', 'Scale and slant'),
    text('slant', 'Slant', '0deg', 'Scale and slant'),
    text('font-width', 'Font width', '100%', 'Scale and slant'),
    pick(text('ligatures', 'Ligatures', 'true', 'OpenType'), ON_OFF),
    pick(text('discretionary-ligatures', 'Discretionary ligatures', 'false', 'OpenType'), ON_OFF),
    pick(text('fractions', 'Fractions', 'false', 'OpenType'), ON_OFF),
    pick(text('ordinals', 'Ordinals', 'false', 'OpenType'), ON_OFF),
    pick(text('swash', 'Swash', 'false', 'OpenType'), ON_OFF),
    pick(text('digits', 'Digits', 'default', 'OpenType'), [
        ['default', 'Default'],
        ['lining', 'Lining'],
        ['oldstyle', 'Oldstyle'],
    ]),
    pick(text('digit-spacing', 'Digit spacing', 'default', 'OpenType'), [
        ['default', 'Default'],
        ['proportional', 'Proportional'],
        ['tabular', 'Tabular'],
    ]),
    text('stylistic-sets', 'Stylistic sets', undefined, 'OpenType', '[1, 3]'),
    text('features', 'OpenType features', undefined, 'OpenType', '["zero", "-calt"]'),
    text('math-font', 'Maths font', 'STIX Two Math', 'OpenType'),
    text('language', 'Language', 'en-US', 'Language'),
    composition('Paragraph', 'align', 'Alignment', { choices: ALIGNMENT_CHOICES }),
    composition('Paragraph', 'direction', 'Direction', { choices: DIRECTION_CHOICES }),
    paragraph('Paragraph', 'start-indent', 'Start indent', 'length'),
    paragraph('Paragraph', 'end-indent', 'End indent', 'length'),
    paragraph('Paragraph', 'first-indent', 'First-line indent', 'length', {
        placeholder: 'negative hangs',
    }),
    paragraph('Paragraph', 'leading', 'Leading', 'length', { unset: '1.2em' }),
    paragraph('Paragraph', 'space-before', 'Space before', 'length'),
    paragraph('Paragraph', 'space-after', 'Space after', 'length'),
    paragraph('Keeps and breaks', 'break-before', 'Break before', 'choice', {
        unset: 'none',
        choices: BREAKS.map((value) => ({
            value,
            label: value === 'none' ? 'None' : value[0]!.toUpperCase() + value.slice(1),
        })),
    }),
    paragraph('Keeps and breaks', 'keep-with-next', 'Keep with next (lines)', 'count', { min: 0 }),
    paragraph('Keeps and breaks', 'keep-together', 'Keep lines together', 'choice', {
        unset: 'false',
        choices: OFF_ON,
    }),
    paragraph('Keeps and breaks', 'orphans', 'Lines before a split', 'count', {
        ...{ min: 0, max: 8, unset: '2' },
    }),
    paragraph('Keeps and breaks', 'widows', 'Lines after a split', 'count', {
        ...{ min: 0, max: 8, unset: '2' },
    }),
    // A heading's or a block's (LANGUAGE §4): Properties shows it only on one.
    paragraph('Keeps and breaks', 'indent-next', 'Indent the next paragraph', 'check'),
    paragraph('Columns: span and split', 'span', 'Span', 'text', {
        placeholder: 'none, all, or 2 or more',
        unset: 'none',
    }),
    paragraph('Columns: span and split', 'split', 'Split (lanes)', 'text', {
        placeholder: 'none, or 2 or more',
        unset: 'none',
    }),
    paragraph('Columns: span and split', 'split-gutter', 'Split gutter', 'length', {
        unset: '1em',
    }),
    paragraph('Drop cap', 'drop-cap', 'Drop cap lines', 'count', { min: 1, max: 10 }),
    paragraph('First line', 'first-line-style', 'First line style', 'choice', { choices: [] }),
    composition('Hyphenation', 'hyphenate', 'Hyphenation', { choices: NUMBERED_OFF_ON }),
    paragraph('Hyphenation', 'hyphenate-min-word', 'Shortest word', 'count', {
        ...{ min: 1, max: 32, unset: '1' },
    }),
    paragraph('Hyphenation', 'hyphenate-min-before', 'Letters before', 'count', {
        min: 1,
        max: 16,
    }),
    paragraph('Hyphenation', 'hyphenate-min-after', 'Letters after', 'count', { min: 1, max: 16 }),
    paragraph('Hyphenation', 'hyphenate-limit', 'Hyphens in a row', 'count', {
        ...{ min: 0, max: 999999999, unset: '3', placeholder: '0 for no limit' },
    }),
    paragraph('Hyphenation', 'hyphenate-zone', 'Hyphenation zone', 'length', { unset: '0pt' }),
    paragraph('Hyphenation', 'hyphenate-capitalized', 'Hyphenate capitalised words', 'choice', {
        unset: 'true',
        choices: OFF_ON,
    }),
    paragraph('Hyphenation', 'hyphenate-across', 'Hyphenate across', 'choice', {
        unset: 'true',
        choices: Object.entries({
            true: 'Columns and pages',
            spread: 'Columns, not a page turn',
            false: 'Neither',
        } satisfies Record<(typeof HYPHENATE_ACROSS)[number], string>).map(([value, label]) => ({
            value,
            label,
        })),
    }),
    composition('Hyphenation', 'scoring.auto-hyphen-penalty', 'Hyphen penalty'),
    composition('Justification', 'word-spacing.min', 'Word spacing min (%)'),
    composition('Justification', 'word-spacing.desired', 'Word spacing desired (%)'),
    composition('Justification', 'word-spacing.max', 'Word spacing max (%)'),
    composition('Justification', 'letter-spacing.min', 'Letter spacing min (%)'),
    composition('Justification', 'letter-spacing.desired', 'Letter spacing desired (%)'),
    composition('Justification', 'letter-spacing.max', 'Letter spacing max (%)'),
    composition('Justification', 'glyph-scaling.min', 'Glyph scaling min (%)'),
    composition('Justification', 'glyph-scaling.max', 'Glyph scaling max (%)'),
    composition('Justification', 'protrusion', 'Optical margin alignment', {
        choices: NUMBERED_OFF_ON,
    }),
    // A list of rows: each row's characters and their left and right hangs.
    composition('Justification', 'protrusion-amounts', 'Protrusion amounts', { kind: 'amounts' }),
    paragraph('Justification', 'balance-lines', 'Balance ragged lines', 'choice', {
        choices: OFF_ON,
    }),
    composition('Justification', 'composer', 'Composer', { choices: COMPOSER_CHOICES }),
    composition('Justification', 'scoring.line-penalty', 'Line penalty'),
    box('fill', 'Fill', 'text', 'none', 'none or a colour name'),
    box('stroke', 'Stroke', 'text', 'none', 'none or a colour name'),
    box('stroke-width', 'Stroke width', 'length', '1pt'),
    box('rule-top', 'Rule above', 'text', 'none', 'none or a colour name'),
    box('rule-top-width', 'Rule above width', 'length', '1pt'),
    box('rule-bottom', 'Rule below', 'text', 'none', 'none or a colour name'),
    box('rule-bottom-width', 'Rule below width', 'length', '1pt'),
    box('corner', 'Corner', 'length', '0pt'),
    // Its default is 4pt at an edge with a fill or a line, none at another.
    box('inset', 'Inset', 'length'),
    box('inset-top', 'Top inset', 'length'),
    box('inset-right', 'Right inset', 'length'),
    box('inset-bottom', 'Bottom inset', 'length'),
    box('inset-left', 'Left inset', 'length'),
    box('box-width', 'Box width', 'text', 'column', 'column, text or 3in'),
    paragraph('Baseline grid', 'baseline-grid-align', 'Align to baseline grid', 'choice', {
        unset: 'false',
        choices: OFF_ON,
    }),
];
