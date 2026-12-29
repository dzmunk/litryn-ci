// The counts offered by Insert › Table. The number fields step within these limits and
// the command checks the values the person typed before making any cells.
export const tableCounts = {
    columns: { min: 1, max: 20 },
    rows: { min: 1, max: 50 },
} as const;

/** The first count to correct, or null when the table fits. */
export function invalidCount(columns: string, rows: string) {
    for (const side of ['columns', 'rows'] as const) {
        const value = side === 'columns' ? columns : rows;
        const { min, max } = tableCounts[side];
        if (!/^\d+$/.test(value) || Number(value) < min || Number(value) > max) return side;
    }
    return null;
}
