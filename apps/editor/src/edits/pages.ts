// Pages as Properties names and writes them: a page producer's display name, the named paper a
// size is, and exact lengths spelled in a unit (LANGUAGE §5, §7). Pure: no DOM, no session.
import { PAPERS } from '../../host/protocol_constants.mjs';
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

const fraction = (q: ExactInches) =>
    `${q.numerator}${q.denominator === '1' ? '' : '/' + q.denominator}`;

/** The named paper (numbered from 1, as the engine's PAPERS) whose exact size this is; 0 for
 * none. */
export function paperIndex(width: ExactInches, height: ExactInches) {
    return PAPERS.findIndex(([, w, h]) => fraction(width) === w && fraction(height) === h) + 1;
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
    return readLength(text, false);
}

function readLength(text: string, signed: boolean): ExactInches | string {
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
    if (!signed && n < 0n) return say('edits.length-negative');
    if (n < -LIMIT || n > LIMIT || d > LIMIT) return say('edits.too-large');
    return { numerator: String(n), denominator: String(d) };
}

/** The step a drag is written in, by unit, and its decimals (PUBLISHING "Lengths written"). */
const DRAGGED: Record<LengthUnit, readonly [step: number, places: number]> = {
    in: [0.01, 2],
    mm: [0.5, 1],
    cm: [0.05, 2],
    pt: [1, 0],
    pc: [0.1, 1],
};

/** Preview only: `written` as a drag that moves it by `inches` leaves it, on a step of its unit, or
 * of `unit` where it writes none. An expression we cannot read stays. A free position may be
 * negative and defaults to zero. */
export function draggedLength(
    written: string | undefined,
    inches: number,
    unit: LengthUnit = 'pt',
) {
    const q = readLength(written ?? '0', true);
    const own = typedUnit(written ?? '') ?? unit;
    const [step, places] = DRAGGED[own];
    const [per, of] = UNITS[own]!;
    const size = (step * Number(per)) / Number(of);
    if (typeof q === 'string' || Math.abs(inches) < size / 2) return written ?? '';
    const moved = (Number(q.numerator) / Number(q.denominator) + inches) / size;
    return `${Number((Math.round(moved) * step).toFixed(places))}${own}`;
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

// Display numbers follow resolved page order. Generated pages also name their
// flow occurrence (`@flow/N`), which is their identity.
function pageLabel(state: PublishingState, index: number) {
    const page = state.pages[index];
    return page.flow === null
        ? `Page ${index + 1}`
        : `Page ${index + 1} · ${producerName(state, state.flows[page.flow].id)} · ${page.occurrence}`;
}
// Page order moves declaration units: declared pages and declared flows, a
// flow with all its generated pages and the pages written in its text.
export function pageUnits(state: PublishingState) {
    const units: { id: string; label: string }[] = [];
    for (const [index, page] of state.pages.entries()) {
        // The blank page before a root spread is no unit: it follows the spread.
        if (page.opening === 'blank' && page.flow === null) continue;
        const owner = page.flow ?? page.written;
        const flow = owner == null ? null : state.flows[owner];
        const id = flow ? flow.id : page.id;
        if (units.at(-1)?.id === id) continue;
        units.push({
            id,
            label: flow
                ? `${/^@/.test(id) ? producerName(state, id) : `Paginate ${id}`} (from page ${index + 1})`
                : pageLabel(state, index),
        });
    }
    return units;
}
export function pageUnit(state: PublishingState, id: string) {
    const page = state.pages.find((page) => page.id === id);
    const owner = page ? (page.flow ?? page.written) : null;
    return owner == null ? id : state.flows[owner].id;
}
