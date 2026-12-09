// Native \list, \quote, \link, \ref and \figure need no document setup. Each helper returns
// the changes for one CodeMirror transaction on the native source queue, so every
// insertion is one ordinary Undo step and the result is plain source.
// Explicit extension: the tests load this module in Node directly.
import { refusal } from '../messages/say.ts';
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

/** Where a block goes: in place of the caret's empty line, else as a paragraph of its own after
 * the paragraph holding the caret (the page's caret always stands in text), `before` the break
 * that opens it. */
function blockPlace(source: string, from: number, to: number) {
    const line = lineBounds(source, from, to);
    if (source.slice(line.start, line.end).trim() === '') return { ...line, before: '' };
    const { end } = paragraphBounds(source, to);
    const eol = source.includes('\r\n') ? '\r\n' : '\n';
    return { start: end, end, before: eol + eol };
}

/** The selected lines, or the paragraph holding a caret (its empty line when it stands on one). */
function linesOf(source: string, from: number, to: number) {
    const line = lineBounds(source, from, to);
    if (from !== to || source.slice(line.start, line.end).trim() === '') return line;
    return paragraphBounds(source, from);
}

/** Whether `text` is an empty paragraph as the page shows it: its `\\blankline{}` marker alone. */
export const emptyParagraph = (text: string) => /^\s*\\blankline\{\}\s*$/.test(text);

export function checkRange(source: string, from: number, to: number) {
    if (from < 0 || to < from || to > source.length) throw Error('Invalid source selection.');
}

/** `command` in place of the line `start`..`end` (its bytes without the line break): a heading,
 * `\\contents` or `\\endnotes` ends the paragraph before it and starts a new one after it wherever
 * its lines break (LANGUAGE §12 "Paragraphs"), so it needs no blank line beside it. */
export function ownParagraphChanges(start: number, end: number, command: string) {
    return [{ from: start, to: end, insert: command }];
}

/** Whole selected lines become one \list, the caret's paragraph one item of it, or a caret on
 * an empty line a skeleton. */
export function listChanges(source: string, from: number, to: number, ordered: boolean) {
    checkRange(source, from, to);
    const open = ordered ? '\\list(kind: numbered){' : '\\list{';
    const { start, end } = linesOf(source, from, to);
    const text = source.slice(start, end);
    if (text.trim() === '' || emptyParagraph(text))
        return [{ from: start, to: end, insert: `${open}\n\\item{Item}\n}` }];
    const eol = text.includes('\r\n') ? '\r\n' : '\n';
    const lines = from === to ? [text.trim().replace(/\s*\r?\n\s*/g, ' ')] : text.split(/\r?\n/);
    if (lines.some((line) => /[\\{}]/.test(line) || /^[ \t]*--/.test(line)))
        throw refusal('edits.list-plain');
    const items = lines
        .filter((line) => line.trim() !== '')
        .map((line) => `\\item{${line.trim()}}`);
    return [{ from: start, to: end, insert: [open, ...items, '}'].join(eol) }];
}

/** Whole selected lines, paragraphs kept, or the caret's paragraph become one \quote; a caret
 * on an empty line a skeleton. */
export function quoteChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    const { start, end } = linesOf(source, from, to);
    const text = source.slice(start, end);
    if (text.trim() === '' || emptyParagraph(text))
        return [{ from: start, to: end, insert: '\\quote{Quotation}' }];
    if (text.split(/\r?\n/).some((line) => /[\\{}]/.test(line) || /^[ \t]*--/.test(line)))
        throw refusal('edits.quote-plain');
    const body = text.replace(/^\s+|\s+$/g, '');
    return [{ from: start, to: end, insert: `\\quote{${body}}` }];
}

/** A table on the caret's empty line, else after its paragraph (LANGUAGE §8): `size` is "columns x rows" (1 to 20 columns, 1 to
 * 50 rows), its first row a header row. Each cell holds a word to type over: a bare cell is its
 * text between `|`s, and a `|` typed into one is written `\|`. */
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
    return [{ from: start, to: end, insert: before + lines.join(eol) }];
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
    const insert =
        of === 'headings'
            ? '\\contents(depth: 3)'
            : `\\contents(\\${of.slice(0, -1)}, page-numbers: true)`;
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

/**
 * Selected plain text on one line becomes the body of a link: to an address, or to an id (a
 * heading, figure, table, equation, page, frame, story or paginate) given as a bare name.
 */
export function linkChanges(source: string, from: number, to: number, url: string) {
    checkRange(source, from, to);
    const body = source.slice(from, to);
    if (!body || /[\\{}\r\n]/.test(body)) throw refusal('edits.link-plain');
    if (!url || /[\u0000-\u001f]/.test(url)) throw refusal('edits.link-target');
    if (label.test(url)) return [{ from, to, insert: `\\link(${url}){${body}}` }];
    const quoted = url.replace(/\\/g, '\\\\').replace(/"/g, '\\"');
    return [{ from, to, insert: `\\link("${quoted}"){${body}}` }];
}

/** `\\tab` at the caret: a tab character aligned by its paragraph's stops (LANGUAGE §4). */
export function tabChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    if (from !== to) throw refusal('edits.no-selection');
    return [{ from, to, insert: '\\tab ' }];
}

