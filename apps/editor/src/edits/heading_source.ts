// Explicit extensions: the tests load this module in Node directly.
import { refusal } from '../messages/say.ts';
import { emptyParagraph, ownParagraphChanges, paragraphBounds } from './vocabulary_source.ts';

// Native \heading needs no document setup. Input is the source projection (BOM
// excluded by the native mapper). Each change is one CodeMirror transaction on
// the existing native source queue; a new heading is a paragraph of its own.

function lineBounds(source: string, from: number, to: number) {
    // lastIndexOf reads a negative position as 0, which would find a line break at 0.
    const start = from > 0 ? source.lastIndexOf('\n', from - 1) + 1 : 0;
    let end = source.indexOf('\n', to);
    if (end < 0) end = source.length;
    if (end > start && source[end - 1] === '\r') --end;
    return { start, end };
}

/**
 * The start (its `\\`) of the nearest header among `names` whose body holds `at`, or -1: the
 * caret on the page is in an element's body, never its header. Braces are counted outward from
 * `at`, an escaped brace (`\\{`, `\\}`) counting none; a body that opens after another command
 * (`\\strong{`) is passed on outward.
 */
export function enclosingHeader(source: string, at: number, names: readonly string[]): number {
    const header = new RegExp(
        `\\\\(?:${names.join('|')})(?![A-Za-z0-9-])(?:\\([^(){}\\r\\n]*\\))?$`,
    );
    let depth = 0;
    for (let i = Math.min(at, source.length) - 1; i >= 0; --i) {
        const c = source[i];
        if ((c !== '{' && c !== '}') || source[i - 1] === '\\') continue;
        if (c === '}') {
            ++depth;
            continue;
        }
        if (depth) {
            --depth;
            continue;
        }
        const line = source.slice(source.lastIndexOf('\n', i - 1) + 1, i);
        const found = header.exec(line);
        if (found) return i - line.length + found.index;
    }
    return -1;
}

/** The header of the heading whose header line or text holds `from`: where its command name ends
 * and its options as written, or null. The caret there changes that heading's level. */
