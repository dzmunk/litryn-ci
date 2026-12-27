// Native \list, \quote, \link and \ref need no document setup. Each helper returns
// the changes for one CodeMirror transaction on the native source queue, so every
// insertion is one ordinary Undo step and the result is plain source.
// Explicit extensions: the tests load this module in Node directly.
import { refusal } from '../messages/say.ts';
import type { ParagraphKind } from '../protocol.ts';
import { parted } from './changes.ts';
import { around, blankLine, commandAt, commandsIn, past, type Written } from './written.ts';

/** An id the editor writes: a letter, then letters and digits, hyphens between them. */
export const label = /^[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*$/;

function lineBounds(source: string, from: number, to: number) {
    // lastIndexOf reads a negative position as 0, which would find a line break at 0.
    const start = from > 0 ? source.lastIndexOf('\n', from - 1) + 1 : 0;
    let end = source.indexOf('\n', to);
    if (end < 0) end = source.length;
    if (end > start && source[end - 1] === '\r') --end;
    return { start, end };
}

/** The commands that hold a text; in any other, empty braces are one empty paragraph of its kind
 * (EDITING "Empty paragraphs and blocks"). */
const TEXTS = new Set(['paginate', 'story', 'frame']);
/** The commands whose bodies hold paragraphs and blocks (LANGUAGE "Where blocks stand"). */
const BLOCKS = new Set([...TEXTS, 'block', 'quote', 'item', 'cell', 'footnote', 'endnote']);
/** The commands at the root of a document's source: one without any, as an included file, is text of
 * its own. */
const DECLARED = new Set(['paginate', 'story', 'page', 'spread', 'artwork', 'command', 'lua']);
/** The commands that end the paragraph before them and start a new one after them, wherever they
 * are written (LANGUAGE "Paragraphs"). */
const ALONE = new Set(['heading', 'block', 'title', 'author', 'contents', 'endnotes', 'break']);

/** The body holding a place: its command's `name`, '' for a source's bare text, its bytes, and the
 * command written in it that holds the place itself, if any. */
interface Holder {
    name: string;
    from: number;
    to: number;
    inner: Written | undefined;
}

/** The bodies round `at` that may hold a block, the innermost first, none of them in one of the
 * commands `outside`. */
export function holdersAt(source: string, at: number, outside: readonly string[] = []): Holder[] {
    const round = around(source, at);
    const cut = round.findIndex((c) => outside.includes(c.name));
    const found = round
        .map((c, k) => ({ ...c, from: c.bodyFrom, to: c.bodyTo, inner: round[k + 1] }))
        .filter((c, k) => BLOCKS.has(c.name) && !c.group && (cut < 0 || k < cut))
        .reverse();
    return commandsIn(source).some((c) => DECLARED.has(c.name))
        ? found
        : [...found, { name: '', from: 0, to: source.length, inner: round[0] }];
}

/** The paragraph at `at` in `holder`'s body, without the line's ends round it: it reaches to a blank
 * line, a command that stands alone and the body's ends, and such a command holding `at` is one
 * itself. `inside`: `at` is in a command of it, in its maths or in a comment, which no edit parts
 * there. */
export function paragraphIn(source: string, holder: Holder, at: number) {
    const here = holder.inner?.from ?? at;
    let start = holder.from,
        end = holder.to,
        inside = false;
    for (let i = start; i < holder.to; ) {
        const call = commandAt(source, i);
        const next = call ? call.to : past(source, i);
        const alone = !!call && ALONE.has(call.name);
        if (alone && i < at && at <= next) return { start: i, end: next, inside: at < next };
        if (i < at && at < next && /[\\{-]/.test(source[i]!)) inside = true;
        const blank = blankLine(source, i);
        if (blank < 0 && !alone && source[i] !== '}') i = next;
        else if (i < here) i = start = blank < 0 ? next : blank;
        else {
            end = i;
            break;
        }
    }
    const text = source.slice(start, end);
    start += /^(?:[ \t]*(?:\r\n|\r|\n))?/.exec(text)![0].length;
    end -= /(?:(?:\r\n|\r|\n)[ \t]*)?$/.exec(text)![0].length;
    return { start, end: Math.max(start, end), inside };
}

/** The caret's empty line, or its empty paragraph as the page's Enter writes one, a `\\blankline`
 * alone; null where it stands in something written. */
function emptyPlace(source: string, holder: Holder, from: number, to: number) {
    if (holder.inner) return null;
    const line = lineBounds(source, from, to);
    if (!source.slice(line.start, line.end).trim()) return line;
    const { start, end } = paragraphIn(source, holder, to);
    return /^\s*\\blankline(\(\))?\s*$/.test(source.slice(start, end)) ? { start, end } : null;
}

/** Where a block goes in the text that holds the caret, in none of the commands `outside`: in place
 * of the caret's empty line or paragraph, or of all in a body without text (EDITING "Settings before
 * any text"), else after the caret's paragraph, with the `\\block` or the `\\quote` that holds it
 * alone. `before` and `after` are the line ends that part it by `apart` from the text beside it, and
 * an empty text's first block from the braces; `last` says that nothing follows it in its body. */
export function blockPlace(
    source: string,
    from: number,
    to: number,
    { apart = 2, outside = [] as readonly string[] } = {},
) {
    for (const holder of holdersAt(source, to, outside)) {
        const blank = (start: number, end: number) => !source.slice(start, end).trim();
        const placed = (start: number, end: number) => ({
            start,
            end,
            ...parted(source, holder, start, end, apart),
            last: !!holder.name && blank(end, holder.to),
        });
        const empty = emptyPlace(source, holder, from, to);
        if (empty) return placed(empty.start, empty.end);
        if (holder.name && blank(holder.from, holder.to)) {
            const eol = source.includes('\r\n') ? '\r\n' : '\n';
            const own = TEXTS.has(holder.name) ? eol : '';
            return { ...placed(holder.from, holder.to), before: own, after: own };
        }
        const { start, end } = paragraphIn(source, holder, to);
        const alone = blank(holder.from, start) && blank(end, holder.to);
        if (!alone || (holder.name !== 'block' && holder.name !== 'quote')) return placed(end, end);
    }
    throw refusal('text.no-caret');
}

export function checkRange(source: string, from: number, to: number) {
    if (from < 0 || to < from || to > source.length) throw Error('Invalid source selection.');
}

/** The kinds an empty paragraph is written as with a command of its own. */
type EmptyKind = Exclude<ParagraphKind, 'body'>;

/** What an empty paragraph made a heading, list or quote is written as: the bytes before its caret
 * and after it (EDITING "Empty paragraphs and blocks"), a list's item on a line of its own two
 * spaces deeper, each line ended as the file ends its lines (`eol`). Text already there becomes one
 * natively (EDITING "Paragraph kinds"). */
const EMPTY_KINDS: Record<EmptyKind, (level: number, eol: string) => readonly string[]> = {
    heading: (level: number) => [level === 1 ? '\\heading{' : `\\heading(level: ${level}){`, '}'],
    list: (_: number, eol: string) => [`\\list{${eol}  \\item{`, `}${eol}}`],
    'numbered-list': (_: number, eol: string) => [
        `\\list(kind: numbered){${eol}  \\item{`,
        `}${eol}}`,
    ],
    quote: () => ['\\quote{', '}'],
};

/** Source's caret on an empty line or in an empty paragraph's marker, made an empty one of `kind`
 * (a heading of `level`) with the caret in it; null when it stands in text or in a construct with
 * none, which take their kind natively, or a range is selected. */
export function emptyKind(source: string, from: number, to: number, kind: EmptyKind, level = 1) {
    checkRange(source, from, to);
    const holder = from === to ? holdersAt(source, from)[0] : undefined;
    // The empty braces of any other command take their kind natively.
    if (
        !holder ||
        (holder.name && !TEXTS.has(holder.name) && !source.slice(holder.from, holder.to).trim())
    )
        return null;
    const place = emptyPlace(source, holder, from, to);
    if (!place) return null;
    const eol = source.includes('\r\n') ? '\r\n' : '\n';
    const [before, after] = EMPTY_KINDS[kind](level, eol) as [string, string];
    return {
        changes: [{ from: place.start, to: place.end, insert: before + after }],
        caret: place.start + before.length,
    };
}

/** A table on the caret's empty line, else after its paragraph (LANGUAGE §8): `size` is "columns x rows" (1 to 20 columns, 1 to
 * 50 rows), its first row a header row. Each cell holds a word to type over: a bare cell is its
 * text between `|`s, and a `|` typed into one is written `\|`. A table that would end its text
 * (a body's closing brace after it) is followed by an empty paragraph (`\blankline`). */
export function tableChanges(source: string, from: number, to: number, size: string) {
    checkRange(source, from, to);
    const { start, end, before, after, last } = blockPlace(source, from, to, {
        outside: ['table', 'footnote'],
    });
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
    if (last) lines.push('', '\\blankline');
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
    const { start, end, before, after } = blockPlace(source, from, to);
    const insert = before + '\\equation{}';
    return {
        changes: [{ from: start, to: end, insert: insert + after }],
        caret: start + insert.length - 1,
    };
}

/** `insert` as a paragraph of its own: on the caret's empty line, else on the line after its
 * paragraph, which it ends (LANGUAGE §12 "Paragraphs"). */
function blockChanges(source: string, from: number, to: number, insert: string) {
    const { start, end, before, after } = blockPlace(source, from, to, { apart: 1 });
    return [{ from: start, to: end, insert: before + insert + after }];
}

/** The endnotes of the text written before it, collected in a paragraph of its own. */
export function endnotesChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    return blockChanges(source, from, to, '\\endnotes');
}

/** The empty option list that ends a command name where the text after it would continue or
 * attach to it (LANGUAGE "Tokens"); the native planners write the same (`LITRYN_EDIT_NAME_END`). */
const NAME_END = '()';

/**
 * What ends the name of a command written without options before `next`: NAME_END only where that
 * would continue the name (a letter or digit, or a hyphen, which a letter typed after it would
 * join), make it qualified (a dot with a letter after it) or attach to it (`(`, `{` or `[`). Before
 * a space, a line end, a dot ending a sentence, other punctuation, a closing brace or the end the
 * name ends by itself; a letter later typed after such a dot ends it before the dot in the same edit
 * (the native planners). The one rule for every command the editor writes.
 */
export const nameEnd = (next: string) =>
    /^(?:[A-Za-z0-9({[-]|\.[A-Za-z])/.test(next) ? NAME_END : '';

/** The atom `\\name` written before `source[at]`, its name ended. */
export const atomSource = (name: string, source: string, at: number) =>
    `\\${name}${nameEnd(source.slice(at, at + 2))}`;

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
