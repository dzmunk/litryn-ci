// Native \list, \quote, \link and \ref need no document setup. Each helper returns
// the changes for one CodeMirror transaction on the native source queue, so every
// insertion is one ordinary Undo step and the result is plain source.
// Explicit extension: the tests load this module in Node directly.
import { refusal } from '../messages/say.ts';
/** An id the editor writes: a letter, then letters and digits, hyphens between them. */
export const label = /^[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*$/;

export function lineBounds(source: string, from: number, to: number) {
    // lastIndexOf reads a negative position as 0, which would find a line break at 0.
    const start = from > 0 ? source.lastIndexOf('\n', from - 1) + 1 : 0;
    let end = source.indexOf('\n', to);
    if (end < 0) end = source.length;
    if (end > start && source[end - 1] === '\r') --end;
    return { start, end };
}

/** A line that ends a paragraph as Source writes it: blank, or opening or closing a body. */
const edge = (line: string) =>
    !line.trim() || line.trimEnd().endsWith('{') || line.trimStart().startsWith('}');

/** The run of lines round the caret up to blank lines or a body's braces: a paragraph as Source
 * writes it. */
export function paragraphBounds(source: string, at: number) {
    let start = at > 0 ? source.lastIndexOf('\n', at - 1) + 1 : 0;
    while (start > 0) {
        const before = source.lastIndexOf('\n', start - 2) + 1;
        if (edge(source.slice(before, start - 1))) break;
        start = before;
    }
    let end = source.indexOf('\n', at);
    if (end < 0) end = source.length;
    while (end < source.length) {
        const next = source.indexOf('\n', end + 1);
        const stop = next < 0 ? source.length : next;
        if (edge(source.slice(end + 1, stop))) break;
        end = stop;
    }
    if (end > start && source[end - 1] === '\r') --end;
    return innerBounds(source, start, end, at);
}

/** The paragraph's own text within `start`..`end`: past the headers of bodies its first line
 * opens and before the closings its last line ends with, which it does not close or open itself
 * (`\\paginate(text){First.` … `Last.}`), so a story's first and last paragraphs convert as the
 * others do. Those headers and closings stay where they are written. */
function innerBounds(source: string, start: number, end: number, at: number) {
    const open: number[] = [];
    let close = -1;
    for (let i = start; i < end; ++i) {
        const c = source[i];
        if (c === '\\') {
            ++i;
            continue;
        }
        if (c === '{') open.push(i);
        else if (c === '}') {
            if (open.length) open.pop();
            else if (close < 0) close = i;
        }
    }
    const headers = /^(?:[ \t]*\\[A-Za-z][A-Za-z0-9-]*(?:\([^(){}\r\n]*\))?\{)+$/;
    const last = open.length ? open[open.length - 1] : -1;
    if (last >= 0 && last < at && headers.test(source.slice(start, last + 1))) start = last + 1;
    if (close >= at && /^[\s}]*$/.test(source.slice(close, end))) end = close;
    return { start, end };
}

/** Whether `text` is an empty paragraph as the page shows it: its `\\blankline` marker alone. */
const emptyParagraph = (text: string) => /^\s*\\blankline(\(\))?\s*$/.test(text);

/** Where the argument list ending before `at` opens, or `at` where none ends there. */
function listStart(source: string, at: number) {
    if (source[at - 1] !== ')') return at;
    let depth = 0,
        quoted = false;
    for (let i = at - 1; i >= 0; --i) {
        const c = source[i];
        if (c === '"' && source[i - 1] !== '\\') quoted = !quoted;
        else if (c === ')' && !quoted) ++depth;
        else if (c === '(' && !quoted && !--depth) return i;
    }
    return at;
}

/** The braces round the caret when they hold nothing: their inside and their command's name; or
 * null. */
function emptyBody(source: string, at: number) {
    let start = at,
        end = at;
    while (/\s/.test(source[start - 1] ?? '')) --start;
    while (/\s/.test(source[end] ?? '')) ++end;
    if (source[start - 1] !== '{' || source[end] !== '}') return null;
    const named = listStart(source, start - 1);
    const name = source.slice(source.lastIndexOf('\\', named) + 1, named);
    return /^[A-Za-z][A-Za-z0-9-]*$/.test(name) ? { start, end, name } : null;
}

/** The commands that hold a text; in any other, empty braces are one empty paragraph of its kind
 * (EDITING "Empty blocks"). */
const TEXTS = ['paginate', 'story', 'frame'];

/** Where a block goes: in place of the caret's empty line or empty paragraph (its `\\blankline`
 * marker alone, as the page's Enter writes one), or in the `\\block` of one with settings (EDITING
 * "Settings before any text"), else as a paragraph of its own after the paragraph holding the caret
 * (the page's caret always stands in text), `before` the break that opens it. */
function blockPlace(source: string, from: number, to: number) {
    const line = lineBounds(source, from, to);
    if (source.slice(line.start, line.end).trim() === '') return { ...line, before: '' };
    const body = from === to ? emptyBody(source, from) : null;
    if (body?.name === 'block') return { start: body.start, end: body.end, before: '' };
    const { start, end } = paragraphBounds(source, to);
    if (emptyParagraph(source.slice(start, end))) return { start, end, before: '' };
    const eol = source.includes('\r\n') ? '\r\n' : '\n';
    return { start: end, end, before: eol + eol };
}

export function checkRange(source: string, from: number, to: number) {
    if (from < 0 || to < from || to > source.length) throw Error('Invalid source selection.');
}

/** `command` in place of the line `start`..`end` (its bytes without the line break): a heading,
 * `\\contents` or `\\endnotes` ends the paragraph before it and starts a new one after it wherever
 * its lines break (LANGUAGE §12 "Paragraphs"), so it needs no blank line beside it. */
function ownParagraphChanges(start: number, end: number, command: string) {
    return [{ from: start, to: end, insert: command }];
}

/** What an empty paragraph made a heading, list or quote is written as: the bytes before its caret
 * and after it (EDITING "Empty blocks"), a list's item on a line of its own two spaces deeper,
 * each line ended as the file ends its lines (`eol`). Text already there becomes one natively
 * (EDITING "Paragraph kinds"). */
const EMPTY_KINDS = {
    heading: (level: number) => [level === 1 ? '\\heading{' : `\\heading(level: ${level}){`, '}'],
    list: (_: number, eol: string) => [`\\list{${eol}  \\item{`, `}${eol}}`],
    'numbered-list': (_: number, eol: string) => [
        `\\list(kind: numbered){${eol}  \\item{`,
        `}${eol}}`,
    ],
    quote: () => ['\\quote{', '}'],
} as const;

export type ParagraphKind = keyof typeof EMPTY_KINDS;

/** Source's caret on an empty line or in an empty paragraph's marker, made an empty one of `kind`
 * (a heading of `level`) with the caret in it; null when it stands in text or in a construct with
 * none, which take their kind natively, or a range is selected. */
export function emptyKind(
    source: string,
    from: number,
    to: number,
    kind: ParagraphKind,
    level = 1,
) {
    checkRange(source, from, to);
    if (from !== to) return null;
    const body = emptyBody(source, from);
    if (body && !TEXTS.includes(body.name)) return null;
    const line = lineBounds(source, from, to);
    const blank = source.slice(line.start, line.end).trim() === '';
    const place = blank ? line : paragraphBounds(source, from);
    if (!blank && !emptyParagraph(source.slice(place.start, place.end))) return null;
    const eol = source.includes('\r\n') ? '\r\n' : '\n';
    const [before, after] = EMPTY_KINDS[kind](level, eol) as [string, string];
    return {
        changes: ownParagraphChanges(place.start, place.end, before + after),
        caret: place.start + before.length,
    };
}

/** A table on the caret's empty line, else after its paragraph (LANGUAGE §8): `size` is "columns x rows" (1 to 20 columns, 1 to
 * 50 rows), its first row a header row. Each cell holds a word to type over: a bare cell is its
 * text between `|`s, and a `|` typed into one is written `\|`. A table that would end its text
 * (a body's closing brace after it) is followed by an empty paragraph (`\blankline`). */
export function tableChanges(source: string, from: number, to: number, size: string) {
    checkRange(source, from, to);
    const { start, end, before } = blockPlace(source, from, to);
    const match = /^\s*(\d+)\s*[x×,]\s*(\d+)\s*$/i.exec(size);
    const columns = match ? Number(match[1]) : 0;
    const rows = match ? Number(match[2]) : 0;
    if (columns < 1 || columns > 20 || rows < 1 || rows > 50) throw refusal('edits.table-size');
    const eol = source.includes('\r\n') ? '\r\n' : '\n';
    const row = (word: string) => `  \\row{${Array(columns).fill(word).join(' | ')}}`;
    const lines = [
        rows > 1 ? '\\table(header-rows: 1){' : '\\table{',
        ...Array.from({ length: rows }, (_, i) => row(i === 0 && rows > 1 ? 'Heading' : 'Text')),
        '}',
    ];
    // A table that would end its text is followed by an empty paragraph, as a word processor
    // keeps one, so there is a place to click and type after it.
    const after = /^\s*\}/.test(source.slice(end)) ? eol + eol + '\\blankline' : '';
    return [{ from: start, to: end, insert: before + lines.join(eol) + after }];
}