function headingHeader(source: string, lineStart: number, text: string, from: number) {
    const header = /\\heading(?![A-Za-z0-9-])(?:\(([^(){}"\\\r\n]*)\))?\{/y;
    const lead = /^[ \t]*/.exec(text)![0].length;
    const inside = enclosingHeader(source, from, ['heading']);
    for (const at of [lineStart + lead, inside]) {
        if (at < 0) continue;
        header.lastIndex = at;
        const found = header.exec(source);
        if (found) return { command: at + '\\heading'.length, options: found[1] };
    }
    return null;
}

/** A new heading's header: level 1, the default, is not written. */
const headingOf = (level: number) => (level === 1 ? '\\heading' : `\\heading(level: ${level})`);

export function headingChanges(source: string, from: number, to: number, level: number) {
    if (
        !Number.isInteger(level) ||
        level < 1 ||
        level > 6 ||
        from < 0 ||
        to < from ||
        to > source.length
    )
        throw Error('Invalid source heading selection.');
    const line = lineBounds(source, from, to);
    const text = source.slice(line.start, line.end);
    const existing = headingHeader(source, line.start, text, from);
    if (existing) {
        if (/--/.test(existing.options ?? '')) throw refusal('edits.element-caret');
        // Level 1 is the default: setting it removes the option.
        return optionChanges(
            existing.command,
            existing.options,
            level === 1 ? '' : String(level),
            'level',
        );
    }
    if (from === to && text.trim() !== '' && to !== source.length) {
        const paragraph = paragraphBounds(source, from);
        const body = source.slice(paragraph.start, paragraph.end);
        // An empty paragraph becomes a heading to type over.
        if (emptyParagraph(body))
            return ownParagraphChanges(
                paragraph.start,
                paragraph.end,
                `${headingOf(level)}{Heading}`,
            );
        if (!/[\\{}]/.test(body) && !/^[ \t]*--/m.test(body))
            return ownParagraphChanges(
                paragraph.start,
                paragraph.end,
                `${headingOf(level)}{${body.trim().replace(/\s*\r?\n\s*/g, ' ')}}`,
            );
    }
    if (from === to && to === source.length && text.trim() !== '') {
        return [{ from, to, insert: `\n${headingOf(level)}{Heading}\n` }];
    }
    if (from === to && text.trim() === '')
        return ownParagraphChanges(line.start, line.end, `${headingOf(level)}{Heading}`);
    const plain =
        from === line.start &&
        to === line.end &&
        text.trim() !== '' &&
        !/[\\{}\r\n]/.test(text) &&
        !/^[ \t]*--/.test(text);
    if (!plain) throw refusal('edits.heading-plain');
    return ownParagraphChanges(line.start, line.end, `${headingOf(level)}{${text.trim()}}`);
}

/**
 * Promotes (`step` -1) or demotes (+1) the heading whose header line or text holds the caret: its
 * `level:` (1, the default, unwritten) one up or down, within 1 to 6, as Ctrl+Alt+1 to 6 set it.
 */
export function headingStepChanges(source: string, from: number, to: number, step: -1 | 1) {
    if (from < 0 || to < from || to > source.length)
        throw Error('Invalid source heading selection.');
    const line = lineBounds(source, from, to);
    const existing = headingHeader(source, line.start, source.slice(line.start, line.end), from);
    if (!existing) throw refusal('edits.heading-caret');
    const written = /(?:^|,)\s*level\s*:\s*([^,]*)/.exec(existing.options ?? '');
    const level = written ? Number(written[1]!.trim()) : 1;
    // A level written as other than a whole number is changed in source.
    if (!Number.isInteger(level) || level < 1 || level > 6) throw refusal('edits.heading-level');
    if (level + step < 1 || level + step > 6)
        throw refusal(step < 0 ? 'edits.heading-top' : 'edits.heading-bottom');
    return headingChanges(source, from, to, level + step);
}

/**
 * Sets or clears (`style` empty) the `style:` option of the heading, list, item or figure whose
 * header holds the caret: `\heading(level: 2){…}` becomes `\heading(level: 2, style: appendix){…}`,
 * `\list(kind: numbered){` becomes `\list(kind: numbered, style: steps){`. The header is the
 * command with its options up to its body's `{`, on one line, its options holding no string,
 * parenthesis or comment; an item's header may follow other text on its line. Anything else is
 * edited in source.
 */
export function elementStyleChanges(source: string, from: number, to: number, style: string) {
    if (from < 0 || to < from || to > source.length)
        throw Error('Invalid source element selection.');
    if (
        style &&
        !/^(?:[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*\.)?[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*$/.test(
            style,
        )
    )
        throw refusal('edits.choose-named-style');
    const line = lineBounds(source, from, to);
    const text = source.slice(line.start, line.end);
    const headers = /\\(?:heading|list|item|figure)(?![A-Za-z0-9-])(?:\(([^(){}"\\\r\n]*)\))?\{/g;
    let header: RegExpExecArray | null = null;
    for (let found = headers.exec(text); found; found = headers.exec(text)) {
        const start = line.start + found.index;
        if (from >= start && to < start + found[0].length) header = found;
    }
    if (!header || /--/.test(header[1] ?? '')) throw refusal('edits.element-caret');
    // The header's command name ends where its options open or `(style: …)` is inserted.
    const command = line.start + header.index + /^\\[a-z]+/.exec(header[0])![0].length;
    return optionChanges(command, header[1], style);
}

/**
 * Sets or clears (`numbering` empty) the own `numbering:` of the list whose header holds the
 * caret (LANGUAGE §8): `\list(kind: numbered){` becomes `\list(kind: numbered, numbering:
 * roman){`. A style's name, or a format written as a string.
 */
export function listNumberingChanges(source: string, from: number, to: number, numbering: string) {
    if (from < 0 || to < from || to > source.length) throw Error('Invalid source list selection.');
    const spelled = /^(?:arabic|roman|upper-roman|alpha|upper-alpha|symbols|none)$/.test(numbering)
        ? numbering
        : numbering
          ? JSON.stringify(numbering)
          : '';
    if (spelled.startsWith('"') && !/\{n(?::[iIaA*])?\}/.test(numbering))
        throw refusal('edits.numbering-format', { n: '{n}', p: '{p}' });
    return listOptionChanges(source, from, to, 'numbering', spelled);
}

/**
 * Sets or clears (empty) a bulleted list's own `marker:` (a string of 1 to 15 bytes) or its
 * `marker-gap:` (zero or more, points unless it ends in `em`) in the header holding the caret
 * (LANGUAGE §6).
 */
export function listMarkerChanges(
    source: string,
    from: number,
    to: number,
    key: 'marker' | 'marker-gap',
    value: string,
) {
    if (from < 0 || to < from || to > source.length) throw Error('Invalid source list selection.');
    const trimmed = value.trim();
    if (key === 'marker' && new TextEncoder().encode(value).length > 15)
        throw refusal('edits.marker-length');
    const gap = /^(\d+(?:\.\d+)?)\s*(pt|em)?$/.exec(trimmed);
    if (key === 'marker-gap' && trimmed && !gap) throw refusal('edits.outline-marker-gap');
    const spelled = !trimmed
        ? ''
        : key === 'marker'
          ? JSON.stringify(value)
          : `${gap![1]}${gap![2] ?? 'pt'}`;
    return listOptionChanges(source, from, to, key, spelled);
}

function listOptionChanges(source: string, from: number, to: number, key: string, spelled: string) {
    const header = listHeader(source, from, to);
    // A list's kind says whether it is numbered (LANGUAGE "Lists"): numbering is a numbered
    // list's look, a marker a bulleted one's.
    const numbered = /(?:^|,)\s*kind\s*:\s*numbered\s*(?:,|$)/.test(header.options ?? '');
    if (spelled && key === 'numbering' && !numbered) throw refusal('edits.list-numbering-bulleted');
    if (spelled && key === 'marker' && numbered) throw refusal('edits.list-marker-numbered');
    return optionChanges(header.at, header.options, spelled, key);
}

/** The `\list(…){` header holding the caret: where its options go, and those it writes. */
function listHeader(source: string, from: number, to: number) {
    const line = lineBounds(source, from, to);
    const text = source.slice(line.start, line.end);
    const headers = /\\list(?![A-Za-z0-9-])(?:\(((?:[^(){}"\\\r\n]|"[^"\r\n]*")*)\))?\{/g;
    let header: RegExpExecArray | null = null;
    for (let found = headers.exec(text); found; found = headers.exec(text)) {
        const start = line.start + found.index;
        if (from >= start && to < start + found[0].length) header = found;
    }
    if (!header || /--/.test(header[1] ?? '')) throw refusal('edits.list-caret');
    return { at: line.start + header.index + '\\list'.length, options: header[1] };
}

/**
 * Sets or clears (`style` empty) the `style:` option of the object whose call starts at `at`
 * (its `\`): `\rectangle(x: 1in, …)` becomes `\rectangle(x: 1in, …, style: boxed)`. Its options
 * may span lines and hold records and calls; options holding a comment are edited in source.
 */
export function objectStyleChanges(source: string, at: number, style: string) {
    if (
        style &&
        !/^(?:[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*\.)?[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*$/.test(
            style,
        )
    )
        throw refusal('edits.choose-named-style');
    const name = /^\\[A-Za-z][A-Za-z0-9-]*/.exec(source.slice(at));
    if (!name) throw refusal('edits.object-not-written');
    const command = at + name[0].length;
    if (source[command] !== '(') return optionChanges(command, undefined, style);
    // The options run to the parenthesis closing the first one, past nested records and strings.
    let depth = 0,
        end = -1;
    for (let i = command; i < source.length && end < 0; ++i) {
        const c = source[i];
        if (c === '"') {
            for (++i; i < source.length && source[i] !== '"'; ++i) if (source[i] === '\\') ++i;
        } else if (c === '-' && source[i + 1] === '-') {
            throw refusal('edits.object-style-comment');
        } else if (c === '(' || c === '[') ++depth;
        else if ((c === ')' || c === ']') && --depth === 0) end = i;
    }
    if (end < 0) throw refusal('edits.object-not-written');
    return optionChanges(command, source.slice(command + 1, end), style);
}

// Sets or clears (`style` empty) the option `key` (by default `style`) in the options after a
// command's name ending at `command`; `options` is undefined when it has none.
function optionChanges(command: number, options: string | undefined, style: string, key = 'style') {
    if (options === undefined) {
        if (!style) return [];
        return [{ from: command, to: command, insert: `(${key}: ${style})` }];
    }
    const start = command + 1;
    const existing = new RegExp(`(^|,)(\\s*)${key}\\s*:\\s*("[^"]*"|[^,)\\s]*)\\s*(?=,|$)`).exec(
        options,
    );
    if (existing) {
        const valueStart = start + existing.index + existing[0].length - existing[3].length;
        if (style)
            return [{ from: valueStart, to: valueStart + existing[3].length, insert: style }];
        // Remove the option with one comma: its own leading one, else the one after it.
        const at = start + existing.index,
            end = at + existing[0].length;
        if (existing[1]) return [{ from: at, to: end, insert: '' }];
        if (!options.slice(existing[0].length).trim())
            return [{ from: command, to: start + options.length + 1, insert: '' }];
        const after = options.slice(existing[0].length).match(/^,\s*/)?.[0] ?? '';
        return [{ from: at, to: end + after.length, insert: '' }];
    }
    if (!style) return [];
    const close = start + options.length;
    return [
        {
            from: close,
            to: close,
            insert: options.trim() ? `, ${key}: ${style}` : `${key}: ${style}`,
        },
    ];
}
