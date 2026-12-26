// How text wraps an object (LANGUAGE §5 "Text wrap"), as its controls show it: the choices in plain
// words, and its gap as its option writes it, one length on every side or one to an edge.
import type { WrapEdge, WrapKind, WrapSide } from '../protocol';
import { typedUnit } from './pages';

/** What text does where it meets the object. */
export const WRAP_CHOICES: readonly { value: WrapKind; label: string; icon: string }[] = [
    { value: 'none', label: 'None', icon: 'wrapNone' },
    { value: 'bounds', label: 'Around its box', icon: 'wrapBounds' },
    { value: 'outline', label: 'Around its shape', icon: 'wrapOutline' },
    { value: 'jump', label: 'Above and below', icon: 'wrapJump' },
    { value: 'jump-column', label: 'Jump to next column', icon: 'wrapJumpCol' },
];

/** The side of the object that text beside it takes. */
export const SIDE_CHOICES: readonly { value: WrapSide; label: string }[] = [
    { value: 'both', label: 'Both sides' },
    { value: 'largest', label: 'Larger side' },
    { value: 'left', label: 'Left' },
    { value: 'right', label: 'Right' },
    { value: 'inside', label: 'Inside' },
    { value: 'outside', label: 'Outside' },
];

/** Whether text stands beside an object wrapped so, on a side of it. */
export const sided = (kind: string) => kind === 'bounds' || kind === 'outline';

/** The gap where none is written. */
export const NO_GAP = '0pt';
/** A gap as written: the length on every side, '' for none, or each edge's in the order named. */
export type WrapGap = string | Partial<Record<WrapEdge, string>>;

const EDGE = /^(top|right|bottom|left|inside|outside)\s*:\s*([\s\S]+)$/;

/** The parts of a list between its own commas. */
function parts(list: string) {
    const out = [''];
    let depth = 0;
    for (const c of list) {
        if (c === '(' || c === '[') ++depth;
        else if (c === ')' || c === ']') --depth;
        if (c === ',' && !depth) out.push('');
        else out[out.length - 1] += c;
    }
    return out.map((part) => part.trim()).filter((part) => part);
}

/** The gap `written` gives; one that is neither a length nor a record of edges (a name) as it
 * stands. */
export function readGap(written: string): WrapGap {
    const text = written.replace(/--[^\n]*/g, '').trim();
    if (!text.startsWith('(') || !text.endsWith(')')) return text;
    const edges: Partial<Record<WrapEdge, string>> = {};
    for (const part of parts(text.slice(1, -1))) {
        const named = EDGE.exec(part);
        if (!named) return text;
        edges[named[1] as WrapEdge] = named[2]!;
    }
    return edges;
}

/** A gap's edges in the order its fields stand, `facing` its sides the spine's and the outer one. */
export const gapEdges = (facing: boolean): readonly WrapEdge[] =>
    facing ? ['top', 'bottom', 'inside', 'outside'] : ['top', 'bottom', 'left', 'right'];

/** The one length `gap` keeps on every side, '' for none; null where its edges differ. */
export function evenGap(gap: WrapGap, facing: boolean): string | null {
    if (typeof gap === 'string') return gap;
    const [first, ...others] = gapEdges(facing).map((edge) => gap[edge] ?? '');
    return others.every((length) => length === first) ? first! : null;
}

/** The gap at `edge`, '' for none. */
export const gapAt = (gap: WrapGap, edge: WrapEdge) =>
    typeof gap === 'string' ? gap : (gap[edge] ?? '');

/** A gap as typed: a bare number is in the unit `gap` is written in, or in points. */
export function typedGap(typed: string, gap: WrapGap) {
    const text = typed.trim();
    if (!/^(\d+(\.\d*)?|\.\d+)$/.test(text)) return text;
    const lengths = typeof gap === 'string' ? [gap] : Object.values(gap);
    return text + (lengths.map(typedUnit).find((unit) => unit) ?? 'pt');
}
