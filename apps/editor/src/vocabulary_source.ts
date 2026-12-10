// Native \list, \quote, \link, \ref and \figure need no document setup. Each helper returns
// the changes for one CodeMirror transaction on the native source queue, so every
// insertion is one ordinary Undo step and the result is plain source.
const label = /^[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*$/;

function lineBounds(source: string, from: number, to: number) {
    const start = source.lastIndexOf('\n', from - 1) + 1;
    let end = source.indexOf('\n', to);
    if (end < 0) end = source.length;
    if (end > start && source[end - 1] === '\r') --end;
    return { start, end };
}

function checkRange(source: string, from: number, to: number) {
    if (from < 0 || to < from || to > source.length) throw Error('Invalid source selection.');
}

/** Whole selected lines become one \list, or a caret on an empty line a skeleton. */
export function listChanges(source: string, from: number, to: number, ordered: boolean) {
    checkRange(source, from, to);
    const open = ordered ? '\\list(kind: numbered){' : '\\list{';
    const { start, end } = lineBounds(source, from, to);
    const text = source.slice(start, end);
    if (text.trim() === '') return [{ from: start, to: end, insert: `${open}\n\\item{Item}\n}` }];
    const eol = text.includes('\r\n') ? '\r\n' : '\n';
    const lines = text.split(/\r?\n/);
    if (lines.some((line) => /[\\{}]/.test(line) || /^[ \t]*--/.test(line)))
        throw Error(
            'Select whole plain-text lines to make a list, or edit the structure in source.',
        );
    const items = lines
        .filter((line) => line.trim() !== '')
        .map((line) => `\\item{${line.trim()}}`);
    return [{ from: start, to: end, insert: [open, ...items, '}'].join(eol) }];
}

/** Whole selected lines, paragraphs kept, become one \quote; a caret on an empty line a
 * skeleton. */
export function quoteChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    const { start, end } = lineBounds(source, from, to);
    const text = source.slice(start, end);
    if (text.trim() === '') return [{ from: start, to: end, insert: '\\quote{Quotation}' }];
    if (text.split(/\r?\n/).some((line) => /[\\{}]/.test(line) || /^[ \t]*--/.test(line)))
        throw Error(
            'Select whole plain-text lines to make a quotation, or edit the structure in source.',
        );
    const body = text.replace(/^\s+|\s+$/g, '');
    return [{ from: start, to: end, insert: `\\quote{${body}}` }];
}

/** A table on an empty line (LANGUAGE_12 §8): `size` is "columns x rows" (1 to 20 columns, 1 to
 * 50 rows), its first row a header row. Each cell holds a word to type over: a bare cell is its
 * text between `|`s, and a `|` typed into one is written `\|`. */
export function tableChanges(source: string, from: number, to: number, size: string) {
    checkRange(source, from, to);
    const { start, end } = lineBounds(source, from, to);
    if (source.slice(start, end).trim() !== '')
        throw Error('Place the caret on an empty line to insert a table.');
    const match = /^\s*(\d+)\s*[x×,]\s*(\d+)\s*$/i.exec(size);
    const columns = match ? Number(match[1]) : 0;
    const rows = match ? Number(match[2]) : 0;
    if (columns < 1 || columns > 20 || rows < 1 || rows > 50)
        throw Error('Give the size as columns x rows, such as 3 x 4 (up to 20 x 50).');
    const eol = source.includes('\r\n') ? '\r\n' : '\n';
    const row = (word: string) => `  \\row{${Array(columns).fill(word).join(' | ')}}`;
    const lines = [
        rows > 1 ? '\\table(header-rows: 1){' : '\\table{',
        ...Array.from({ length: rows }, (_, i) => row(i === 0 && rows > 1 ? 'Heading' : 'Text')),
        '}',
    ];
    return [{ from: start, to: end, insert: lines.join(eol) }];
}

/** Turn the table cell at the caret (LANGUAGE_12 §8): `angle` is 0, 90, 180 or 270 degrees,
 * counter-clockwise. The caret stands in a cell of a `\row{…}` written on one line: a bare cell
 * becomes `\cell(rotation: …){…}`, a written `\cell` takes or changes its `rotation`, and 0 removes
 * it. A quarter-turned cell's row takes the height of its widest line, so the row is left as it
 * is. One Source edit, one Undo step. */
