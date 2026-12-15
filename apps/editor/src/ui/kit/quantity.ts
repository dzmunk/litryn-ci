// A length or number as Litryn writes it: terms joined by + and -, each a decimal with an optional
// unit (`92mm + 3pt`, `-1.5`, `12pt`). The kit checks the spelling and keeps it exactly; the
// engine evaluates it. Stepping changes the last term in exact decimal arithmetic.

const TERM = /^([+-]?)(\d+(?:\.\d+)?|\.\d+)([a-z%]*)$/;

/** The spelling normalised (one space around each operator), or null when it is not one. */
export function parseQuantity(text: string, units: readonly string[]): string | null {
    const spelled = text.trim().replace(/\s+/g, ' ');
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

/** The spelling with its last term moved by `delta` (in that term's unit). */
export function stepQuantity(spelled: string, delta: number): string {
    const m = /([+-]?)\s*(\d+(?:\.\d+)?|\.\d+)([a-z%]*)$/.exec(spelled);
    if (!m) return spelled;
    const places = (text: string) => (text.split('.')[1] ?? '').length;
    // A step of tenths (3 × 0.1 is 0.30000000000000004) counts at most six places.
    const step = Number(Math.abs(delta).toFixed(6));
    const decimals = Math.max(places(m[2]), places(String(step)));
    const scale = 10 ** decimals;
    const signed = (m[1] === '-' ? -1 : 1) * Math.round(Number(m[2]) * scale);
    const next = signed + Math.round(delta * scale);
    const head = spelled.slice(0, m.index);
    const digits = (Math.abs(next) / scale).toFixed(decimals);
    if (!head.trim()) return `${next < 0 ? '-' : ''}${digits}${m[3]}`;
    return `${head}${next < 0 ? '-' : '+'} ${digits}${m[3]}`;
}
