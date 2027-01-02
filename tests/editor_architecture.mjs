// The editor architecture checker (tools/editor_architecture.mjs): each rule fires on a small
// fixture tree, a clean tree has no offence, the baseline comparison reports growth, new
// offences and numbers that fell, and the real apps/editor/src equals its baseline.
// Usage: node tests/editor_architecture.mjs [worker] (the worker argument is unused).
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { compare, measure, nodeNames } from '../tools/editor_architecture.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const fixture = async (files) => {
    const src = temporaryDirectory('litryn-architecture-');
    try {
        for (const [name, text] of Object.entries(files)) {
            fs.mkdirSync(path.dirname(path.join(src, name)), { recursive: true });
            fs.writeFileSync(path.join(src, name), text);
        }
        return await measure(src);
    } finally {
        fs.rmSync(src, { recursive: true });
    }
};
const lines = (n) => Array.from({ length: n }, (_, k) => `export const v${k} = ${k};`).join('\n');
const body = (n) => Array.from({ length: n - 2 }, (_, k) => `    total += ${k};`).join('\n');

// A clean tree in the target layout.
assert.deepEqual(
    await fixture({
        'main.ts': `import { store } from './state/store';\nimport { button } from './ui/kit/button';\nimport { run } from './commands/registry';\ndocument.getElementById('app')!.append(button(store.name, run, 'kit.button'));\n`,
        'state/store.ts': `export const store = { name: 'a' };\n`,
        'state/preferences.ts': `export const read = () => localStorage.getItem('a');\n`,
        'commands/registry.ts': `import { undo } from '../core/session';\nexport const run = () => undo();\n`,
        'core/session.ts': `import { parse } from '../protocol';\nimport { change } from '../edits/text';\nexport const undo = () => change(parse());\n`,
        'protocol.ts': `export const parse = () => 1;\n`,
        'edits/text.ts': `export const change = (n: number) => n + 1;\n`,
        // The kit forwards the hook its caller writes as a literal; its classes are kit-<name>.
        'ui/kit/button.ts': `import './button.css';\nexport const button = (name: string, run: () => void, test?: string) => { const b = document.createElement('button'); if (test) b.dataset.test = test; b.textContent = name; b.onclick = run; b.querySelector('span'); return b; };\n`,
        'ui/kit/button.css': `.kit-button { padding: var(--s-2); }\n.kit-button__icon { color: var(--c-fg); }\n.kit-button--wide { width: 100%; }\n`,
        'ui/styles/tokens.css': `:root { --c-fg: #1b1c1f; --s-2: 4px; }\n`,
        // A dialog's catalogue carries bundled example files as data.
        'ui/dialogs/catalogue.ts': `import sample from '../../sample.litryn';\nexport const samples = [sample];\n`,
        'sample.litryn': `\\paginate\n`,
    }),
    {},
    'a clean tree offends nothing',
);