/** Turn the table cell at the caret (LANGUAGE §8): `angle` is 0, 90, 180 or 270 degrees,
 * counter-clockwise. The caret stands in a cell of a `\row{…}` written on one line: a bare cell
 * becomes `\cell(rotation: …){…}`, a written `\cell` takes or changes its `rotation`, and 0 removes
 * it. A quarter-turned cell's row takes the height of its widest line, so the row is left as it
 * is. One Source edit, one Undo step. */
export function cellRotationChanges(source: string, from: number, to: number, angle: string) {
    checkRange(source, from, to);
    const turn = /^\s*(0|90|180|270)\s*(deg)?\s*$/.exec(angle);
    if (!turn) throw refusal('edits.cell-turn');
    const degrees = Number(turn[1]);
    const { start, end } = lineBounds(source, from, to);
    const refuse = () => refusal('edits.cell-caret');
    if (to > end) throw refuse();
    const line = source.slice(start, end);
    const row = /\\row(\([^(){}]*\))?\{/.exec(line);
    if (!row) throw refuse();
    // The row's body: from its brace to the matching one, `\{`, `\}` and `\|` escaped.
    const open = row.index + row[0].length;
    const bars: number[] = [];
    let depth = 0,
        close = -1;
    for (let i = open; i < line.length && close < 0; ++i) {
        const c = line[i];
        if (c === '\\') {
            ++i;
            continue;
        }
        if (c === '{') ++depth;
        else if (c === '}') {
            if (depth === 0) close = i;
            else --depth;
        } else if (c === '|' && depth === 0) bars.push(i);
    }
    const caret = from - start;
    if (close < 0 || caret < open || caret > close) throw refuse();
    const edges = [open - 1, ...bars, close];
    let k = 0;
    while (k + 1 < edges.length - 1 && caret > edges[k + 1]) ++k;
    const cellFrom = edges[k] + 1,
        cellTo = edges[k + 1];
    const raw = line.slice(cellFrom, cellTo);
    const lead = raw.length - raw.trimStart().length,
        trail = raw.length - raw.trimEnd().length;
    const text = raw.trim();
    const written = /^\\cell(\(([^(){}]*)\))?\{([\s\S]*)\}$/.exec(text);
    let options: string[] = [];
    let body = text;
    if (written) {
        options = (written[2] ?? '')
            .split(',')
            .map((o) => o.trim())
            .filter((o) => o && !/^rotation\s*:/.test(o));
        body = written[3];
    } else if (!text || /\\cell\b/.test(text)) throw refuse();
    if (degrees) options.push(`rotation: ${degrees}deg`);
    const cell = options.length
        ? `\\cell(${options.join(', ')}){${body}}`
        : written
          ? `\\cell{${body}}`
          : body;
    return [
        {
            from: start + cellFrom + lead,
            to: start + cellTo - trail,
            insert: cell,
        },
    ];
}

/** A generated table of contents as a paragraph of its own, or a list of the tables or of the
 * figures with their pages (LANGUAGE §8); its paragraphs stay read-only. */
export function contentsChanges(
    source: string,
    from: number,
    to: number,
    of: 'headings' | 'tables' | 'figures' = 'headings',
) {
    checkRange(source, from, to);
    const insert = of === 'headings' ? '\\contents(depth: 3)' : `\\contents(\\${of.slice(0, -1)})`;
    return blockChanges(source, from, to, insert);
}

/** An endnote at the caret (LANGUAGE §8): its mark stands here, numbered and read-only, and its
 * text, typed between the braces, is set where \\endnotes collects it. Returns the change and the
 * caret between the braces. */
export function endnoteChanges(source: string, from: number, to: number) {
    return noteChanges(source, from, to, '\\endnote{}');
}

/** A footnote at the caret: its mark stands here, numbered and read-only, and its text, typed
 * between the braces, is set at the foot of the column that holds the mark. */
export function footnoteChanges(source: string, from: number, to: number) {
    return noteChanges(source, from, to, '\\footnote{}');
}

function noteChanges(source: string, from: number, to: number, insert: string) {
    checkRange(source, from, to);
    if (from !== to) throw refusal('edits.no-selection');
    return { changes: [{ from, to, insert }], caret: from + insert.length - 1 };
}

/** Inline maths at the caret, `\(\)` with the caret inside, or around the selection on one line
 * (LANGUAGE §12): its notation is TeX's, edited in Source. */
export function mathChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    const body = source.slice(from, to);
    if (/[\r\n]/.test(body)) throw refusal('edits.maths-one-line');
    const insert = `\\(${body}\\)`;
    return { changes: [{ from, to, insert }], caret: from + insert.length - 2 };
}

