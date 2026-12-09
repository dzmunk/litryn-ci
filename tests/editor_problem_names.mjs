// The source pane's tooltip states what `litryn compile` states. Every graph hint in
// src/publishing.h has its code in `problemNames`, with the same text as
// litryn_publishing_hint_message, so a new hint cannot fall through to another problem's name.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';

const header = await fs.readFile('src/publishing.h', 'utf8');
const implementation = await fs.readFile('src/publishing.c', 'utf8');
const editor = await fs.readFile('apps/editor/src/source_editor.ts', 'utf8');

const base = Number(/LITRYN_PUBLISHING_HINT_PROBLEM_BASE (\d+)u/.exec(header)[1]);
const declared = /typedef enum litryn_publishing_hint\s*\{([^}]*)\}/.exec(header)[1];
// Each hint's value: one past the one before, or its own written `= N`.
const hints = [];
let next = 0;
for (const m of declared.matchAll(/LITRYN_PUBLISHING_HINT_([A-Z_]+)(?:\s*=\s*(\d+))?/g)) {
    next = m[2] === undefined ? next : Number(m[2]);
    hints.push({ hint: m[1], value: next++ });
}
assert.equal(hints[0].hint, 'NONE');

const body = implementation.slice(
    implementation.indexOf('const char *litryn_publishing_hint_message('),
    implementation.indexOf('/* A removed spelling: located, explained, never interpreted. */'),
);
const messages = new Map();
for (const [, name, literal] of body.matchAll(
    /case LITRYN_PUBLISHING_HINT_([A-Z_]+):\s*return ((?:"(?:[^"\\]|\\.)*"\s*)+);/g,
))
    messages.set(
        name,
        [...literal.matchAll(/"((?:[^"\\]|\\.)*)"/g)].map((m) => JSON.parse(`"${m[1]}"`)).join(''),
    );

const table = /const problemNames: Record<number, string> = (\{[\s\S]*?\n {4}\});/.exec(editor)[1];
const names = new Function(`return ${table}`)();

for (const { hint, value } of hints) {
    if (hint === 'NONE') continue;
    const code = base + value,
        message = messages.get(hint);
    assert(message, `${hint} has a message`);
    assert.equal(
        names[code],
        message[0].toUpperCase() + message.slice(1),
        `problem ${code} (${hint}) names its own hint`,
    );
}
const warningBase = Number(/LITRYN_PUBLISHING_WARNING_BASE (\d+)u/.exec(header)[1]);
assert.equal(
    Object.keys(names).filter((code) => Number(code) >= base && Number(code) < warningBase).length,
    hints.length - 1,
    'no stale hint code',
);
// Warnings (LANGUAGE_12 §12) name themselves as litryn_publishing_warning_message says.
const kinds = /typedef enum litryn_publishing_warning_kind\s*\{([^}]*)\}/.exec(header)[1];
const warningBody = implementation.slice(
    implementation.indexOf('const char *litryn_publishing_warning_message('),
    implementation.indexOf('const char *litryn_publishing_hint_message('),
);
let kind = 0;
let warnings = 0;
for (const m of kinds.matchAll(/LITRYN_PUBLISHING_WARNING_([A-Z_]+)(?:\s*=\s*(\d+))?/g)) {
    kind = m[2] === undefined ? kind + 1 : Number(m[2]);
    const literal = new RegExp(
        `case LITRYN_PUBLISHING_WARNING_${m[1]}:\\s*return ((?:"(?:[^"\\\\]|\\\\.)*"\\s*)+);`,
    ).exec(warningBody)[1];
    const message = [...literal.matchAll(/"((?:[^"\\]|\\.)*)"/g)]
        .map((part) => JSON.parse(`"${part[1]}"`))
        .join('');
    assert.equal(
        names[warningBase + kind],
        message[0].toUpperCase() + message.slice(1),
        `warning ${warningBase + kind} (${m[1]}) names itself`,
    );
    ++warnings;
}
assert.equal(
    Object.keys(names).filter((code) => Number(code) >= warningBase).length,
    warnings,
    'no stale warning code',
);
console.log(`PASS source pane problem names: ${hints.length - 1} graph hints match litryn compile`);
