// The options of a named style the Edit Style dialog writes (LANGUAGE §6), by section: each
// field's name (the option's, or the composition field's), its label, what it takes, and which
// change writes it. Literal data only.
import { MOST_COLUMNS } from './pages';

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
    readonly placeholder?: string;
}

const OFF_ON = [
    { value: 'false', label: 'Off' },
    { value: 'true', label: 'On' },
];
const NUMBERED_OFF_ON = [
    { value: '0', label: 'Off' },
    { value: '1', label: 'On' },
];
const LINE = [
    { value: 'false', label: 'Off' },
    { value: 'true', label: 'On' },
    { value: '(skip: false)', label: 'Through descenders' },
];
const ALIGNMENTS = [
    'Start',
    'Justify',
    'Centre',
    'End',
    'Justify, last line centred',
    'Justify all lines',
].map((label, i) => ({ value: String(i), label }));

const text = (name: string, label: string, placeholder = ''): StyleField => ({
    name,
    label,
    section: 'Character',
    kind: 'text',
    target: 'property',
    placeholder,
});
const paragraph = (
    section: string,
    name: string,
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
    placeholder: string,
): StyleField => ({
    name,
    label,
    section: 'Paragraph box',
    kind,
    target: 'box',
    placeholder,
});

export const STYLE_SECTIONS = [
    'Character',
    'Paragraph',
    'Keeps and breaks',
    'Composition',
    'Paragraph box',
] as const;

