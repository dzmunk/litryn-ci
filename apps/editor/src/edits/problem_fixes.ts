// The quick fixes a problem's mark and its Problems row offer (LANGUAGE "Problems and their
// stand-ins"): each is one change to the source, one Undo step. A call to no command is removed
// keeping its text, or renamed to a close current name, in text or in a value; an option its
// command does not take is removed, or renamed to a close one of its options, and with none close
// the row says which commands take it; a style, a shared value or a paint naming nothing (a paint
// option's bare name), and a name maths has not, are renamed to a close one; a reference asking
// for the number of an unnumbered target numbers that target, numbers every one of its kind (its
// `for:` style), or shows its title instead; one asking for the title of a target with none shows
// its page instead; an inline format with nothing in its braces is removed. Close names come from the names in scope alone, as `litryn compile` suggests
// them (src/close_name.h, cli/scope_names.c): the built-in commands and the commands the document
// and its libraries declare, a built-in command's options and a declared one's inputs, the styles
// and shared values the document declares, the built-in colours, the names maths knows.
import { mathNames } from './math_names';
import { builtInColours, builtInCommands, commandOptions } from './scope_names';
import { optionTakesNote } from './option_note';
import {
    closeNames,
    declaredStyles,
    declaredValues,
    nameEnd,
    optionOwner,
    optionTakers,
    paintValue,
    renames,
    type DeclaredCommand,
} from './close_names';
import type { Problem } from '../protocol';

/** A call to no command (2000 + LITRYN_SEMANTIC_UNKNOWN_COMMAND). */
export const UNKNOWN_COMMAND = 2005;
/** An option the command does not take (3000 + LITRYN_PUBLISHING_HINT_OPTION_UNKNOWN). */
export const UNKNOWN_OPTION = 3018;
/** A `\\ref` asking for the number of a target with none (2000 +
 * LITRYN_SEMANTIC_UNNUMBERED_TARGET). */
export const UNNUMBERED_TARGET = 2006;
/** A `\\ref(show: title)` to a target with none (2000 + LITRYN_SEMANTIC_UNTITLED_TARGET). */
export const UNTITLED_TARGET = 2007;

/** An inline format with nothing in its braces, `\\emph{}` (4000 +
 * LITRYN_PUBLISHING_WARNING_EMPTY_BODY): the warning stands at the whole command. */
export const EMPTY_BODY = 4600;
/** A name maths has not (3000 + LITRYN_PUBLISHING_HINT_MATH_NAME). */
export const MATH_NAME = 3150;
/** A call in a value to no command (3000 + LITRYN_PUBLISHING_HINT_COMMAND_UNKNOWN). */
export const UNKNOWN_COMMAND_VALUE = 3036;
/** A name in arithmetic no `\\let` declares (3000 + LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN). */
export const UNKNOWN_VALUE = 3029;
/** A style no `\\style` declares (3000 + LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN). */
export const UNKNOWN_STYLE = 3170;
/** A value of a kind its option refuses (3000 + LITRYN_PUBLISHING_HINT_VALUE_KIND): at a paint
 * option's bare name, one naming no paint. */
export const VALUE_KIND = 3035;
/** An em or percentage with nothing to resolve it against (3000 +
 * LITRYN_PUBLISHING_HINT_VALUE_CONTEXT). */
export const VALUE_CONTEXT = 3034;

/** What a fix does, one word for each: a key the views carry (`data-test-key`). */
export type FixKind =
    | 'remove-command'
    | 'remove'
    | 'rename'
    | 'remove-option'
    | 'number-one'
    | 'number-all'
    | 'show-title'
    | 'show-page';

type ProblemFix = {
    kind: FixKind;
    label: string;
    change: { from: number; to: number; insert: string };
    /** Where the caret goes after the change. */
    caret: number;
};

const nameChar = /[A-Za-z0-9.-]/;

/** The end of the group opening at `at` (`(`, `[` or `{`), past its closer; strings and escapes
 * are skipped. -1 when it does not close. */
