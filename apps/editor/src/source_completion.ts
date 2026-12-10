// Source completion from the native command schema. Everything here reads declared
// data: the schema comes from a non-executing native query, so an untrusted document
// completes without running setup. The native parser owns the grammar; this only
// locates the caret well enough to offer a list, and inserts nothing on its own.

// One input of a \command: its type name, and a default unless it is required.
export type SchemaField = {
    name: string;
    type: string;
    required: boolean;
    default?: string;
    choices?: string[];
};

export type SchemaCommand = {
    name: string;
    subject?: string;
    takes: 'none' | 'inline' | 'blocks';
    returns: string; // inline, blocks, or value for a native value function
    inputs: SchemaField[];
};

export type CommandSchema = {
    commands: SchemaCommand[];
    problem?: { from: number; to: number; message: string };
};

export type CompletionOption = {
    label: string;
    detail: string;
    info: string;
    insert: string;
};

export type Completion = { from: number; to: number; options: CompletionOption[] };

export const emptySchema: CommandSchema = { commands: [] };

// A list refreshed under the caret keeps the option the user moved to, when it still exists.
export function retainedSelection(
    previous: (Completion & { selected: number }) | null,
    next: Completion,
) {
    const label = previous?.options[previous.selected]?.label;
    return Math.max(
        0,
        next.options.findIndex((option) => option.label === label),
    );
}

export function parseCommandSchema(text: string): CommandSchema {
    const value = JSON.parse(text) as CommandSchema;
    if (!value || !Array.isArray(value.commands)) throw Error('Malformed command schema');
    return value;
}

const lookback = 16384;
const callOpen =
    /\\([A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*(?:\.[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*)?)\(/g;

function fieldDetail(f: SchemaField) {
    const facts = [f.type];
    if (f.default !== undefined) facts.push(`default ${f.default}`);
    if (f.required) facts.push('required');
    return facts.join(' · ');
}

function commandDetail(c: SchemaCommand) {
    const named = c.inputs.filter((f) => f.name !== c.subject);
    const subject = c.subject ? `(${c.subject}${named.length ? ', …' : ''})` : '';
    const options = !c.subject && named.length ? `(${named.length} inputs)` : subject;
    return options + (c.takes === 'none' ? '' : '{body}');
}

// The source spelling of a String value: only `"` and `\` need escaping here.
type CallPosition =
    | { state: 'key'; prefix: string; used: Set<string> }
    | { state: 'value'; key: string; prefix: string; quote: number };

// Follows an option list forward from its opener. Null when the caret is outside it,
// inside attached Content, or inside a nested record.
function callPosition(text: string, open: number, pos: number): CallPosition | null {
    let depth = 1;
    let braces = 0;
    let quote = -1;
    let start = open + 1;
    const used = new Set<string>();
    const keyOf = (segment: string) => {
        const colon = segment.indexOf(':');
        return colon < 0 ? null : segment.slice(0, colon).trim();
    };
    for (let i = open + 1; i < pos; i++) {
        const c = text[i];
        if (quote >= 0) {
            if (c === '\\') i++;
            else if (c === '"') quote = -1;
        } else if (c === '"') quote = i;
        else if (braces > 0 || c === '{') braces += c === '{' ? 1 : c === '}' ? -1 : 0;
        else if (c === '(') depth++;
        else if (c === ')') {
            if (--depth === 0) return null;
        } else if (c === ',' && depth === 1) {
            const key = keyOf(text.slice(start, i));
            if (key) used.add(key);
            start = i + 1;
        }
    }
    if (depth !== 1 || braces !== 0) return null;
    const segment = text.slice(start, pos);
    const key = keyOf(segment);
    if (key === null) {
        if (quote >= 0) return null;
        return { state: 'key', prefix: segment.trimStart(), used };
    }
    const value = segment.slice(segment.indexOf(':') + 1);
    return { state: 'value', key, prefix: value.trimStart(), quote };
}

function completeOption(
    text: string,
    pos: number,
    schema: CommandSchema,
    open: number,
    name: string,
): Completion | null {
    const command = schema.commands.find((c) => c.name === name);
    if (!command) return null;
    const at = callPosition(text, open, pos);
    if (!at) return null;
    if (at.state === 'key') {
        if (!/^[A-Za-z0-9-]*$/.test(at.prefix)) return null;
        const options = command.inputs
            .filter((f) => !at.used.has(f.name) && f.name.startsWith(at.prefix))
            .map((f) => ({
                label: f.name,
                detail: fieldDetail(f),
                info: '',
                insert: `${f.name}: `,
            }));
        return options.length ? { from: pos - at.prefix.length, to: pos, options } : null;
    }
    const field = command.inputs.find((f) => f.name === at.key);
    if (!field) return null;
    const values = field.choices
        ? field.choices.map((v) => ({ label: v, insert: v }))
        : field.type === 'boolean'
          ? ['true', 'false'].map((v) => ({ label: v, insert: v }))
          : [];
    const from = at.quote >= 0 ? at.quote : pos - at.prefix.length;
    const typed = at.prefix.replace(/^"/, '');
    const options = values
        .filter((v) => v.label.startsWith(typed))
        .map((v) => ({ ...v, detail: field.name, info: '' }));
    if (!options.length) return null;
    // A closing quote already in the source belongs to the replaced value.
    const to = at.quote >= 0 && text[pos] === '"' ? pos + 1 : pos;
    return { from, to, options };
}

export function completeAt(text: string, pos: number, schema: CommandSchema): Completion | null {
    if (!schema.commands.length || pos < 0 || pos > text.length) return null;
    const begin = Math.max(0, pos - lookback);
    const before = text.slice(begin, pos);
    let last: RegExpExecArray | null = null;
    callOpen.lastIndex = 0;
    for (let m = callOpen.exec(before); m; m = callOpen.exec(before)) last = m;
    if (last) {
        const open = begin + last.index + last[0].length - 1;
        const inside = callPosition(text, open, pos);
        if (inside) return completeOption(text, pos, schema, open, last[1]);
    }
    const name = /\\([A-Za-z][A-Za-z0-9_.-]*)?$/.exec(before);
    if (!name) return null;
    // An escaped backslash is prose, not a command opener.
    const slashes = /\\*$/.exec(before.slice(0, name.index + 1))![0].length;
    if (slashes % 2 === 0) return null;
    const typed = name[1] ?? '';
    const options = schema.commands
        .filter((c) => c.name.startsWith(typed))
        .map((c) => ({
            label: c.name,
            detail: commandDetail(c),
            info: '',
            insert: c.name,
        }));
    return options.length ? { from: pos - typed.length, to: pos, options } : null;
}
