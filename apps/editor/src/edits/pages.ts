// Pages as Properties names and writes them: a page producer's display name, the named paper a
// size is, and exact lengths spelled in a unit (LANGUAGE §5, §7). Pure: no DOM, no session.
import { FRAME_FIELDS, PAPERS } from '../../host/protocol_constants.mjs';
import { refusal, say } from '../messages/say';
import type {
    ExactInches,
    LengthUnit,
    PublishingChange,
    PublishingState,
    SignedInches,
} from '../protocol';

/** The name after “Text flow”, or the number of a flow written without a name. */
export const flowName = (id: string) => /^@paginate([1-9][0-9]*)$/.exec(id)?.[1] ?? id;

/** A page producer's name for display. Number an unnamed flow or page in its own order. */
export function producerName(graph: PublishingState, id: string) {
    const flow = flowName(id);
    if (flow !== id) return `Text flow ${flow}`;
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

/** A length in a unit (`8.5in`, `210mm`, `3/8in`, `10pt / 3`, `12pt + 2mm`) as exact inches; a
 * reason when it is not one: a negative total, a term without a unit, or past the native range. */
export function parseLength(text: string): ExactInches | string {
    return readLength(text, false);
}

/** `text` as parseLength reads it, below zero too. */
export function parseSignedLength(text: string): SignedInches | string {
    const q = readLength(text, true);
    if (typeof q === 'string') return q;
    const negative = q.numerator.startsWith('-');
    return { ...q, numerator: q.numerator.replace('-', ''), negative };
}

function readLength(text: string, signed: boolean): ExactInches | string {
    const terms = text
        .trim()
        .replace(/\s+/g, '')
        .split(/(?=[+-])/);
    let n = 0n,
        d = 1n;
    for (const term of terms) {
        const m = /^([+-]?)(\d{1,20})(?:\.(\d{1,12})|\/(\d{1,20}))?([a-z]*)(?:\/(\d{1,20}))?$/.exec(
            term,
        );
        if (!m) return say('edits.not-a-length', { typed: text.trim() });
        const unit = Object.hasOwn(UNITS, m[5]!) ? UNITS[m[5]!] : undefined;
        // Zero alone needs no unit.
        if (!unit && (m[5] || !/^[+-]?0+(?:\.0+)?$/.test(term))) return say('edits.length-unit');
        const [per, of] = unit ?? [1n, 1n];
        const scale = 10n ** BigInt(m[3]?.length ?? 0) * BigInt(m[4] ?? 1) * BigInt(m[6] ?? 1);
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

/** The unit a bare number typed for a length is in: that of the first of `shown` written in one (the
 * length itself, the one in force, those beside it), else points. */
export const bareUnit = (...shown: readonly string[]): LengthUnit =>
    shown.map(typedUnit).find((unit) => unit) ?? 'pt';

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

/** `scale` times an exact number, as a decimal of at most four places, else as the fraction it is;
 * '' for none. */
export function numberText(q: Signed | null | undefined, scale = 1n) {
    if (!q) return '';
    const n = BigInt(q.numerator) * scale,
        d = BigInt(q.denominator);
    const divisor = gcd(n, d) || 1n;
    const text = decimalText(n, d, 4) ?? `${n / divisor}/${d / divisor}`;
    return `${q.negative ? '-' : ''}${text}`;
}

/** The units lengths are shown in, and the most decimals in each. */
const SHOWN = [
    ['in', 4],
    ['mm', 3],
    ['pt', 3],
] as const;
type Signed = ExactInches & { negative?: boolean };

/** `q` in each of those units, null where it takes more decimals. */
const spellings = (q: Signed) =>
    SHOWN.map(([unit, places]) => {
        const [per, of] = UNITS[unit]!;
        const n = BigInt(q.numerator) * of,
            d = BigInt(q.denominator) * per;
        const text = decimalText(n, d, places);
        return text === null ? null : `${q.negative ? '-' : ''}${text}${unit}`;
    });

/** Exact lengths shown together, one object's: in the one unit that writes the most of them with few
 * decimals, the first of inches, millimetres and points that does. One it does not write so is in
 * the first that does, else a fraction of an inch: each reads back to the same value
 * (parseLength). None is ''. Only the first `deciding` of them choose the unit. */
export function lengthTexts(
    lengths: readonly (Signed | null | undefined)[],
    deciding = lengths.length,
): string[] {
    const each = lengths.map((q) => (q ? spellings(q) : []));
    const chosen = each.slice(0, deciding);
    const written = SHOWN.map((_, unit) => chosen.filter((texts) => texts[unit]).length);
    const best = written.indexOf(Math.max(...written));
    return lengths.map((q, i) => {
        if (!q) return '';
        const text = each[i]![best] ?? each[i]!.find((spelled) => spelled !== null);
        return text ?? `${q.negative ? '-' : ''}${fraction(q)}in`;
    });
}

/** The decimals a length nobody wrote is shown with, in each unit: finer than anyone places by. */
const MEASURED: Record<LengthUnit, number> = { in: 3, mm: 2, cm: 3, pt: 1, pc: 2 };
/** A length worked out from where other objects stand, as it measures in `unit`. */
export function measuredText(q: Signed, unit: LengthUnit) {
    const [per, of] = UNITS[unit]!;
    const size = (Number(q.numerator) * Number(of)) / (Number(q.denominator) * Number(per));
    return `${Number(((q.negative ? -1 : 1) * size).toFixed(MEASURED[unit]))}${unit}`;
}

/** An object's lengths as its fields show them, a frame's in the order of FRAME_FIELDS. Its gutter,
 * 4mm where none is written, has no say in the unit. */
export const objectTexts = (lengths: readonly (Signed | null | undefined)[]) =>
    lengthTexts(lengths, FRAME_FIELDS.indexOf('gutter'));

/** A frame's as its fields show them: a size its text gives as it measures, in the unit of the
 * lengths written, or its page's. */
export function frameTexts(
    frame: PublishingState['frames'][number],
    page: PublishingState['pages'][number] | undefined,
) {
    const given = frame.lengths.map((_, i) => (i === 2 ? frame.wide : i === 3 && !!frame.grow));
    const texts = objectTexts(frame.lengths.map((q, i) => (given[i] ? null : q)));
    const written = texts.filter((_, i) => frame.lengths[i]?.numerator !== '0');
    const unit = bareUnit(...written, ...lengthTexts([page?.width, page?.height]));
    return texts.map((text, i) => (given[i] ? measuredText(frame.lengths[i]!, unit) : text));
}

/** What made page `index`: its paginate's id (a page written in its text too), or its own. */
export function producerOf(graph: PublishingState, index: number) {
    const page = graph.pages[index]!;
    const flow = page.flow ?? page.written;
    return flow == null ? page.id : graph.flows[flow].id;
}

/** Only a page declaration has a page of its own to remove. A text flow's page belongs
 * to its text, and a blank before a spread belongs to the spread. */
export function canDeletePage(page: PublishingState['pages'][number]) {
    return page.flow === null && page.opening !== 'blank';
}

// Page order moves declaration units: a page as it stands, a text flow with all its
// generated pages and the pages written in its text.
export function pageUnits(state: PublishingState) {
    const units: { id: string; label: string }[] = [];
    for (const [index, page] of state.pages.entries()) {
        // The blank page before a root spread is no unit: it follows the spread.
        if (page.opening === 'blank' && page.flow === null) continue;
        const id = producerOf(state, index);
        if (units.at(-1)?.id === id) continue;
        units.push({
            id,
            label:
                id === page.id
                    ? `Page ${index + 1}`
                    : `Text flow ${flowName(id)} (from page ${index + 1})`,
        });
    }
    return units;
}

/** Move a page's owner past its neighbour. The new index identifies it even when its name
 * was an ordinal assigned by the previous reading. */
export function movePageOrder(
    graph: PublishingState,
    page: string,
    direction: 'earlier' | 'later',
) {
    if (graph.flows.some((flow) => !flow.occurrences))
        throw refusal('publishing.page-move-empty-paginate');
    const index = graph.pages.findIndex((p) => p.id === page);
    if (index < 0) throw refusal('publishing.page-gone');
    const order = pageUnits(graph).map((unit) => unit.id);
    const at = order.indexOf(producerOf(graph, index)),
        next = at + (direction === 'earlier' ? -1 : 1);
    if (at < 0 || next < 0 || next >= order.length) throw refusal('publishing.page-no-neighbour');
    [order[at], order[next]] = [order[next], order[at]];
    return { order, next };
}

/** The first page of the moved declaration in a fresh reading. */
export function movedPage(graph: PublishingState, index: number) {
    const unit = pageUnits(graph)[index];
    return unit && graph.pages.find((_, at) => producerOf(graph, at) === unit.id);
}

/** Delete the named page from the current reading or say why it cannot be removed. */
export function pageDeletion(now: PublishingState, target: string): PublishingChange {
    const page = now.pages.find((p) => p.id === target);
    if (!page) throw refusal('publishing.page-gone');
    if (!canDeletePage(page)) throw refusal('publishing.page-delete-made');
    return { kind: 'page-tree', action: 'page-delete', ids: [], target };
}