export const STYLE_FIELDS: readonly StyleField[] = [
    text('font-family', 'Font family', 'Tinos, or several: Tinos, Noto Serif Thai'),
    { ...text('font-size', 'Size'), kind: 'length', placeholder: '11pt' },
    text('language', 'Language', 'en'),
    text('font-weight', 'Weight', 'true, false or 1 to 1000'),
    {
        ...text('italic', 'Italic'),
        kind: 'choice',
        choices: [...OFF_ON, { value: 'toggle', label: 'Toggle' }],
    },
    { ...text('underline', 'Underline'), kind: 'choice', choices: LINE },
    { ...text('overline', 'Overline'), kind: 'choice', choices: LINE },
    text('color', 'Colour', '#1e3c5a or a colour name'),
    text('tracking', 'Tracking', '0.05em'),
    text('caps', 'Capitals', 'small, all-small or all'),
    text('figures', 'Figures', 'lining or oldstyle'),
    text('figure-spacing', 'Figure spacing', 'tabular or proportional'),
    text('ligatures', 'Ligatures', 'true or false'),
    text('discretionary-ligatures', 'Discretionary ligatures', 'true or false'),
    text('kerning', 'Kerning', 'metrics, none or optical'),
    text('fractions', 'Fractions', 'true or false'),
    text('ordinals', 'Ordinals', 'true or false'),
    text('swash', 'Swash', 'true or false'),
    text('stylistic-sets', 'Stylistic sets', '[1, 3]'),
    text('features', 'OpenType features', '["zero", "-calt"]'),
    text('baseline-shift', 'Baseline shift', '2pt'),
    text('horizontal-scale', 'Horizontal scale', '90%'),
    text('vertical-scale', 'Vertical scale', '110%'),
    text('slant', 'Slant', '12deg'),
    text('font-width', 'Font width', '87.5%'),
    text('strike', 'Strike', 'true, false or a line'),
    text('text-stroke', 'Text stroke', 'none, a paint or a line'),
    text('overprint', 'Overprint', 'none, fill, stroke or both'),
    text('math-font', 'Maths font', 'Latin Modern Math'),
    composition('Paragraph', 'align', 'Alignment', { choices: ALIGNMENTS }),
    composition('Paragraph', 'direction', 'Direction', {
        choices: [
            { value: '1', label: 'Left to right' },
            { value: '2', label: 'Right to left' },
        ],
    }),
    paragraph('Paragraph', 'leading', 'Leading', 'length', { placeholder: '14pt' }),
    paragraph('Paragraph', 'space-before', 'Space before', 'length'),
    paragraph('Paragraph', 'space-after', 'Space after', 'length'),
    paragraph('Paragraph', 'start-indent', 'Start indent', 'length'),
    paragraph('Paragraph', 'first-indent', 'First-line indent', 'length', {
        placeholder: 'negative hangs',
    }),
    paragraph('Paragraph', 'end-indent', 'End indent', 'length'),
    paragraph('Paragraph', 'drop-cap', 'Drop cap (lines)', 'count', { min: 1, max: 10 }),
    paragraph('Paragraph', 'split', 'Split (lanes)', 'count', { min: 2, max: MOST_COLUMNS }),
    paragraph('Paragraph', 'split-gutter', 'Split gutter', 'length'),
    paragraph('Paragraph', 'span', 'Span', 'text', { placeholder: 'all, or 2 or more columns' }),
    paragraph('Paragraph', 'first-line-style', 'First line style', 'choice', { choices: [] }),
    paragraph('Paragraph', 'baseline-grid-align', 'Align to baseline grid', 'choice', {
        choices: OFF_ON,
    }),
    paragraph('Keeps and breaks', 'break-before', 'Break before', 'choice', {
        choices: ['none', 'column', 'frame', 'page', 'left', 'right'].map((value) => ({
            value,
            label: value === 'none' ? 'None' : value[0]!.toUpperCase() + value.slice(1),
        })),
    }),
    paragraph('Keeps and breaks', 'keep-with-next', 'Keep with next (lines)', 'count', { min: 0 }),
    paragraph('Keeps and breaks', 'orphans', 'Lines before a split', 'count', { min: 0, max: 8 }),
    paragraph('Keeps and breaks', 'widows', 'Lines after a split', 'count', { min: 0, max: 8 }),
    paragraph('Keeps and breaks', 'keep-together', 'Keep lines together', 'choice', {
        choices: OFF_ON,
    }),
    // A heading's or a block's (LANGUAGE §4): Properties shows it only on one.
    paragraph('Keeps and breaks', 'indent-after', 'Indent the next paragraph', 'check'),
    paragraph('Paragraph', 'balance-lines', 'Balance ragged lines', 'choice', { choices: OFF_ON }),
    composition('Composition', 'composer', 'Composer', {
        choices: [
            { value: '0', label: 'Paragraph' },
            { value: '1', label: 'Line' },
        ],
    }),
    composition('Composition', 'hyphenate', 'Hyphenation', { choices: NUMBERED_OFF_ON }),
    paragraph('Composition', 'hyphenate-min-word', 'Shortest word', 'count', { min: 1, max: 32 }),
    paragraph('Composition', 'hyphenate-before', 'Letters before', 'count', { min: 1, max: 16 }),
    paragraph('Composition', 'hyphenate-after', 'Letters after', 'count', { min: 1, max: 16 }),
    paragraph('Composition', 'hyphenate-limit', 'Hyphens in a row', 'count', {
        min: 0,
        max: 999999999,
        placeholder: '0 for no limit',
    }),
    paragraph('Composition', 'hyphenate-capitalized', 'Hyphenate capitalised words', 'choice', {
        choices: OFF_ON,
    }),
    paragraph('Composition', 'hyphenate-zone', 'Hyphenation zone', 'length'),
    paragraph('Composition', 'hyphenate-across', 'Hyphenate across', 'choice', {
        choices: [
            { value: 'true', label: 'Columns and pages' },
            { value: 'spread', label: 'Columns, not a page turn' },
            { value: 'false', label: 'Neither' },
        ],
    }),
    composition('Composition', 'word-spacing.min', 'Word spacing min (%)'),
    composition('Composition', 'word-spacing.desired', 'Word spacing desired (%)'),
    composition('Composition', 'word-spacing.max', 'Word spacing max (%)'),
    composition('Composition', 'letter-spacing.min', 'Letter spacing min (%)'),
    composition('Composition', 'letter-spacing.desired', 'Letter spacing desired (%)'),
    composition('Composition', 'letter-spacing.max', 'Letter spacing max (%)'),
    composition('Composition', 'glyph-scaling.min', 'Glyph scaling min (%)'),
    composition('Composition', 'glyph-scaling.max', 'Glyph scaling max (%)'),
    composition('Composition', 'protrusion', 'Optical margin alignment', {
        choices: NUMBERED_OFF_ON,
    }),
    // A list of rows: each row's characters and their left and right hangs.
    composition('Composition', 'protrusion-amounts', 'Protrusion amounts', { kind: 'amounts' }),
    composition('Composition', 'scoring.line-penalty', 'Line penalty'),
    composition('Composition', 'scoring.auto-hyphen-penalty', 'Hyphen penalty'),
    box('fill', 'Fill', 'text', 'none or a colour name'),
    box('stroke', 'Stroke', 'text', 'none or a colour name'),
    box('stroke-width', 'Stroke width', 'length', '1pt'),
    box('rule-top', 'Rule above', 'text', 'none or a colour name'),
    box('rule-top-width', 'Rule above width', 'length', '1pt'),
    box('rule-bottom', 'Rule below', 'text', 'none or a colour name'),
    box('rule-bottom-width', 'Rule below width', 'length', '1pt'),
    box('corner', 'Corner', 'length', '4pt'),
    box('inset', 'Inset', 'length', '6pt'),
    box('box-width', 'Box width', 'text', 'column, text or a length'),
];
