// Native \heading needs no document setup. Input is the source projection (BOM
// excluded by the native mapper). Each change is one CodeMirror transaction on
// the existing native source queue; a heading always occupies its own line.
const headerPattern = /^[ \t]*\\heading\(level: ?([1-6])(?![0-9])/;

function lineBounds(source: string, from: number, to: number) {
    const start = source.lastIndexOf('\n', from - 1) + 1;
    let end = source.indexOf('\n', to);
    if (end < 0) end = source.length;
    if (end > start && source[end - 1] === '\r') --end;
    return { start, end };
}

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
    const header = headerPattern.exec(text);
    if (header) {
        const digit = line.start + header[0].length - 1;
        if (from <= line.start + header[0].length && to <= line.start + header[0].length)
            return [{ from: digit, to: digit + 1, insert: String(level) }];
        throw Error(
            'Put the caret in the heading header to change its level; edit its body as text.',
        );
    }
    if (from === to && to === source.length && text.trim() !== '') {
        const separator = source.endsWith('\n') ? '\n' : '\n\n';
        return [{ from, to, insert: `${separator}\\heading(level: ${level}){Heading}\n` }];
    }
    if (from === to && text.trim() === '')
        return [{ from, to, insert: `\\heading(level: ${level}){Heading}` }];
    const plain =
        from === line.start &&
        to === line.end &&
        text.trim() !== '' &&
        !/[\\{}\r\n]/.test(text) &&
        !/^[ \t]*--/.test(text);
    if (!plain)
        throw Error(
            'Select one whole plain-text line to make it a heading, put the caret on an empty line, or edit the structure in source.',
        );
    return [{ from, to, insert: `\\heading(level: ${level}){${text.trim()}}` }];
}

/**
 * Sets or clears (`style` empty) the `style:` option of the heading, list or item whose header
 * holds the caret: `\heading(level: 2){…}` becomes `\heading(level: 2, style: appendix){…}`,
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
        throw Error('Choose a named style.');
    const line = lineBounds(source, from, to);
    const text = source.slice(line.start, line.end);
    const headers = /\\(?:heading|list|item)(?![A-Za-z0-9-])(?:\(([^(){}"\\\r\n]*)\))?\{/g;
    let header: RegExpExecArray | null = null;
    for (let found = headers.exec(text); found; found = headers.exec(text)) {
        const start = line.start + found.index;
        if (from >= start && to < start + found[0].length) header = found;
    }
    if (!header || /--/.test(header[1] ?? ''))
        throw Error('Put the source caret in a heading, list or item header to choose its style.');
    // The header's command name ends where its options open or `(style: …)` is inserted.
    const command = line.start + header.index + /^\\[a-z]+/.exec(header[0])![0].length;
    return optionChanges(command, header[1], style);
}

/**
 * Sets or clears (`numbering` empty) the own `numbering:` of the list whose header holds the
 * caret (LANGUAGE_12 §8): `\list(kind: numbered){` becomes `\list(kind: numbered, numbering:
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
        throw Error('A numbering format holds {n}, as "({n})" or "{p}{n:a}".');
    return listOptionChanges(source, from, to, 'numbering', spelled);
}

/**
 * Sets or clears (empty) a bulleted list's own `marker:` (a string of 1 to 15 bytes) or its
 * `marker-gap:` (points, zero or more) in the header holding the caret (LANGUAGE_12 §6).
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
        throw Error('A marker is at most 15 bytes.');
    if (key === 'marker-gap' && trimmed && !/^\d+(?:\.\d+)?$/.test(trimmed))
        throw Error('Enter a marker gap in points, zero or more.');
    const spelled = !trimmed ? '' : key === 'marker' ? JSON.stringify(value) : `${trimmed}pt`;
    return listOptionChanges(source, from, to, key, spelled);
}

function listOptionChanges(source: string, from: number, to: number, key: string, spelled: string) {
    const line = lineBounds(source, from, to);
    const text = source.slice(line.start, line.end);
    const headers = /\\list(?![A-Za-z0-9-])(?:\(((?:[^(){}"\\\r\n]|"[^"\r\n]*")*)\))?\{/g;
    let header: RegExpExecArray | null = null;
    for (let found = headers.exec(text); found; found = headers.exec(text)) {
        const start = line.start + found.index;
        if (from >= start && to < start + found[0].length) header = found;
    }
    if (!header || /--/.test(header[1] ?? ''))
        throw Error('Put the source caret in a list header to set its options.');
    return optionChanges(line.start + header.index + '\\list'.length, header[1], spelled, key);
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
        throw Error('Choose a named style.');
    const name = /^\\[A-Za-z][A-Za-z0-9-]*/.exec(source.slice(at));
    if (!name) throw Error('Select an object written in this source to choose its style.');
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
            throw Error('Its options hold a comment: edit its style in Source.');
        } else if (c === '(' || c === '[') ++depth;
        else if ((c === ')' || c === ']') && --depth === 0) end = i;
    }
    if (end < 0) throw Error('Select an object written in this source to choose its style.');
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