/** `\\-` at the caret: a discretionary hyphen, where the word may break (LANGUAGE §4). A hyphen
 * directly after it would read as `\\--`, two hyphens, so the caret must not be before one. */
export function discretionaryHyphenChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    if (from !== to) throw refusal('edits.hyphen-caret');
    if (source[to] === '-') throw refusal('edits.hyphen-before-hyphen');
    return [{ from, to, insert: '\\-' }];
}

/** A story-owned figure on its own line, following the text around it. */
export function figureChanges(
    source: string,
    from: number,
    to: number,
    file: string,
    figure: string,
) {
    checkRange(source, from, to);
    if (!imageFile(file)) throw refusal('text.figure-needs-image');
    if (!label.test(figure)) throw refusal('edits.figure-id');
    const { start, end } = lineBounds(source, from, to);
    const text = source.slice(start, end);
    const body =
        `\\figure(${figure}){\\group(width: 3in, height: 2in, fit: contain, alt: ""){\\image("${file}")}` +
        `\\caption{Caption}}`;
    if (text.trim() === '') return [{ from: start, to: end, insert: body }];
    return [{ from: end, to: end, insert: `\n\n${body}\n` }];
}

/** A story-owned figure showing a declared artwork, its use written directly as the picture at
 * its natural size (LANGUAGE §8), with its alternative text and a caption below it. */
export function artworkFigureChanges(
    source: string,
    from: number,
    to: number,
    artwork: string,
    figure: string,
) {
    checkRange(source, from, to);
    if (!label.test(artwork)) throw refusal('text.no-artwork');
    if (!label.test(figure)) throw refusal('edits.figure-id');
    const { start, end } = lineBounds(source, from, to);
    const text = source.slice(start, end);
    const body = `\\figure(${figure}){\\${artwork}(alt: "")\n\\caption{Caption}}`;
    if (text.trim() === '') return [{ from: start, to: end, insert: body }];
    return [{ from: end, to: end, insert: `\n\n${body}\n` }];
}

/** The artworks this source declares, first written first, for a figure's picture. */
export function artworkNames(source: string) {
    const names = [...source.matchAll(/\\artwork\(\s*([A-Za-z][A-Za-z0-9_-]*)\s*[,)]/g)].map(
        (match) => match[1],
    );
    return [...new Set(names)].filter((name) => label.test(name));
}

/** A declared artwork's use in its line at the caret, at its natural size (LANGUAGE §5): `{}`
 * ends its name when what follows would continue it or open its options or body, as the editor
 * ends one that text is typed after. */
export function inlineArtworkChanges(source: string, from: number, to: number, artwork: string) {
    checkRange(source, from, to);
    if (from !== to) throw refusal('edits.no-selection');
    if (!label.test(artwork)) throw refusal('text.no-artwork');
    const ended = /[A-Za-z0-9_.({[-]/.test(source.charAt(to)) ? '{}' : '';
    return [{ from, to, insert: `\\${artwork}${ended}` }];
}

/** A drawn shape in its line at the caret (LANGUAGE §5), drawn as an artwork holding it alone
 * would be, at its natural size: a small black square, which Source edits to any shape, size,
 * paint or anchor. */
export function inlineShapeChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    if (from !== to) throw refusal('edits.no-selection');
    return [{ from, to, insert: '\\rectangle(width: 3mm, height: 3mm, fill: black)' }];
}

/** An image in its line at the caret, at its file's natural size (LANGUAGE §5): a large letter
 * of the text, which `width:` or `height:` written in Source scales in proportion. */
export function inlineImageChanges(source: string, from: number, to: number, file: string) {
    checkRange(source, from, to);
    if (from !== to) throw refusal('edits.no-selection');
    if (!imageFile(file)) throw refusal('text.inline-needs-image');
    return [{ from, to, insert: `\\image("${file}")` }];
}

// A project path an image may name, as litryn_resource_path_valid admits it: `/`-separated
// segments of letters, digits, `.`, `_` and `-`, none `.` or `..`, ending in .png, .jpg, .jpeg,
// .tif, .tiff, .pdf or .svg.
function imageFile(path: string) {
    return (
        path.length > 4 &&
        path.length < 256 &&
        /\.(?:png|jpe?g|tiff?|pdf|svg)$/.test(path) &&
        path
            .split('/')
            .every(
                (segment) =>
                    /^[A-Za-z0-9._-]+$/.test(segment) && segment !== '.' && segment !== '..',
            )
    );
}

/** The files this source's images name, first written first, for choosing a figure's picture. */
export function imageFiles(source: string) {
    const files = [...source.matchAll(/\\image\(\s*"([^"\\]*)"/g)].map((match) => match[1]);
    return [...new Set(files)].filter(imageFile);
}