function groupEnd(text: string, at: number): number {
    const closers: string[] = [];
    let quoted = false;
    for (let i = at; i < text.length; ++i) {
        const c = text[i]!;
        if (c === '\\') {
            ++i;
            continue;
        }
        if (quoted) {
            if (c === '"') quoted = false;
            continue;
        }
        if (c === '"' && closers.at(-1) !== '}') quoted = true;
        else if (c === '(') closers.push(')');
        else if (c === '[') closers.push(']');
        else if (c === '{') closers.push('}');
        else if (c === closers.at(-1)) {
            closers.pop();
            if (!closers.length) return i + 1;
        }
    }
    return -1;
}

/** A call written at `from`: its name's range, and its body's text when it has one. */
function call(text: string, from: number) {
    if (text[from] !== '\\') return null;
    let end = from + 1;
    while (end < text.length && nameChar.test(text[end]!)) ++end;
    if (end === from + 1) return null;
    const name = { from: from + 1, to: end };
    let at = end;
    if (text[at] === '(') {
        at = groupEnd(text, at);
        if (at < 0) return null;
    }
    if (text[at] !== '{') return { name, end: at, body: '' };
    const close = groupEnd(text, at);
    if (close < 0) return null;
    return { name, end: close, body: text.slice(at + 1, close - 1) };
}

/** The option `name: value` at `from`, removed with its separator; the parentheses go with the
 * only option. */
function removeOption(text: string, from: number): ProblemFix | null {
    let end = from;
    for (; end < text.length; ++end) {
        const c = text[end]!;
        if (c === ',' || c === ')') break;
        if (c === '(' || c === '[' || c === '{' || c === '"') {
            const close = c === '"' ? text.indexOf('"', end + 1) + 1 : groupEnd(text, end);
            if (close <= 0) return null;
            end = close - 1;
        }
    }
    if (end >= text.length) return null;
    let before = from;
    while (before > 0 && /\s/.test(text[before - 1]!)) --before;
    let change;
    if (text[end] === ',') {
        let after = end + 1;
        while (after < text.length && /[ \t]/.test(text[after]!)) ++after;
        change = { from, to: after, insert: '' };
    } else if (text[before - 1] === ',') change = { from: before - 1, to: end, insert: '' };
    else if (text[before - 1] === '(') change = { from: before - 1, to: end + 1, insert: '' };
    else return null;
    return { kind: 'remove-option', label: 'Remove the option', change, caret: change.from };
}

/** In the option group `[from, end)` (its parentheses included), `key: value` set to `value`:
 * the value written replaced, or the option added before the closer. */
function setOption(text: string, from: number, end: number, key: string, value: string) {
    const written = new RegExp(`[(,]\\s*${key}\\s*:\\s*([A-Za-z-]+)`).exec(text.slice(from, end));
    return written
        ? {
              from: from + written.index + written[0].length - written[1]!.length,
              to: from + written.index + written[0].length,
              insert: value,
          }
        : { from: end - 1, to: end - 1, insert: `, ${key}: ${value}` };
}

