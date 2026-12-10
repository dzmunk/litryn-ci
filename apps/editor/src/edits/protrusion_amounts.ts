// A `protrusion-amounts` list (LANGUAGE §6, TEXT_COMPOSITION "Optical margin alignment") as
// Properties and Edit Style show and write it: entries of characters and the Ratios they hang at
// a line's left and right edges, from 0% to 100% to 0.1%, one side or both. A field holds the
// list as Source writes it; a list written otherwise (a shared value, a computation) is read
// nowhere but Source. What a field commits is checked here and spelled again natively.
import { say } from '../messages/say';
import type { AmountEntry, PublishingChange } from '../protocol';

const ESCAPES: Record<string, string> = { '"': '"', '\\': '\\', n: '\n', t: '\t' };

/** A Ratio from 0% to 100% to 0.1%, as typed with or without its `%`: '50%', '50.5%', or null. */
export function amountRatio(typed: string): string | null {
    const m = /^(\d{1,3})(?:\.(\d))?%?$/.exec(typed.trim());
    if (!m) return null;
    const tenths = Number(m[1]) * 10 + Number(m[2] ?? '0');
    return tenths > 1000
        ? null
        : `${Math.floor(tenths / 10)}${tenths % 10 ? `.${tenths % 10}` : ''}%`;
}

/** Reads Source's tokens of a list in order: spaces and `--` comments between them skipped. */
class Scanner {
    at = 0;
    constructor(readonly text: string) {}
    space() {
        const { text } = this;
        for (;;) {
            while (this.at < text.length && /\s/.test(text[this.at]!)) this.at++;
            if (!text.startsWith('--', this.at)) return;
            while (this.at < text.length && text[this.at] !== '\n' && text[this.at] !== '\r')
                this.at++;
        }
    }
    take(c: string) {
        this.space();
        if (this.text[this.at] !== c) return false;
        this.at++;
        return true;
    }
    name() {
        this.space();
        const name = /^[a-z]+/.exec(this.text.slice(this.at))?.[0] ?? '';
        this.at += name.length;
        return name;
    }
    /** A String: its escapes `\"`, `\\`, `\n`, `\t` and `\u{…}` read. */
    string(): string | null {
        if (!this.take('"')) return null;
        const { text } = this;
        let out = '';
        while (this.at < text.length && text[this.at] !== '"') {
            if (text[this.at] !== '\\') {
                out += text[this.at++];
                continue;
            }
            const next = text[this.at + 1] ?? '';
            const hex = /^u\{([0-9A-Fa-f]{1,6})\}/.exec(text.slice(this.at + 1));
            const point = hex ? parseInt(hex[1]!, 16) : -1;
            if (hex && point <= 0x10ffff && (point < 0xd800 || point > 0xdfff)) {
                out += String.fromCodePoint(point);
                this.at += 1 + hex[0].length;
            } else if (Object.hasOwn(ESCAPES, next)) {
                out += ESCAPES[next];
                this.at += 2;
            } else return null;
        }
        return this.take('"') ? out : null;
    }
    ratio(): string | null {
        this.space();
        const m = /^\d{1,3}(?:\.\d+)?%/.exec(this.text.slice(this.at));
        if (!m) return null;
        this.at += m[0].length;
        return amountRatio(m[0]);
    }
}

/** One entry, `(characters: "…", left: …, right: …)`, its fields in any order, or null. */
function readEntry(s: Scanner): AmountEntry | null {
    if (!s.take('(')) return null;
    const entry: { characters?: string; left?: string; right?: string } = {};
    while (!s.take(')')) {
        if (Object.keys(entry).length && !s.take(',')) return null;
        if (s.take(')')) break;
        const name = s.name();
        if (!s.take(':') || Object.hasOwn(entry, name)) return null;
        const value =
            name === 'characters'
                ? s.string()
                : name === 'left' || name === 'right'
                  ? s.ratio()
                  : null;
        if (value === null) return null;
        entry[name as 'characters'] = value;
    }
    return entry.characters && (entry.left !== undefined || entry.right !== undefined)
        ? (entry as AmountEntry)
        : null;
}

/** The entries of a list as Source writes it, `[(characters: ".,", right: 70%), …]` or one entry
 * alone without brackets, or null for any other spelling. */
export function readAmounts(text: string): AmountEntry[] | null {
    const s = new Scanner(text);
    const entries: AmountEntry[] = [];
    if (!s.take('[')) {
        const entry = readEntry(s);
        s.space();
        return entry && s.at === text.length ? [entry] : null;
    }
    while (!s.take(']')) {
        if (entries.length && !s.take(',')) return null;
        if (s.take(']')) break;
        const entry = readEntry(s);
        if (!entry) return null;
        entries.push(entry);
    }
    s.space();
    return s.at === text.length ? entries : null;
}

/** A string as Source writes it: `"` and `\` escaped, a control character as `\u{…}`. */
const quoted = (text: string) =>
    `"${[...text]
        .map((c) =>
            c === '"' || c === '\\'
                ? `\\${c}`
                : c < ' ' || c === '\x7f'
                  ? `\\u{${c.codePointAt(0)!.toString(16)}}`
                  : c,
        )
        .join('')}"`;

/** The entries as Source writes them: one alone, several in brackets, none `[]`. */
export const spellAmounts = (entries: readonly AmountEntry[]) => {
    const spelled = entries
        .map(
            (e) =>
                `(characters: ${quoted(e.characters)}${e.left === undefined ? '' : `, left: ${e.left}`}${
                    e.right === undefined ? '' : `, right: ${e.right}`
                })`,
        )
        .join(', ');
    return entries.length === 1 ? spelled : `[${spelled}]`;
};

/** The entries a field's committed list writes, or why it writes none. */
export function amountsValue(typed: string): readonly AmountEntry[] | string {
    const entries = readAmounts(typed.trim() || '[]');
    return entries ?? say('edits.protrusion-amounts');
}

/** What a paragraph's committed list writes on the paragraph at a target: its entries among its
 * own options, spelled natively, or the empty list `[]`; or why it writes nothing. */
export function paragraphAmounts(typed: string): ((target: string[]) => PublishingChange) | string {
    const entries = amountsValue(typed);
    if (typeof entries === 'string') return entries;
    return (target) =>
        entries.length
            ? { kind: 'paragraph-fields', target, action: 'set', amounts: entries }
            : {
                  kind: 'paragraph-composition',
                  target,
                  field: 'protrusion-amounts',
                  inherit: false,
                  value: 0,
              };
}
