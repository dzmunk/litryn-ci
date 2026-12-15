// Pages as Properties names and writes them: a page producer's display name, its decorations,
// the named paper a size is, and exact lengths spelled in a unit (LANGUAGE §5, §7). Pure: no DOM,
// no session.
import { say } from '../messages/say';
import type { ExactInches, LengthUnit, PublishingState } from '../protocol';

/** A page producer's name for display: its id, or for one written without an id (LANGUAGE §3,
 * `@paginateN`, `@pageN`) Paginate N, or the page's number in page order. */
export function producerName(graph: PublishingState, id: string) {
    const flow = /^@paginate([1-9][0-9]*)$/.exec(id);
    if (flow) return `Paginate ${flow[1]}`;
    if (/^@page[1-9][0-9]*$/.test(id)) {
        const index = graph.pages.findIndex((page) => page.id === id);
        return index < 0 ? 'Page' : `Page ${index + 1}`;
    }
    return id;
}

/** What decorates a page: itself when declared, else the flow that generated it. */
export function decorationOwnerOf(graph: PublishingState, pageId: string) {
    const page = graph.pages.find((row) => row.id === pageId);
    return !page ? '' : page.flow === null ? page.id : graph.flows[page.flow].id;
}

/** A declared page's or a flow's decorations, artwork names in paint order: its top-level
 * instance nodes with no id of their own, other than its headers and footers (`@headerN`,
 * `@footerN`, which `header:` and `footer:` write). Null when they are by page (`first:`,
 * `rest:`): those are edited in source. */
export function decorationsOf(graph: PublishingState | null, ownerId: string): string[] | null {
    if (!graph || graph.outcome !== 0) return [];
    const owner = graph.owners.findIndex(
        (row) => (row.kind === 'page' || row.kind === 'flow') && row.id === ownerId,
    );
    if (owner < 0) return [];
    const margin = (artwork: number | undefined) =>
        artwork !== undefined &&
        /^@(?:header|footer)[1-9][0-9]*$/.test(graph.owners[artwork]?.id ?? '');
    const rows = graph.nodes.filter(
        (node) =>
            node.owner === owner &&
            node.kind === 'instance' &&
            !node.id &&
            node.depth === 0 &&
            !margin(node.artwork),
    );
    if (rows.some((node) => node.on !== 'all')) return null;
    return rows.map((node) => (node.artwork === undefined ? '' : graph.owners[node.artwork].id));
}

/** The exact width and height of each named paper `size:` takes, in the wire's order 1 to 8
 * (A3, A4, A5, A6, B5, Letter, Legal, Tabloid), as reduced inches. */
const PAPERS = [
    ['1485/127', '2100/127'],
    ['1050/127', '1485/127'],
    ['740/127', '1050/127'],
    ['525/127', '740/127'],
    ['880/127', '1250/127'],
    ['17/2', '11'],
    ['17/2', '14'],
    ['11', '17'],
];
const fraction = (q: ExactInches) =>
    `${q.numerator}${q.denominator === '1' ? '' : '/' + q.denominator}`;

/** The named paper (1 to 8) whose exact size this is; 0 for none. */
export function paperIndex(width: ExactInches, height: ExactInches) {
    return PAPERS.findIndex(([w, h]) => fraction(width) === w && fraction(height) === h) + 1;
}

/** Inches per unit, as a fraction. */
const UNITS: Record<string, [bigint, bigint]> = {
    in: [1n, 1n],
    mm: [5n, 127n],
    cm: [50n, 127n],
    pt: [1n, 72n],
    pc: [1n, 6n],
};
export const LENGTH_UNITS = Object.keys(UNITS);
// The most columns a frame or paginate holds, and so the most a span or a split takes: any count
// an unsigned 32-bit word holds but its last (LANGUAGE §12 "Limits").
export const MOST_COLUMNS = 4294967294;
const gcd = (a: bigint, b: bigint): bigint => (b ? gcd(b, a % b) : a < 0n ? -a : a);
const LIMIT = (1n << 64n) - 1n;

/** A length in a unit (`8.5in`, `210mm`, `3/8in`, `12pt + 2mm`) as exact inches; a reason when
 * it is not one: a negative total, a term without a unit, or past the native range. */
export function parseLength(text: string): ExactInches | string {
    const terms = text
        .trim()
        .replace(/\s+/g, '')
        .split(/(?=[+-])/);
    let n = 0n,
        d = 1n;
    for (const term of terms) {
        const m = /^([+-]?)(\d{1,20})(?:\.(\d{1,12})|\/(\d{1,20}))?([a-z]*)$/.exec(term);
        if (!m) return say('edits.not-a-length', { typed: text.trim() });
        const unit = Object.hasOwn(UNITS, m[5]!) ? UNITS[m[5]!] : undefined;
        // Zero alone needs no unit.
        if (!unit && (m[5] || !/^[+-]?0+(?:\.0+)?$/.test(term))) return say('edits.length-unit');
        const [per, of] = unit ?? [1n, 1n];
        const scale = m[3] ? 10n ** BigInt(m[3].length) : m[4] ? BigInt(m[4]) : 1n;
        if (!scale) return say('edits.fraction');
        const value = BigInt(m[2]! + (m[3] ?? ''));
        const tn = (m[1] === '-' ? -1n : 1n) * value * per,
            td = scale * of;
        n = n * td + tn * d;
        d *= td;
        const g = gcd(n, d) || 1n;
        n /= g;
        d /= g;
    }
    if (n < 0n) return say('edits.length-negative');
    if (n > LIMIT || d > LIMIT) return say('edits.too-large');
    return { numerator: String(n), denominator: String(d) };
}

/** The unit a length was typed in: its first term's (`12pt + 2mm` is in points); none for a
 * bare zero. */
export function typedUnit(text: string): LengthUnit | undefined {
    const unit = /^[+-]?[\d./]+([a-z]+)/.exec(text.trim().replace(/\s+/g, ''))?.[1];
    return unit && Object.hasOwn(UNITS, unit) ? (unit as LengthUnit) : undefined;
}

/** The decimal digits of n/d when they end within `places`, else null. */
function decimalText(n: bigint, d: bigint, places: number) {
    for (let p = 0, scale = 1n; p <= places; ++p, scale *= 10n) {
        if ((n * scale) % d) continue;
        const whole = (n * scale) / d;
        if (!p) return String(whole);
        const digits = String(whole).padStart(p + 1, '0');
        return `${digits.slice(0, -p)}.${digits.slice(-p)}`;
    }
    return null;
}

/** An exact length spelled in the first of in, mm, pt that writes it with few decimals, else as
 * a fraction of an inch: what parseLength reads back to the same value. */
export function lengthText(q: ExactInches): string {
    const n = BigInt(q.numerator),
        d = BigInt(q.denominator);
    for (const [unit, places] of [
        ['in', 4],
        ['mm', 3],
        ['pt', 3],
    ] as const) {
        const [per, of] = UNITS[unit]!;
        const text = decimalText(n * of, d * per, places);
        if (text !== null) return `${text}${unit}`;
    }
    return `${fraction(q)}in`;
}
