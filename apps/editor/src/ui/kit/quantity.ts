// A length or number as Litryn writes it: terms joined by + and -, each a decimal with an optional
// unit (`92mm + 3pt`, `-1.5`, `12pt`). The kit checks the spelling and keeps it exactly; the
// engine evaluates it. Stepping changes the last term in exact decimal arithmetic.

const TERM = /^([+-]?)(\d+(?:\.\d+)?|\.\d+)([a-z%]*)$/;

/** A number as typed, a decimal comma as the point it stands for: `10,5` is `10.5`. */
export const pointed = (typed: string) => typed.replace(/,(?=\d)/g, '.');

/** The spelling normalised (one space around each operator), or null when it is not one. */
export function parseQuantity(text: string, units: readonly string[]): string | null {
    const spelled = pointed(text).trim().replace(/\s+/g, ' ');
    if (!spelled) return null;
    const terms = spelled
        .replace(/\s*([+-])\s*/g, ' $1')
        .trim()
        .split(' ');
    for (const [k, term] of terms.entries()) {
        const m = TERM.exec(term);
        if (!m || (k > 0 && !m[1])) return null;
        if (m[3] && !units.includes(m[3])) return null;
    }
    return terms.map((t, k) => (k ? `${t[0]} ${t.slice(1)}` : t)).join(' ');
}

/** An exact decimal: `n / 10^s`. */
export type Decimal = { n: bigint; s: number };

export function decimal(digits: string, negative = false): Decimal {
    const [whole, fraction = ''] = digits.split('.');
    const n = BigInt(`${whole || '0'}${fraction}`);
    return { n: negative ? -n : n, s: fraction.length };
}

const scaled = (d: Decimal, s: number) => d.n * 10n ** BigInt(s - d.s);

export function add(a: Decimal, b: Decimal): Decimal {
    const s = Math.max(a.s, b.s);
    return { n: scaled(a, s) + scaled(b, s), s };
}

/** Typed arithmetic uses the shortest spelling. A step keeps the places the field shows. */
export function spell(d: Decimal, keepPlaces = false): string {
    let { n, s } = d;
    while (!keepPlaces && s > 0 && n % 10n === 0n) [n, s] = [n / 10n, s - 1];
    const negative = n < 0n;
    const digits = (negative ? -n : n).toString().padStart(s + 1, '0');
    const text = s ? `${digits.slice(0, -s)}.${digits.slice(-s)}` : digits;
    return negative ? `-${text}` : text;
}

/** The spelling with its last term moved by `delta` (in that term's unit). */
export function stepQuantity(spelled: string, delta: number): string {
    const m = /([+-]?)\s*(\d+(?:\.\d+)?|\.\d+)([a-z%]*)$/.exec(spelled);
    if (!m) return spelled;
    if (!Number.isSafeInteger(Math.trunc(delta))) return spelled;
    // A drag may give 3 × 0.1 as 0.30000000000000004. Round only the control's
    // step to six places. The written value stays exact throughout.
    const step = Math.abs(delta)
        .toFixed(6)
        .replace(/\.?0+$/, '');
    const next = add(decimal(m[2], m[1] === '-'), decimal(step, delta < 0));
    const head = spelled.slice(0, m.index);
    const digits = spell({ n: next.n < 0n ? -next.n : next.n, s: next.s }, true);
    if (!head.trim()) return `${next.n < 0n ? '-' : ''}${digits}${m[3]}`;
    return `${head}${next.n < 0n ? '-' : '+'} ${digits}${m[3]}`;
}
