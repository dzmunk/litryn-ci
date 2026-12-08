// The names in scope from which a close one is offered for a name that names nothing, as
// `litryn compile` suggests it (src/close_name.h, cli/scope_names.c): the built-in commands and
// those the document and its libraries declare, a built-in command's options and the built-in
// colours (scope_names.ts, generated), a declared command's inputs, the styles and shared values
// the document declares; the search for the closest; and the commands that take an option written
// on one that does not.

/** Edits between two names (insertions, deletions, substitutions and swaps of two neighbours), or
 * Infinity beyond `most`. */
function distance(a: string, b: string, most: number) {
    if (Math.abs(a.length - b.length) > most) return Infinity;
    let twice: number[] = [];
    let row = Array.from({ length: b.length + 1 }, (_, i) => i);
    for (let i = 1; i <= a.length; ++i) {
        const next = [i];
        for (let j = 1; j <= b.length; ++j) {
            next[j] = Math.min(
                row[j]! + 1,
                next[j - 1]! + 1,
                row[j - 1]! + (a[i - 1] === b[j - 1] ? 0 : 1),
            );
            if (i > 1 && j > 1 && a[i - 1] === b[j - 2] && a[i - 2] === b[j - 1])
                next[j] = Math.min(next[j]!, twice[j - 2]! + 1);
        }
        twice = row;
        row = next;
    }
    return row[b.length]! <= most ? row[b.length]! : Infinity;
}

/** The current names closest to `name`, at most three, as src/close_name.h finds the closest:
 * one edit away for a short name, two for a longer one, letter case aside; the nearest first,
 * then the nearest in case, then in byte order. None when `name` is one of them. */
export function closeNames(name: string, names: readonly string[]) {
    const most = name.length <= 4 ? 1 : 2;
    const unique = [...new Set(names)];
    if (unique.includes(name) || !name.length || name.length > 64) return [];
    return unique
        .filter((n) => n.length && n.length <= 64)
        .map((n) => ({ n, d: distance(name.toLowerCase(), n.toLowerCase(), most) }))
        .filter(({ d }) => d !== Infinity)
        .map(({ n, d }) => ({ n, d, exact: distance(name, n, Infinity) }))
        .sort((a, b) => a.d - b.d || a.exact - b.exact || (a.n < b.n ? -1 : a.n > b.n ? 1 : 0))
        .slice(0, 3)
        .map(({ n }) => n);
}

/** A command the document or a library it uses declares, `qualifier.name` for a library's, and
 * the names of its inputs. */
export interface DeclaredCommand {
    name: string;
    options: readonly string[];
}

/** The declared commands a command schema lists (edits/completion.ts), with their inputs. */
export function declaredIn(schema: {
    commands: readonly { name: string; inputs: readonly { name: string }[] }[];
}): DeclaredCommand[] {
    return schema.commands.map((c) => ({ name: c.name, options: c.inputs.map((f) => f.name) }));
}

/** Letters, digits and hyphens between them (LANGUAGE §12 "Tokens"), from `at`: the end. */
export function nameEnd(text: string, at: number, qualified = false) {
    const word = /[A-Za-z0-9]/;
    if (!/[A-Za-z]/.test(text[at] ?? '')) return at;
    let end = at;
    while (
        end < text.length &&
        (word.test(text[end]!) ||
            (text[end] === '-' && word.test(text[end + 1] ?? '')) ||
            (qualified && text[end] === '.' && /[A-Za-z]/.test(text[end + 1] ?? '')))
    )
        ++end;
    return end;
}

/** The styles `\\style(name, …)` or `\\style(name: name, …)` declares. */
export function declaredStyles(text: string) {
    const names: string[] = [];
    for (const m of text.matchAll(/\\style\(\s*(?:name\s*:\s*)?([A-Za-z][A-Za-z0-9-]*)\s*[,)]/g))
        names.push(m[1]!);
    return names;
}

/** Each `name:` a `\\let(…)` writes at its own level. */
export function declaredValues(text: string) {
    const names: string[] = [];
    for (let at = text.indexOf('\\let('); at >= 0; at = text.indexOf('\\let(', at + 1)) {
        let p = at + 5;
        for (let depth = 1; p < text.length && depth; ) {
            const end = depth === 1 ? nameEnd(text, p) : p;
            if (end > p) {
                if (/^\s*:/.test(text.slice(end))) names.push(text.slice(p, end));
                p = end;
                continue;
            }
            const c = text[p++]!;
            if ('([{'.includes(c)) ++depth;
            else if (')]}'.includes(c)) --depth;
            else if (c === '"') {
                while (p < text.length && text[p] !== '"') p += text[p] === '\\' ? 2 : 1;
                ++p;
            }
        }
    }
    return names;
}

/** The command whose option group holds `at`: its name, or '' when none. */
export function optionOwner(text: string, at: number) {
    let depth = 0;
    for (let i = Math.min(at, text.length); i > 0; --i) {
        const c = text[i - 1]!;
        if (')]}'.includes(c)) ++depth;
        else if ('([{'.includes(c) && depth) --depth;
        else if (c === '(') {
            let begin = i - 1;
            while (begin > 0 && /[A-Za-z0-9.-]/.test(text[begin - 1]!)) --begin;
            return begin > 0 && text[begin - 1] === '\\' && begin < i - 1
                ? text.slice(begin, i - 1)
                : '';
        } else if ('[{'.includes(c)) return '';
    }
    return '';
}

/** Whether a bare name at `from` is the whole value of a paint option: `color:`, `fill:`,
 * `stroke:`, `paint:` or one ending `-color:`. */
export function paintValue(text: string, from: number) {
    const end = nameEnd(text, from);
    return (
        end > from &&
        /^\s*([,)}]|$)/.test(text.slice(end)) &&
        /(?:^|[^a-z-])(color|fill|stroke|paint|[a-z-]+-color)[ \t]*:[ \t]*$/.test(
            text.slice(0, from),
        )
    );
}

/** Renames of the name written at `from` (after its backslash when `called`) to each close name
 * in `scope`. */
export function renames(text: string, from: number, called: boolean, scope: readonly string[]) {
    const start = from + (called ? 1 : 0);
    if (called && text[from] !== '\\') return [];
    const end = nameEnd(text, start, called);
    if (end === start) return [];
    return closeNames(text.slice(start, end), scope).map((name) => ({
        kind: 'rename' as const,
        label: `Use ${called ? '\\' : ''}${name}`,
        change: { from: start, to: end, insert: name },
        caret: start + name.length,
    }));
}

/** The commands other than `owner` that take the option `name`, built-in ones (`options`, by
 * command) in byte order then declared ones, said as `litryn compile` says them: "`name` is an
 * option of `\\block`, `\\format` and `\\style`", at most three named. Empty when none does. */
export function optionTakers(
    name: string,
    owner: string,
    options: Readonly<Record<string, readonly string[]>>,
    declared: readonly DeclaredCommand[],
) {
    const takers = [
        ...Object.keys(options)
            .sort()
            .filter((command) => options[command]!.includes(name)),
        ...declared.filter((c) => c.options.includes(name)).map((c) => c.name),
    ].filter((command, i, all) => command !== owner && all.indexOf(command) === i);
    if (!takers.length) return '';
    const said = takers.slice(0, 3).map((command) => `\`\\${command}\``);
    const list =
        takers.length > 3
            ? `${said.join(', ')} and others`
            : said.length > 1
              ? `${said.slice(0, -1).join(', ')} and ${said[said.length - 1]}`
              : said[0];
    return `\`${name}\` is an option of ${list}`;
}
