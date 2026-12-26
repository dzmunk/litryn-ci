// The source read as the language reads it (FRONTEND "Grammar"), for the edits made on its text:
// the commands round a place, each with its options and its body, and the pieces a body's text
// is made of. In text a quotation mark, a parenthesis and `[[` are characters like any other;
// only a command's own options and body are stepped over whole.
import { commandsOfParts } from './parts_names.ts';

/** A command as it is written. */
export interface Written {
    name: string;
    /** From its backslash to the end of its body, or of its options or its name without one. */
    from: number;
    to: number;
    /** Its options' parentheses, or -1 without them. */
    open: number;
    close: number;
    /** Its body between its braces or its literal group's brackets, or -1 without one. */
    bodyFrom: number;
    bodyTo: number;
    /** Its body is a literal group (`[[…]]`), its bytes exact text. */
    group: boolean;
}

/** An option (`name: value`, or its subject without the name) or a list's item, as written. */
export interface Entry {
    name: string;
    from: number;
    to: number;
    /** Where its value starts; it ends where the entry does. */
    value: number;
}

const NAME = /\\([A-Za-z](?:[A-Za-z0-9]|-(?=[A-Za-z0-9])|\.(?=[A-Za-z]))*)/y;
const OPTION = /[A-Za-z][A-Za-z0-9-]*/y;
const LITERAL = /\[(=*)\[/y;
const BRACE = /[ \t]*(?:\r\n|\r|\n)?[ \t]*\{/y;
const BLANK_LINE = /(?:\r\n|\r(?!\n)|\n)[ \t]*(?=[\r\n]|$)/y;
const PLAIN = /[^\\{}|\-\r\n]+/y;
const LUA =
    /--\[(=*)\[[^]*?\]\1\]|--[^\r\n]*|\[(=*)\[[^]*?\]\2\]|"(?:\\[^]|[^"\\\r\n])*"|'(?:\\[^]|[^'\\\r\n])*'|[^{}"'[-]+|[^]/y;

/** Bodies whose braces only nest, that hold Lua, that hold parts and no text (a `--` anywhere on a
 * line opens a comment), and that hold text of one paragraph, which a blank line ends unclosed. */
const EXACT = new Set(['verb', 'verbatim', 'equation']);
const SCRIPT = new Set(['lua', 'command']);
const CODE = new Set(commandsOfParts);
const INLINE = new Set(
    'strong emph strike underline color format nobreak link heading caption'.split(' '),
);

/** The end of `pattern` found at `at`, or -1. */
function matched(pattern: RegExp, source: string, at: number) {
    pattern.lastIndex = at;
    return pattern.test(source) ? pattern.lastIndex : -1;
}

/** Past the line's end at `at` where a blank line follows it, or -1. */
export const blankLine = (source: string, at: number) => matched(BLANK_LINE, source, at);

function lineEnd(source: string, at: number) {
    while (at < source.length && source[at] !== '\n' && source[at] !== '\r') ++at;
    return at;
}

/** Whether a comment opens at `at`: anywhere in code, in text only as its line's first
 * characters with a space or the line's end after them. */
export function commentAt(source: string, at: number, code: boolean) {
    if (source[at] !== '-' || source[at + 1] !== '-') return false;
    if (code) return true;
    if (!/^[ \t\r\n]?$/.test(source.charAt(at + 2))) return false;
    while (at > 0 && (source[at - 1] === ' ' || source[at - 1] === '\t')) --at;
    return at === 0 || source[at - 1] === '\n' || source[at - 1] === '\r';
}

/** Past the spaces, line ends and comments at `at` among options. */
function trivia(source: string, at: number) {
    for (;;) {
        while (at < source.length && /\s/.test(source[at]!)) ++at;
        if (!commentAt(source, at, true)) return at;
        at = lineEnd(source, at);
    }
}

/** The literal group opened at `at`: its text, and the end of its closing brackets. */
function literalAt(source: string, at: number) {
    const from = matched(LITERAL, source, at);
    if (from < 0) return null;
    const closer = source.slice(at, from).replaceAll('[', ']');
    const end = source.indexOf(closer, from);
    return end < 0
        ? { from, to: source.length, end: source.length }
        : { from, to: end, end: end + closer.length };
}

/** Past the piece of a value at `at`: a string, a literal group, a call, a list or a group whole,
 * else one character. */
function pastValue(source: string, at: number): number {
    const c = source[at]!;
    if (c === '"') {
        for (let i = at + 1; i < source.length; ++i)
            if (source[i] === '\\') ++i;
            else if (source[i] === '"') return i + 1;
        return source.length;
    }
    if (c === '\\') return commandAt(source, at)?.to ?? at + 1;
    if (c === '{') return past(source, at);
    if (c !== '(' && c !== '[') return at + 1;
    const literal = literalAt(source, at);
    if (literal) return literal.end;
    const close = groupClose(source, at);
    return close < 0 ? source.length : close + 1;
}

/** Where the options or the list opened at `open` close, or -1. */
function groupClose(source: string, open: number) {
    const closer = source[open] === '(' ? ')' : ']';
    for (let i = trivia(source, open + 1); i < source.length; ) {
        if (source[i] === closer) return i;
        i = trivia(source, pastValue(source, i));
    }
    return -1;
}

/** What stands between the commas of the options or the list `open`–`close`. */
export function entries(source: string, open: number, close: number): Entry[] {
    const found: Entry[] = [];
    if (open < 0) return found;
    for (let at = trivia(source, open + 1); at < close; at = trivia(source, at + 1)) {
        const from = at;
        let to = from;
        while (at < close && source[at] !== ',') at = trivia(source, (to = pastValue(source, at)));
        const named = matched(OPTION, source, from);
        const colon = named < 0 ? -1 : trivia(source, named);
        const name = source[colon] === ':' ? source.slice(from, named) : '';
        if (to > from)
            found.push({ name, from, to, value: name ? trivia(source, colon + 1) : from });
    }
    return found;
}

/** Where the body of `name` opened by the brace at `open` ends: its text's end, and past its
 * closing brace where it has one. */
function bodyEnd(source: string, open: number, name: string) {
    let depth = 0;
    const script = SCRIPT.has(name);
    if (script || EXACT.has(name)) {
        for (let i = open; i < source.length; i = script ? matched(LUA, source, i) : i + 1)
            if (source[i] === '{') ++depth;
            else if (source[i] === '}' && !--depth) return { to: i, end: i + 1 };
        return { to: source.length, end: source.length };
    }
    for (let i = open + 1; i < source.length; i = past(source, i, CODE.has(name))) {
        if (source[i] === '}') return { to: i, end: i + 1 };
        if (INLINE.has(name) && blankLine(source, i) >= 0) return { to: i, end: i };
    }
    return { to: source.length, end: source.length };
}

/** The body attached at `at`, after a command's name or options: a literal group touching them, or
 * braces after spaces and at most one line's end. */
function bodyAt(source: string, at: number, name: string) {
    const literal = literalAt(source, at);
    if (literal) return { ...literal, group: true };
    const from = matched(BRACE, source, at);
    return from < 0 ? null : { from, ...bodyEnd(source, from - 1, name), group: false };
}

/** The command whose backslash is at `at`, or null: an escape, or no backslash. */
export function commandAt(source: string, at: number): Written | null {
    const named = matched(NAME, source, at);
    if (named < 0) return null;
    const name = source.slice(at + 1, named);
    const open = source[named] === '(' ? named : -1;
    const close = open < 0 ? -1 : groupClose(source, open);
    const written = { name, from: at, open: close < 0 ? -1 : open, close };
    const to = close < 0 ? named : close + 1;
    const body = open >= 0 && close < 0 ? null : bodyAt(source, to, name);
    if (!body) return { ...written, to, bodyFrom: -1, bodyTo: -1, group: false };
    return { ...written, to: body.end, bodyFrom: body.from, bodyTo: body.to, group: body.group };
}

/** Past the inline maths opened at `at`: its `\)`, or what ends it unclosed. */
function pastMaths(source: string, at: number) {
    let depth = 0;
    for (let i = at + 2; i < source.length; ++i) {
        const c = source[i];
        if (c === '\\') {
            if (source[++i] === ')') return i + 1;
        } else if (c === '{') ++depth;
        else if ((c === '}' && !depth--) || blankLine(source, i) >= 0) return i;
    }
    return source.length;
}

/** Past the piece of a body's text at `at`: a command with its options and its body, inline
 * maths, an escape, a comment, a group in braces, a line's end, or a run of characters. `|`, `}`
 * and a hyphen stand alone. */
export function past(source: string, at: number, code = false): number {
    const c = source[at];
    if (c === '\\') {
        if (source[at + 1] === '(') return pastMaths(source, at);
        const call = commandAt(source, at);
        return call ? call.to : /[\r\n]/.test(source.charAt(at + 1)) ? at + 1 : at + 2;
    }
    if (c === '{')
        return bodyEnd(source, at, /[\^_]/.test(source.charAt(at - 1)) ? 'emph' : '').end;
    if (commentAt(source, at, code)) return lineEnd(source, at);
    return Math.max(matched(PLAIN, source, at), at + 1);
}

/** The commands written directly in the body of `call`, or at the source's root without it, in
 * order. */
export function commandsIn(source: string, call?: Written) {
    const found: Written[] = [];
    const to = call?.bodyTo ?? source.length;
    for (let i = call?.bodyFrom ?? 0; i < to; ) {
        const inner = commandAt(source, i);
        if (inner) found.push(inner);
        i = inner ? inner.to : past(source, i, !call || CODE.has(call.name));
    }
    return found;
}

/** The commands whose bodies hold `from`–`to`, the outermost first. */
export function around(source: string, from: number, to = from): Written[] {
    const found: Written[] = [];
    let code = true; // The root holds declarations.
    for (let at = 0; at < from; ) {
        const call = commandAt(source, at);
        if (call && call.bodyFrom >= 0 && from >= call.bodyFrom && to <= call.bodyTo) {
            found.push(call);
            if (call.group || EXACT.has(call.name) || SCRIPT.has(call.name)) break;
            at = call.bodyFrom;
            code = CODE.has(call.name);
            continue;
        }
        const next = call ? call.to : past(source, at, code);
        // A place in a group of braces no command takes is read on inside it.
        at = source[at] === '{' && next > from ? at + 1 : next;
    }
    return found;
}
