// What an option takes, said where a value it refuses is written (LANGUAGE "Problems and their
// stand-ins"): the Expected of its value matrix row (docs/VALUE_MATRIX.md), as `litryn compile`
// says it (cli/scope_names.c). It reads only the source just before the value.
import { optionOwner } from './close_names';
import { commandContexts, optionTakes } from './option_takes';

/** The name written as `name:` directly before `at`, spaces between: its start and end. */
function optionBefore(text: string, at: number): [number, number] | undefined {
    const m = /([A-Za-z][A-Za-z0-9-]*)[ \t]*:\s*$/.exec(text.slice(Math.max(0, at - 96), at));
    if (!m) return undefined;
    const from = at - m[0].length;
    return [from, from + m[1]!.length];
}

/** The parenthesis opening the innermost group that holds `at`; -1 when a bracket or brace holds
 * it first, or nothing does. */
function groupOpen(text: string, at: number) {
    let depth = 0;
    for (let i = at; i > 0; --i) {
        const c = text[i - 1]!;
        if (')]}'.includes(c)) ++depth;
        else if ('([{'.includes(c) && depth) --depth;
        else if (c === '(') return i - 1;
        else if ('[{'.includes(c)) return -1;
    }
    return -1;
}

/** The value matrix row's Expected of `property` in the first context `command` reads its options
 * in. */
function takenBy(command: string, property: string) {
    for (const context of commandContexts[command] ?? []) {
        const said = optionTakes[context]?.[property];
        if (said !== undefined) return said;
    }
    return undefined;
}

/** What the option whose value is written at `at` takes, as `litryn compile` says it where it
 * refuses the value (cli/scope_names.c): "`space-before` takes a nonnegative Length, …", or
 * "`min` in `word-spacing` takes …" for a record's field. Empty when the value is written as no
 * `name:` option of a built-in command. */
export function optionTakesNote(text: string, at: number) {
    const names: string[] = [];
    let command = '';
    for (let from = at; !command; ) {
        const name = names.length < 4 ? optionBefore(text, from) : undefined;
        if (!name) return '';
        names.unshift(text.slice(name[0], name[1]));
        const open = groupOpen(text, name[0]);
        if (open < 0) return '';
        command = optionOwner(text, open + 1);
        from = open;
    }
    const whole = names.join('.');
    let said = takenBy(command, whole);
    if (said !== undefined)
        return names.length === 1
            ? `\`${whole}\` takes ${said}`
            : `\`${names[names.length - 1]}\` in \`${names.slice(0, -1).join('.')}\` takes ${said}`;
    said = names.length > 1 ? takenBy(command, names[0]!) : undefined;
    return said === undefined ? '' : `\`${names[0]}\` takes ${said}`;
}