export function cellRotationChanges(source: string, from: number, to: number, angle: string) {
    checkRange(source, from, to);
    const turn = /^\s*(0|90|180|270)\s*(deg)?\s*$/.exec(angle);
    if (!turn) throw Error('Give the turn as 0, 90, 180 or 270 degrees.');
    const degrees = Number(turn[1]);
    const { start, end } = lineBounds(source, from, to);
    const refuse = () =>
        Error('Place the Source caret in a cell of a \\row{…} written on one line to turn it.');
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

/** A generated table of contents on its own line, or a list of the tables or of the figures with
 * their pages (LANGUAGE_12 §8); its paragraphs stay read-only. */
export function contentsChanges(
    source: string,
    from: number,
    to: number,
    of: 'headings' | 'tables' | 'figures' = 'headings',
) {
    checkRange(source, from, to);
    const { start, end } = lineBounds(source, from, to);
    if (source.slice(start, end).trim() !== '')
        throw Error('Place the caret on an empty line to add generated contents.');
    const insert =
        of === 'headings'
            ? '\\contents(depth: 3)'
            : `\\contents(\\${of.slice(0, -1)}, page-numbers: true)`;
    return [{ from: start, to: end, insert }];
}

/** An endnote at the caret (LANGUAGE_12 §8): its mark stands here, numbered and read-only, and its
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
    if (from !== to) throw Error('Put the caret where the note mark belongs.');
    return { changes: [{ from, to, insert }], caret: from + insert.length - 1 };
}

/** Inline maths at the caret, `\(\)` with the caret inside, or around the selection on one line
 * (LANGUAGE_12 §12): its notation is TeX's, edited in Source. */
export function mathChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    const body = source.slice(from, to);
    if (/[\r\n]/.test(body))
        throw Error('Select maths on one line, or put the caret where it goes.');
    const insert = `\\(${body}\\)`;
    return { changes: [{ from, to, insert }], caret: from + insert.length - 2 };
}

/** A displayed equation on an empty line, `\equation{}` with the caret inside its braces. */
export function equationChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    const { start, end } = lineBounds(source, from, to);
    if (source.slice(start, end).trim() !== '')
        throw Error('Place the caret on an empty line to insert an equation there.');
    const insert = '\\equation{}';
    return { changes: [{ from: start, to: end, insert }], caret: start + insert.length - 1 };
}

/** The endnotes of the text written before it, collected on its own line. */
export function endnotesChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    const { start, end } = lineBounds(source, from, to);
    if (source.slice(start, end).trim() !== '')
        throw Error('Place the caret on an empty line to collect the endnotes there.');
    return [{ from: start, to: end, insert: '\\endnotes' }];
}

