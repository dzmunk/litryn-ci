// Exact entry checks for justification ranges. A range's part is spelled as its source value, a
// Ratio such as "75%", "99.9999%" or "-0.4%". Entries finer than the part's unit or outside its
// range are refused here instead of being rounded and written back; the native owner checks
// again.

export type RangePart =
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
export const RANGE_PARTS: Record<RangePart, { decimals: number; low: number; high: number }> = {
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
export function rangeEntry(text: string, part: RangePart): string | null {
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
export const rangeHelp = (part: RangePart) =>
    `${RANGE_PARTS[part].low}% to ${RANGE_PARTS[part].high}%`;