/** The reference written at `from`: its options' range and its target's id. */
function reference(text: string, from: number) {
    if (!text.startsWith('\\ref(', from)) return null;
    const end = groupEnd(text, from + 4);
    if (end < 0) return null;
    const target = /^\(\s*(?:to\s*:\s*)?([A-Za-z][A-Za-z0-9.-]*)/.exec(text.slice(from + 4, end));
    return { options: from + 4, end, target: target?.[1] ?? '' };
}

/** A reference at `from` set to show `what` of its target. */
function show(text: string, from: number, what: 'title' | 'page'): ProblemFix | null {
    const ref = reference(text, from);
    if (!ref) return null;
    const change = setOption(text, ref.options, ref.end, 'show', what);
    return {
        kind: what === 'title' ? 'show-title' : 'show-page',
        label: `Show its ${what} instead`,
        change,
        caret: change.from + change.insert.length,
    };
}

/** The numbered element whose id is `id`: its command, its options' range and its heading level. */
function target(text: string, id: string) {
    if (!id) return null;
    const escaped = id.replace(/[.-]/g, '\\$&');
    const at = new RegExp(
        `\\\\(heading|equation|figure|table)\\(\\s*(?:id\\s*:\\s*)?${escaped}\\s*[,)]`,
    ).exec(text);
    if (!at) return null;
    const options = at.index + 1 + at[1]!.length;
    const end = groupEnd(text, options);
    if (end < 0) return null;
    const level = /[(,]\s*level\s*:\s*(\d+)/.exec(text.slice(options, end));
    return { command: at[1]!, options, end, level: level ? Number(level[1]) : 1 };
}

/** The fixes of a reference asking for the number of an unnumbered target: number that target,
 * number every one of its kind through its `for:` style (a heading's at its level), or show its
 * title instead (an equation has none). */
function numberTarget(text: string, from: number): ProblemFix[] {
    const ref = reference(text, from);
    if (!ref) return [];
    const fixes: ProblemFix[] = [];
    const found = target(text, ref.target);
    if (found) {
        // The caret stays at the reference, past any change written before it.
        const at = (change: ProblemFix['change']) =>
            change.to <= from ? from + change.insert.length - (change.to - change.from) : from;
        const own = setOption(text, found.options, found.end, 'numbering', 'arabic');
        fixes.push({ kind: 'number-one', label: 'Number this one', change: own, caret: at(own) });
        const selector =
            found.command === 'heading' ? `\\heading(level: ${found.level})` : `\\${found.command}`;
        const escaped = selector.replace(/[\\()]/g, '\\$&').replace(/ /g, '\\s*');
        const style = new RegExp(`\\\\style\\(\\s*for\\s*:\\s*${escaped}\\s*[,)]`).exec(text);
        const styleEnd = style ? groupEnd(text, style.index + '\\style'.length) : -1;
        const change =
            style && styleEnd > 0
                ? setOption(text, style.index + '\\style'.length, styleEnd, 'numbering', 'arabic')
                : { from: 0, to: 0, insert: `\\style(for: ${selector}, numbering: arabic)\n` };
        fixes.push({
            kind: 'number-all',
            label: `Number all ${found.command === 'heading' ? `level ${found.level} headings` : `${found.command}s`}`,
            change,
            caret: at(change),
        });
    }
    if (found?.command !== 'equation') {
        const title = show(text, from, 'title');
        if (title) fixes.push(title);
    }
    return fixes;
}

/** The options the command `owner` takes: a built-in one's, or a declared one's inputs. */
function ownerOptions(owner: string, declared: readonly DeclaredCommand[]) {
    return commandOptions[owner] ?? declared.find((c) => c.name === owner)?.options ?? [];
}

/** For a value its option refuses, what the option takes (optionTakesNote); empty for another
 * problem. Reads only the source just before the value. */
export function valueNote(text: string, problem: Problem) {
    return (problem.code === VALUE_KIND || problem.code === VALUE_CONTEXT) &&
        problem.from >= 0 &&
        problem.from <= text.length
        ? optionTakesNote(text, problem.from)
        : '';
}

/** What a Problems row says after `problem`'s text, as `litryn compile` says it: for an option its
 * command does not take and no close one renames, the commands that take it; for a value its
 * option refuses that no close name renames, what the option takes. */
export function problemNote(text: string, problem: Problem, declared: readonly DeclaredCommand[]) {
    if (problem.from < 0 || problem.to > text.length) return '';
    if (problem.code === VALUE_KIND || problem.code === VALUE_CONTEXT) {
        const renamed = namedNothing(
            text,
            problem,
            declared.map((c) => c.name),
        );
        return renamed?.length ? '' : optionTakesNote(text, problem.from);
    }
    if (problem.code !== UNKNOWN_OPTION) return '';
    const owner = optionOwner(text, problem.from);
    const end = nameEnd(text, problem.from);
    if (end === problem.from) return '';
    if (renames(text, problem.from, false, ownerOptions(owner, declared)).length) return '';
    return optionTakers(text.slice(problem.from, end), owner, commandOptions, declared);
}

/** The renames of a style, a shared value, a paint or a call in a value that names nothing;
 * undefined for another problem. */
function namedNothing(text: string, problem: Problem, names: readonly string[]) {
    if (problem.code === UNKNOWN_STYLE)
        return renames(text, problem.from, false, declaredStyles(text));
    if (problem.code === UNKNOWN_VALUE)
        return renames(text, problem.from, false, declaredValues(text));
    // A call in a value to no command: `color: \tnit(black, 50%)`.
    if (problem.code === VALUE_KIND && text[problem.from] === '\\')
        return renames(text, problem.from, true, [...builtInCommands, ...names]);
    if (problem.code === VALUE_KIND && paintValue(text, problem.from))
        return renames(text, problem.from, false, [...declaredValues(text), ...builtInColours]);
    if (problem.code === UNKNOWN_COMMAND_VALUE)
        return renames(text, problem.from, true, [...builtInCommands, ...names]);
    return undefined;
}

/** An inline format with nothing in its braces, removed whole. */
function removeEmpty(text: string, problem: Problem): ProblemFix[] {
    if (problem.to <= problem.from || text[problem.from] !== '\\') return [];
    const change = { from: problem.from, to: problem.to, insert: '' };
    return [{ kind: 'remove', label: 'Remove', change, caret: problem.from }];
}

/** The fixes `problem` offers in `text`, given the commands the document and its libraries
 * declare. */
export function problemFixes(
    text: string,
    problem: Problem,
    declared: readonly DeclaredCommand[],
): ProblemFix[] {
    const names = declared.map((c) => c.name);
    if (problem.from < 0 || problem.to > text.length || problem.from > problem.to) return [];
    if (problem.code === UNNUMBERED_TARGET) return numberTarget(text, problem.from);
    if (problem.code === EMPTY_BODY) return removeEmpty(text, problem);
    if (problem.code === UNTITLED_TARGET) {
        const fix = show(text, problem.from, 'page');
        return fix ? [fix] : [];
    }
    if (problem.code === UNKNOWN_OPTION) {
        const fix = removeOption(text, problem.from);
        const options = ownerOptions(optionOwner(text, problem.from), declared);
        return [...(fix ? [fix] : []), ...renames(text, problem.from, false, options)];
    }
    if (problem.code === MATH_NAME) {
        // The problem stands at the name, `\\name`; a close one replaces it, letters only.
        let end = problem.from + 1;
        while (end < text.length && /[A-Za-z]/.test(text[end]!)) ++end;
        if (text[problem.from] !== '\\' || end === problem.from + 1) return [];
        return closeNames(text.slice(problem.from + 1, end), mathNames).map((name) => ({
            kind: 'rename',
            label: `Use \\${name}`,
            change: { from: problem.from + 1, to: end, insert: name },
            caret: problem.from + 1 + name.length,
        }));
    }
    const renamed = namedNothing(text, problem, names);
    if (renamed) return renamed;
    if (problem.code !== UNKNOWN_COMMAND) return [];
    const found = call(text, problem.from);
    if (!found) return [];
    const written = text.slice(found.name.from, found.name.to);
    const fixes: ProblemFix[] = [
        {
            kind: 'remove-command',
            label: found.body ? 'Remove the command and keep its text' : 'Remove the command',
            change: { from: problem.from, to: found.end, insert: found.body },
            caret: problem.from + found.body.length,
        },
    ];
    for (const name of closeNames(written, [...builtInCommands, ...names]))
        fixes.push({
            kind: 'rename',
            label: `Use \\${name}`,
            change: { from: found.name.from, to: found.name.to, insert: name },
            caret: found.name.from + name.length,
        });
    return fixes;
}

/** The UTF-16 offset in `text` of the UTF-8 byte offset `byte` (the page's source ranges). */
export function utf16Offset(text: string, byte: number) {
    let bytes = 0,
        i = 0;
    while (i < text.length && bytes < byte) {
        const point = text.codePointAt(i)!;
        bytes += point < 0x80 ? 1 : point < 0x800 ? 2 : point < 0x10000 ? 3 : 4;
        i += point > 0xffff ? 2 : 1;
    }
    return i;
}