/** A displayed equation, `\equation{}` with the caret inside its braces: on the caret's empty
 * line, else after its paragraph. */
export function equationChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    const { start, end, before } = blockPlace(source, from, to);
    const insert = before + '\\equation{}';
    return { changes: [{ from: start, to: end, insert }], caret: start + insert.length - 1 };
}

/** `insert` as a paragraph of its own: on the caret's empty line, else on the line after its
 * paragraph, which it ends (LANGUAGE §12 "Paragraphs"). */
function blockChanges(source: string, from: number, to: number, insert: string) {
    const { start, end, before } = blockPlace(source, from, to);
    return before
        ? [{ from: start, to: end, insert: before.slice(0, before.length / 2) + insert }]
        : ownParagraphChanges(start, end, insert);
}

/** The endnotes of the text written before it, collected in a paragraph of its own. */
export function endnotesChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    return blockChanges(source, from, to, '\\endnotes');
}

/** Refuses a selection a link cannot hold: text across lines or holding commands. A caret holds
 * one, whose link shows its address. */
export function linkableRange(source: string, from: number, to: number) {
    checkRange(source, from, to);
    if (/[\\{}\r\n]/.test(source.slice(from, to))) throw refusal('edits.link-plain');
}

/**
 * Selected plain text on one line becomes the body of a link: to an address, or to an id (a
 * heading, figure, table, equation, page, frame, story or paginate) given as a bare name. At a
 * caret the link's text is its address, as Word inserts it, kept exactly as a literal body where
 * it holds what text would read as commands.
 */
