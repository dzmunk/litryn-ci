// What a person types into a number field, turned into what Litryn writes: arithmetic is done
// exactly in decimals when the answer is one exact decimal, and otherwise left for the engine
// to evaluate as written (`92mm + 3pt`, `10pt / 3`). A bare number among terms with a unit takes
// the field's unit (`12pt+2` is `14pt`), and bare numbers alone stay bare (`12+2` is `14`);
// `*1.5` and `/2` scale the field's current value; one term is kept as typed (`1in` in a
// millimetre field is written `1in`).
import { parseQuantity } from './quantity';

/** An exact decimal: `n / 10^s`. */
type Decimal = { n: bigint; s: number };
type Term = { value: Decimal; unit: string };

const NUMBER = /^(\d+(?:\.\d+)?|\.\d+)$/;
const TERM = /^([+-]?)\s*(\d+(?:\.\d+)?|\.\d+)([a-z%]*)$/;

function decimal(digits: string, negative = false): Decimal {
    const [whole, fraction = ''] = digits.split('.');
    const n = BigInt(`${whole || '0'}${fraction}`);
    return { n: negative ? -n : n, s: fraction.length };
}

const scaled = (d: Decimal, s: number) => d.n * 10n ** BigInt(s - d.s);

function add(a: Decimal, b: Decimal): Decimal {
    const s = Math.max(a.s, b.s);
    return { n: scaled(a, s) + scaled(b, s), s };
}

const multiply = (a: Decimal, b: Decimal): Decimal => ({ n: a.n * b.n, s: a.s + b.s });

/** a / b as an exact decimal, or null when the quotient does not terminate (or b is zero). */
function divide(a: Decimal, b: Decimal): Decimal | null {
    if (b.n === 0n) return null;
    // a / b = (a.n * 10^b.s) / (b.n * 10^a.s): reduce, then the denominator may hold only 2s and 5s.
    let num = a.n * 10n ** BigInt(b.s);
    let den = b.n * 10n ** BigInt(a.s);
    if (den < 0n) [num, den] = [-num, -den];
    const g = gcd(num < 0n ? -num : num, den);
    num /= g;
    den /= g;
    let twos = 0,
        fives = 0;
    while (den % 2n === 0n) [den, twos] = [den / 2n, twos + 1];
    while (den % 5n === 0n) [den, fives] = [den / 5n, fives + 1];
    if (den !== 1n) return null;
    const s = Math.max(twos, fives);
    return { n: num * 2n ** BigInt(s - twos) * 5n ** BigInt(s - fives), s };
}

function gcd(a: bigint, b: bigint): bigint {
    while (b) [a, b] = [b, a % b];
    return a || 1n;
}

/** The shortest spelling: no trailing zeros after the point, no point without digits. */
function spell(d: Decimal): string {
    let { n, s } = d;
    while (s > 0 && n % 10n === 0n) [n, s] = [n / 10n, s - 1];
    const negative = n < 0n;
    const digits = (negative ? -n : n).toString().padStart(s + 1, '0');
    const text = s ? `${digits.slice(0, -s)}.${digits.slice(-s)}` : digits;
    return negative ? `-${text}` : text;
}

/** The terms of a spelling parseQuantity accepted, or null. */
function terms(spelled: string): Term[] | null {
    const out: Term[] = [];
    for (const part of spelled.replace(/ ([+-]) /g, ' $1').split(' ')) {
        const m = TERM.exec(part);
        if (!m) return null;
        out.push({ value: decimal(m[2], m[1] === '-'), unit: m[3] });
    }
    return out;
}

function joined(list: Term[]): string {
    return list
        .map((t, k) => {
            const text = `${spell(t.value)}${t.unit}`;
            if (k === 0) return text;
            return text.startsWith('-') ? `- ${text.slice(1)}` : `+ ${text}`;
        })
        .join(' ');
}

/** A sum of terms: bare numbers take the unit, and terms of one unit fold into one exact term. */
function sum(list: Term[], unit: string | undefined): string {
    // Bare numbers alone stay bare: a field shown in a unit may hold a bare number in it.
    const typed = list.find((t) => t.unit)?.unit;
    const given = typed ? (unit ?? typed) : '';
    const filled = list.map((t) => ({ ...t, unit: t.unit || given }));
    const units = new Set(filled.map((t) => t.unit));
    if (units.size > 1) return joined(filled);
    const total = filled.reduce((acc, t) => add(acc, t.value), { n: 0n, s: 0 } as Decimal);
    return `${spell(total)}${filled[0].unit}`;
}

/** `*k` or `/k` applied to the current value; a quotient that does not terminate is written as a
 * division for the engine to evaluate exactly. */
function scale(op: string, factor: string, current: string, units: readonly string[]) {
    const now = parseQuantity(current || '', units);
    const list = now === null ? null : terms(now);
    if (!list || list.length !== 1) return null;
    const [{ value, unit }] = list;
    const k = decimal(factor);
    if (op === '*') return `${spell(multiply(value, k))}${unit}`;
    const q = divide(value, k);
    if (q) return `${spell(q)}${unit}`;
    return k.n === 0n ? null : `${spell(value)}${unit} / ${factor}`;
}

/**
 * What the field writes for `text`, or null when it is not a quantity the field takes.
 * `current` is the field's committed value (the base of `*` and `/`), `units` the units an entry
 * may name and `unit` the field's own.
 */
export function evaluateEntry(
    text: string,
    current: string,
    units: readonly string[],
    unit?: string,
): string | null {
    const entry = text.trim().replace(/×/g, '*').replace(/÷/g, '/');
    const scaling = /^([*/])\s*(\S+)$/.exec(entry);
    if (scaling)
        return NUMBER.test(scaling[2]) ? scale(scaling[1], scaling[2], current, units) : null;
    const spelled = parseQuantity(entry, units);
    if (spelled === null) return null;
    // One term is kept as typed; a sum is worked out.
    const list = terms(spelled);
    return list && list.length > 1 ? sum(list, unit) : spelled;
}
