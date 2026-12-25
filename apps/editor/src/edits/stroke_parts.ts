// A box's stroke and inset as written (LANGUAGE §5, §6): a stroke of one line, a line's record or
// a record of edges, read for its width and its top and bottom edges' paint and width; an inset of
// one length or a record of sides, read side by side. These are the parts the Edit Style dialog and
// Properties for text show for a paragraph box, each from the nearest writer that writes it, as
// they merge by name (LANGUAGE "Records and lines").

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
const STROKE_PARTS: Readonly<Record<string, readonly [string | null, 'paint' | 'width']>> = {
    'stroke-width': [null, 'width'],
    'rule-top': ['top', 'paint'],
    'rule-top-width': ['top', 'width'],
    'rule-bottom': ['bottom', 'paint'],
    'rule-bottom-width': ['bottom', 'width'],
};

const EDGES = ['top', 'right', 'bottom', 'left'];

/** The part `name` (a key of STROKE_PARTS) of the stroke written as `stroke`, '' where it writes
 * none: an edge written as a line's name is its paint, and a stroke of one line is each edge's
 * line (LANGUAGE "Records and lines"). */
export function strokePart(stroke: string | undefined, name: string) {
    const [edge, part] = STROKE_PARTS[name]!;
    if (stroke === undefined) return '';
    const whole = recordOptions(stroke);
    const edged = !!whole && EDGES.some((e) => e in whole);
    // The line the part is read in, as written: the edge's in a record of edges, else the one.
    const line = edge === null || !edged ? stroke : whole?.[edge];
    if (line === undefined || (edge === null && edged)) return '';
    const record = recordOptions(line);
    return record ? (record[part] ?? '') : part === 'paint' ? line.trim() : '';
}

/** The inset's sides, each field read and written alone. */
export const INSET_SIDES: Readonly<Record<string, string>> = {
    'inset-top': 'top',
    'inset-right': 'right',
    'inset-bottom': 'bottom',
    'inset-left': 'left',
};

/** Side `name` (a key of INSET_SIDES) of the inset written as `inset`, '' where it writes none:
 * one length is every side's. */
export function insetSide(inset: string | undefined, name: string) {
    if (inset === undefined) return '';
    const record = recordOptions(inset);
    return record ? (record[INSET_SIDES[name]!] ?? '') : inset.trim();
}

/** Whether `name` is a part of a box option, read from the option written whole. */
export const isBoxPart = (name: string) => name in STROKE_PARTS || name in INSET_SIDES;

/** Part `name` (isBoxPart) of the box options written in `options`, '' where they write none. */
export const boxPart = (options: Readonly<Record<string, string | null>>, name: string) =>
    name in INSET_SIDES
        ? insetSide(options.inset ?? undefined, name)
        : strokePart(options.stroke ?? undefined, name);