export function linkChanges(source: string, from: number, to: number, url: string) {
    linkableRange(source, from, to);
    if (!url || /[\u0000-\u001f]/.test(url)) throw refusal('edits.link-target');
    const selected = source.slice(from, to);
    if (!selected && /[\\{}]/.test(url) && url.includes(']]')) throw refusal('edits.link-plain');
    const body = selected ? `{${selected}}` : /[\\{}]/.test(url) ? `[[${url}]]` : `{${url}}`;
    if (label.test(url)) return [{ from, to, insert: `\\link(${url})${body}` }];
    const quoted = url.replace(/\\/g, '\\\\').replace(/"/g, '\\"');
    return [{ from, to, insert: `\\link("${quoted}")${body}` }];
}

/** The empty option list that ends a command name where the text after it would continue or
 * attach to it (LANGUAGE "Tokens"); the native planners write the same (`LITRYN_EDIT_NAME_END`). */
const NAME_END = '()';

/**
 * The atom `\\name` written before `source[at]`, ended by NAME_END only where what follows would
 * continue its name (a letter or digit, or a hyphen, which a letter typed after it would join),
 * make it qualified (a dot with a letter after it) or attach to it (`(`, `{` or `[`). Before a
 * space, a line end, a dot ending a sentence, other punctuation, a closing brace or the end the name
 * ends by itself; a letter later typed after such a dot ends it before the dot in the same edit (the
 * native planners). The one rule for every atom the editor writes.
 */
export function atomSource(name: string, source: string, at: number) {
    const next = source.charAt(at);
    const needed =
        /[A-Za-z0-9({[-]/.test(next) || (next === '.' && /[A-Za-z]/.test(source.charAt(at + 1)));
    return `\\${name}${needed ? NAME_END : ''}`;
}

/** `\\tab` at the caret: a tab character aligned by its paragraph's stops (LANGUAGE §4). */
export function tabChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    if (from !== to) throw refusal('edits.no-selection');
    return [{ from, to, insert: atomSource('tab', source, to) }];
}

/** `\\-` at the caret: a discretionary hyphen, where the word may break (LANGUAGE §4). A hyphen
 * directly after it would read as `\\--`, two hyphens, so the caret must not be before one. */
export function discretionaryHyphenChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    if (from !== to) throw refusal('edits.hyphen-caret');
    if (source[to] === '-') throw refusal('edits.hyphen-before-hyphen');
    return [{ from, to, insert: '\\-' }];
}