// Each rule fires.
const offences = await fixture({
    'core/upward.ts': `import { panel } from '../ui/panel';\nexport const up = () => panel();\n`,
    'ui/panel.ts': `export const panel = () => document.querySelector('#x');\n`,
    'state/onlegacy.ts': `import { old } from '../old';\nexport const s = () => old();\n`,
    'old.ts': `export const old = () => 1;\n`,
    'core/x.ts': `import { y } from './y';\nexport const x = (): number => y() + 1;\n`,
    'core/y.ts': `import { x } from './x';\nexport const y = (): number => (Math.random() > 2 ? x() : 0);\n`,
    'core/element.ts': `export const find = (e: Element) => e.querySelector('p');\n`,
    'ui/storage.ts': `export const s = () => localStorage.getItem('k');\n`,
    'ui/writer.ts': `declare const writers: { session: { set(v: number): void } };\nexport const w = () => writers.session.set(1);\n`,
    'ui/hook.ts': `export const h = (e: HTMLElement, name: string) => { e.dataset.test = name; return { test: name }; };\n`,
    'ui/tip.ts': `export const t = (e: HTMLElement) => { e.title = 'Why'; document.title = 'Page'; };\n`,
    'ui/markup.ts': `export const m = (e: HTMLElement) => { e.innerHTML = '<b></b>'; };\n`,
    // A hook forwarded from the field of a spec or a table that holds it as a literal.
    'ui/forward.ts': `export const f = (spec?: { menuTest?: string; test?: string }) => [{ test: spec?.menuTest }, { test: spec?.test }];\n`,
    'ui/kit/kitdeps.ts': `import { state } from '../../state/value';\nexport const k = () => state;\n`,
    'state/value.ts': `export const state = 1;\n`,
    'misplaced/thing.ts': `export const t = 1;\n`,
    'long.ts': lines(401) + '\n',
    'function.ts': `export function f() {\n    let total = 0;\n${body(61)}\n    return total;\n}\n`,
    'ui/kit/field.css': `.kit-field { color: #fff; margin: 3px; }\n.field { padding: 0; }\n`,
    'ui/kit/field.lazy.css': `.kit-field[data-x] .kit-field__box { opacity: 0.5; }\n.box { padding: 0; }\n`,
});
assert.deepEqual(offences, {
    'core/upward.ts': { layer: 1 },
    'ui/panel.ts': { dom: 1 },
    'state/onlegacy.ts': { layer: 1 },
    'core/x.ts': { cycle: 1 },
    'core/y.ts': { cycle: 1 },
    'core/element.ts': { dom: 1 },
    'ui/storage.ts': { storage: 1 },
    'ui/writer.ts': { writers: 1 },
    'ui/hook.ts': { hooks: 2 },
    'ui/tip.ts': { tips: 1 },
    'ui/markup.ts': { dom: 1 },
    'ui/kit/kitdeps.ts': { layer: 1 },
    'misplaced/thing.ts': { layer: 1 },
    'long.ts': { lines: 401 },
    'function.ts': { function: 63 },
    'ui/kit/field.css': { colours: 1, pixels: 1, selectors: 1 },
    'ui/kit/field.lazy.css': { selectors: 1 },
});

// The baseline comparison: equal passes; growth, a new offender and a fall each fail.
const base = { 'a.ts': { lines: 500, dom: 3 } };
assert.deepEqual(compare({ 'a.ts': { lines: 500, dom: 3 } }, base), []);
assert.deepEqual(compare({ 'a.ts': { lines: 501, dom: 3 } }, base), [
    'a.ts: lines grew from 500 to 501',
]);
assert.deepEqual(compare({ 'a.ts': { lines: 500, dom: 3 }, 'b.ts': { dom: 1 } }, base), [
    'b.ts: new offence dom 1',
]);
assert.deepEqual(compare({ 'a.ts': { lines: 500, dom: 3, cycle: 2 } }, base), [
    'a.ts: new offence cycle 2',
]);
assert.deepEqual(compare({ 'a.ts': { lines: 450 } }, base), [
    'a.ts: lines fell from 500 to 450; lower the baseline',
    'a.ts: dom fell from 3 to 0; lower the baseline',
]);

// A file the browser engine runs too imports the Buffer it uses.
const host = path.join(temporaryDirectory('litryn-host-'), 'host');
fs.mkdirSync(host);
fs.writeFileSync(path.join(host, 'bare.mjs'), 'export const a = Buffer.alloc(1);\n');
fs.writeFileSync(
    path.join(host, 'own.mjs'),
    "import { Buffer } from 'buffer';\nexport const a = Buffer.alloc(1);\n",
);
fs.writeFileSync(path.join(host, 'none.mjs'), 'export const a = new ArrayBuffer(1);\n');
assert.deepEqual(nodeNames([host]), ['host/bare.mjs: uses Buffer without importing it']);

// The system's dark preference applies exactly the explicit dark theme: every colour token is
// written once, for both, and a chosen theme sets the colour scheme alone.
const tokens = fs.readFileSync(path.join(root, 'apps/editor/src/ui/styles/tokens.css'), 'utf8');
const names = [...tokens.matchAll(/^ +(--[ckx]-[\w-]+):/gm)].map(([, name]) => name);
assert(names.length > 0);
assert.deepEqual(names, [...new Set(names)], 'each colour token is written once');
for (const theme of ['light', 'dark'])
    assert.match(
        tokens,
        new RegExp(`:root\\[data-theme='${theme}'\\] \\{\\s*color-scheme: ${theme};\\s*\\}`),
        `the ${theme} theme sets the colour scheme alone`,
    );

// The editor's own code equals its baseline.
execFileSync(process.execPath, [path.join(root, 'tools/editor_architecture.mjs')], {
    stdio: 'inherit',
});
console.log('editor architecture checker: rules, baseline comparison and the app');
