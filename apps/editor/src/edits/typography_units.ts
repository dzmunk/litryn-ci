// Exact entry checks for justification ranges. A range's part is spelled as its source value, a
// Ratio such as "75%", "99.9999%" or "-0.4%". Entries finer than the part's unit or outside its
// range are refused here instead of being rounded and written back; the native owner checks
// again.
import { say } from '../messages/say';

type RangePart =
    | 'word-spacing.min'
    | 'word-spacing.desired'
    | 'word-spacing.max'
    | 'glyph-scaling.min'
    | 'glyph-scaling.desired'
    | 'glyph-scaling.max'
    | 'letter-spacing.min'
    | 'letter-spacing.desired'
    | 'letter-spacing.max';

/** Each part's decimals and bounds in percent. Every part of a range shares its bounds; the native
 * owner also keeps min <= desired <= max in the merged record. */
const WORD = { decimals: 0, low: 50, high: 200 },
    GLYPH = { decimals: 4, low: 98, high: 102 },
    LETTER = { decimals: 2, low: -5, high: 5 };
const RANGE_PARTS: Record<RangePart, { decimals: number; low: number; high: number }> = {
    'word-spacing.min': WORD,
    'word-spacing.desired': WORD,
    'word-spacing.max': WORD,
    'glyph-scaling.min': GLYPH,
    // Desired glyph scaling other than 100% is not available yet.
    'glyph-scaling.desired': { decimals: 4, low: 100, high: 100 },
    'glyph-scaling.max': GLYPH,
    'letter-spacing.min': LETTER,
    'letter-spacing.desired': LETTER,
    'letter-spacing.max': LETTER,
};

export const isRangePart = (field: string): field is RangePart => Object.hasOwn(RANGE_PARTS, field);

/** Percentage text for one range part, as its source Ratio, or null. */
function rangeEntry(text: string, part: RangePart): string | null {
    const { decimals, low, high } = RANGE_PARTS[part],
        trimmed = text.trim(),
        m = /^(-?)(\d{1,3})(?:\.(\d+))?$/.exec(trimmed);
    if (!m || (m[3]?.length ?? 0) > decimals) return null;
    const scale = 10 ** decimals,
        value = (m[1] ? -1 : 1) * Number(m[2] + (m[3] ?? '').padEnd(decimals, '0'));
    if (value < low * scale || value > high * scale) return null;
    return `${value === 0 ? trimmed.replace(/^-/, '') : trimmed}%`;
}

/** The bounds of one part as entry help: "50% to 100%". */
const rangeHelp = (part: RangePart) => `${RANGE_PARTS[part].low}% to ${RANGE_PARTS[part].high}%`;

// The editor's shortcuts write ordinary values: each is the fields it sets, as the composition
// and style intentions take them (a range's part as its source value, a length exact in inches).
// Each is the whole set; the session writes only the fields that change what the target would
// otherwise have, read from the document's styles where the bytes are made.
type CompositionPair = readonly [string, number | string];
const GLYPH_SCALING: readonly CompositionPair[] = [
    ['glyph-scaling.min', '99%'],
    ['glyph-scaling.max', '101%'],
];
/** Document composition starting sets, by their place in the Properties choice; [] removes. */
export const COMPOSITION_SHORTCUTS: readonly (readonly CompositionPair[])[] = [
    [],
    [['align', 1], ['hyphenate', 1], ...GLYPH_SCALING, ['protrusion', 1]],
    [
        ['align', 1],
        ['word-spacing.min', '100%'],
        ['word-spacing.max', '100%'],
        ...GLYPH_SCALING,
        ['letter-spacing.min', '-0.4%'],
        ['letter-spacing.max', '0.8%'],
    ],
    [
        ['align', 1],
        ['protrusion', 1],
    ],
];
type Inches = { numerator: string; denominator: string };
const points = (n: number): Inches => {
    let a = n,
        b = 72;
    while (b) [a, b] = [b, a % b];
    return n
        ? { numerator: String(n / a), denominator: String(72 / a) }
        : { numerator: '0', denominator: '1' };
};
const newStyle = (size: number, leading: number, display: boolean, narrow: boolean) => ({
    settings: {
        'font-size': points(size),
        language: 'en-us',
        'font-weight': display ? 700 : 400,
        italic: false,
        leading: points(leading),
        'space-before': points(0),
        'space-after': points(display ? 12 : 6),
        'break-before': 'none',
        'keep-with-next': display ? 1 : 0,
        orphans: display ? 0 : 2,
        widows: display ? 0 : 2,
    },
    composition: [
        ['align', display ? 0 : 1],
        ['hyphenate', display ? 0 : 1],
        ['word-spacing.min', '75%'],
        ['word-spacing.max', narrow ? '175%' : '150%'],
        ['glyph-scaling.min', display ? '100%' : '99%'],
        ['glyph-scaling.max', display ? '100%' : '101%'],
        ['letter-spacing.min', '0%'],
        ['letter-spacing.max', '0%'],
        ['protrusion', display ? 0 : 1],
        ['scoring.line-penalty', 10],
        ['scoring.auto-hyphen-penalty', display ? 0 : narrow ? 25 : 50],
    ] as CompositionPair[],
});
/** New Style from Preset's starting sets: Book body, Narrow column, Display heading. */
export const STYLE_SHORTCUTS = [
    newStyle(11, 14, false, false),
    newStyle(10, 13, false, true),
    newStyle(24, 28, true, false),
];

const CHOICES: Record<string, readonly string[]> = {
    align: ['0', '1', '2', '3', '4', '5'],
    hyphenate: ['0', '1'],
    protrusion: ['0', '1'],
    // A paragraph's direction is written left to right or right to left; from its text is the
    // default, never written (LANGUAGE §6).
    direction: ['1', '2'],
};
const SCORING = ['scoring.line-penalty', 'scoring.auto-hyphen-penalty'];

/** The value the composition intention takes for a field as typed, or why it is refused. */
export function compositionValue(
    field: string,
    typed: string,
): { value: string | number } | string {
    const text = typed.trim();
    if (field === 'language')
        return text && text.length <= 255 ? { value: text } : say('edits.language-tag');
    if (isRangePart(field)) {
        const value = rangeEntry(text.replace(/%$/, ''), field);
        const { decimals } = RANGE_PARTS[field];
        return value === null
            ? decimals
                ? say('edits.percentage', { range: rangeHelp(field), decimals })
                : say('edits.percentage-whole', { range: rangeHelp(field) })
            : { value };
    }
    if (SCORING.includes(field))
        return /^\d{1,7}$/.test(text) && Number(text) <= 1_000_000
            ? { value: Number(text) }
            : say('edits.whole-number', { min: 0, max: '1,000,000' });
    const choices = CHOICES[field];
    if (!choices) throw Error(`${field} is not a composition setting.`);
    return choices.includes(text) ? { value: Number(text) } : say('edits.listed-value');
}