/** Selected plain text on one line becomes the body of an external link. */
export function linkChanges(source: string, from: number, to: number, url: string) {
    checkRange(source, from, to);
    const body = source.slice(from, to);
    if (!body || /[\\{}\r\n]/.test(body))
        throw Error('Select plain text on one line to link it, or edit the structure in source.');
    if (!url || /[\u0000-\u001f]/.test(url)) throw Error('Enter a link address.');
    const quoted = url.replace(/\\/g, '\\\\').replace(/"/g, '\\"');
    return [{ from, to, insert: `\\link("${quoted}"){${body}}` }];
}

/** A generated reference at the caret; the number or title stays read-only output. */
export function referenceChanges(
    source: string,
    from: number,
    to: number,
    target: string,
    page = false,
) {
    checkRange(source, from, to);
    if (from !== to) throw Error('Put the caret where the reference belongs.');
    if (!label.test(target)) throw Error('An id is a name such as install-steps.');
    // show: page reads the page its target was set on, settled after layout (LANGUAGE_12 §12).
    return [{ from, to, insert: page ? `\\ref(${target}, show: page)` : `\\ref(${target})` }];
}

/** A reference at the caret to a heading, figure or table chosen in the Outline, writing an id on
 * that target first when it has none (LANGUAGE_12 §3: an id serves only references, so the editor
 * writes one on demand): `\\heading{Methods}` becomes `\\heading(methods){Methods}`, a call
 * with options takes it as their subject. `call` is the target's source range, `label` its id or
 * empty, `title` what names the new id, `taken` every id the document already uses. One change
 * list, so one Undo step; the caret must stand outside the target. */
export function targetReferenceChanges(
    source: string,
    caret: number,
    call: [number, number],
    label: string,
    title: string,
    taken: ReadonlySet<string>,
) {
    checkRange(source, caret, caret);
    if (caret > call[0] && caret < call[1])
        throw Error('Put the source caret outside what it references.');
    if (label) return referenceChanges(source, caret, caret, label);
    const head = /^\\(heading|figure|table)(?=[({])/.exec(source.slice(call[0], call[1]));
    if (!head) throw Error('Give it an id in Source; it is not written as one call here.');
    const base =
        title
            .normalize('NFKD')
            .toLowerCase()
            .replace(/[^a-z0-9]+/g, '-')
            .replace(/^-+|-+$/g, '')
            .replace(/^[0-9-]+/, '')
            .slice(0, 40)
            .replace(/-+$/, '') || head[1];
    let id = base;
    // A word an option admits (none, auto, true, false) is no id.
    const reserved = ['none', 'auto', 'true', 'false'];
    for (let n = 2; taken.has(id) || reserved.includes(id) || !labelFree(source, id); n++)
        id = `${base}-${n}`;
    const at = call[0] + head[0].length;
    const named =
        source[at] === '('
            ? { from: at + 1, to: at + 1, insert: `${id}, ` }
            : { from: at, to: at, insert: `(${id})` };
    const reference = { from: caret, to: caret, insert: `\\ref(${id})` };
    return caret < at ? [reference, named] : [named, reference];
}

/** Whether no command, option or value in source already spells `id` as a whole name. */
function labelFree(source: string, id: string) {
    return !new RegExp(`(?<![A-Za-z0-9-])${id}(?![A-Za-z0-9-])`).test(source);
}

/** `\\tab` at the caret: a tab character aligned by its paragraph's stops (LANGUAGE_12 §4). */
export function tabChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    if (from !== to) throw Error('Put the caret where the tab belongs.');
    return [{ from, to, insert: '\\tab ' }];
}

/** `\\-` at the caret: a discretionary hyphen, where the word may break (LANGUAGE_12 §4). A hyphen
 * directly after it would read as `\\--`, two hyphens, so the caret must not be before one. */
export function discretionaryHyphenChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    if (from !== to) throw Error('Put the caret inside the word, where it may break.');
    if (source[to] === '-')
        throw Error('A discretionary hyphen cannot stand just before a hyphen.');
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
    if (!imageFile(file)) throw Error('Place a PNG first: a figure shows an image file.');
    if (!label.test(figure)) throw Error('An id is a name such as figure-river.');
    const { start, end } = lineBounds(source, from, to);
    const text = source.slice(start, end);
    const body =
        `\\figure(${figure}){\\group(width: 3in, height: 2in, fit: contain, alt: ""){\\image("${file}")}` +
        `\\caption{Caption}}`;
    if (text.trim() === '') return [{ from: start, to: end, insert: body }];
    return [{ from: end, to: end, insert: `\n\n${body}\n` }];
}

/** A story-owned figure showing a declared artwork, its use written directly as the picture at
 * its natural size (LANGUAGE_12 §8), with its alternative text and a caption below it. */
export function artworkFigureChanges(
    source: string,
    from: number,
    to: number,
    artwork: string,
    figure: string,
) {
    checkRange(source, from, to);
    if (!label.test(artwork)) throw Error('Declare an \\artwork first: a figure can show it.');
    if (!label.test(figure)) throw Error('An id is a name such as figure-river.');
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

/** A declared artwork's use in its line at the caret, at its natural size (LANGUAGE_12 §5): `{}`
 * ends its name when what follows would continue it or open its options or body, as the editor
 * ends one that text is typed after. */
export function inlineArtworkChanges(source: string, from: number, to: number, artwork: string) {
    checkRange(source, from, to);
    if (from !== to) throw Error('Put the caret where the artwork belongs in its line.');
    if (!label.test(artwork)) throw Error('Declare an \\artwork first: text can show it.');
    const ended = /[A-Za-z0-9_.({[-]/.test(source.charAt(to)) ? '{}' : '';
    return [{ from, to, insert: `\\${artwork}${ended}` }];
}

/** An image in its line at the caret, at its file's natural size (LANGUAGE_12 §5): a large letter
 * of the text, which `width:` or `height:` written in Source scales in proportion. */
export function inlineImageChanges(source: string, from: number, to: number, file: string) {
    checkRange(source, from, to);
    if (from !== to) throw Error('Put the caret where the image belongs in its line.');
    if (!imageFile(file)) throw Error('Place a PNG first: an image in text shows an image file.');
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
