// A box's stroke as written (LANGUAGE §5, §6): one line, a line's record or a record of edges,
// read for its width and its top and bottom edges' paint and width, the fields the Edit Style
// dialog and Properties for text show for a paragraph box's stroke and rules.

/** A record's top-level options (`(paint: rust, width: 1pt)`), or null for any other value. */
function recordOptions(text: string): Record<string, string> | null {
    const t = text.trim();
    if (!t.startsWith('(') || !t.endsWith(')')) return null;
    const out: Record<string, string> = {};
    let depth = 0,
        from = 1;
    for (let i = 1; i < t.length; i++) {
        const c = t[i];
        if (c === '(' || c === '[') depth++;
        else if ((c === ')' || c === ']') && depth > 0) depth--;
        else if ((c === ',' || i === t.length - 1) && depth === 0) {
            const part = t.slice(from, i);
            const colon = part.indexOf(':');
            if (colon > 0) out[part.slice(0, colon).trim()] = part.slice(colon + 1).trim();
            from = i + 1;
        }
    }
    return out;
}

/** The stroke's width and its top and bottom edges (the rules), as `stroke:` writes them: a
 * line's record, or a record of edges. */
export const STROKE_PARTS: Readonly<Record<string, readonly [string | null, 'paint' | 'width']>> = {
    'stroke-width': [null, 'width'],
    'rule-top': ['top', 'paint'],
    'rule-top-width': ['top', 'width'],
    'rule-bottom': ['bottom', 'paint'],
    'rule-bottom-width': ['bottom', 'width'],
};

/** The part `name` (a key of STROKE_PARTS) of the stroke written as `stroke`, '' where it writes
 * none: an edge written as a line's name is its paint. */
export function strokePart(stroke: string | undefined, name: string) {
    const [edge, part] = STROKE_PARTS[name]!;
    const line = stroke === undefined ? null : recordOptions(stroke);
    const record = edge === null ? line : line?.[edge] ? recordOptions(line[edge]!) : null;
    const named = edge !== null && part === 'paint' && !record ? (line?.[edge] ?? '') : '';
    return record?.[part] ?? named;
}
