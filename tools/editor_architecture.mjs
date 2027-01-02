// The editor app's architecture rules (docs/EDITOR_APP.md, Enforcement) over
// apps/editor/src: import direction between layers and no cycles, DOM lookups only where the
// rules allow them, module and function sizes, store writers and browser storage in their one
// place, literal test hooks, and design tokens as the only colours and pixel lengths.
//
// Today's code breaks several rules. apps/editor/architecture-baseline.json records each
// offending file's numbers; the check fails when a number grows, when a file offends that the
// baseline does not list, or when a number falls while the baseline still holds the old one, so
// the baseline always equals the code and only ever falls.
//
//   node tools/editor_architecture.mjs           check apps/editor/src against the baseline
//   node tools/editor_architecture.mjs --write   write the baseline from the code and print what
//                                                changed (a reviewed raise, e.g. at stacking)
//
// The import graph comes from esbuild's metafile (type-only imports are erased, so every edge is
// a value import); functions from the TypeScript parser bundled with the pinned Prettier.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const modules = path.join(root, 'apps/editor/node_modules');
const { build } = await import(pathToFileURL(path.join(modules, 'esbuild/lib/main.js')).href);
const { parsers } = await import(
    pathToFileURL(path.join(modules, 'prettier/plugins/typescript.mjs')).href
);

export const LIMITS = { lines: 400, function: 60 };
// The wire layer stays at the top of src/ (tools/editor_protocol.py reads protocol.ts by path).
export const WIRE = new Set([
    'protocol.ts',
    'replies.ts',
    'transport.ts',
    'request_records.ts',
    'deadline.ts',
    'source_delta.ts',
    'publication.ts',
    'section_bytes.ts',
    'section_head.ts',
    'section_units.ts',
    'section_ranges.ts',
    'sha256.ts',
    'exchange.ts',
    'publication_observation.ts',
    'native_bridge.ts',
    'inspection_reader.ts',
]);
// Modules exempt from the size limits, each with its reason.
export const SIZE_EXEMPT = {
    'protocol.ts': 'the wire layer, generated against protocol/editor_app.json',
    'ui/dialogs/example_catalogue.ts':
        'the example catalogue: imports and one literal array, no functions',
    'messages/catalogue.ts':
        'the message catalogue, generated from apps/editor/messages by tools/catalogue.py',
};
// The icon sprite is the one module that writes markup.
export const MARKUP = new Set(['icons.ts', 'ui/kit/icons.ts']);
// Value imports each layer may make (besides its own layer). `package` is node_modules.
export const ALLOWED = {
    root: '*',
    legacy: '*',
    testing: '*',
    test: '*',
    wire: ['names', 'package'],
    // The message catalogue and its reader: every layer that shows a message reads it.
    messages: [],
    state: [],
    // `names`: the engine's names the protocol generator writes (host/protocol_constants.mjs),
    // data importing nothing, read where a choice is numbered as the engine numbers it.
    edits: ['messages', 'names', 'package'],
    core: ['edits', 'state', 'wire', 'names', 'messages', 'package'],
    commands: ['core', 'edits', 'state', 'names', 'messages'],
    kit: [],
    ui: ['kit', 'commands', 'state', 'edits', 'names', 'messages', 'package'],
};
const LOOKUPS = new Set([
    'getElementById',
    'querySelector',
    'querySelectorAll',
    'getElementsByClassName',
    'getElementsByTagName',
    'getElementsByName',
]);
// Files the bundle imports as data (build.mjs loads them as text or base64, JSON as its value).
const DATA = /\.(litryn|png|jpg|tif|pdf|svg|icc|ttf|ttc|json)$/;
const HOOK_KEYS = new Set([
    'test',
    'closeTest',
    'rowTest',
    'resetTest',
    'menuTest',
    'detailTest',
    'enabledTest',
]);
const FORWARDS = new Set(['test', 'menuTest']);

// The layer of a module path relative to src/.
export function layerOf(file) {
    if (/\.(browser-)?test\.ts$/.test(file)) return 'test';
    // The composition root: main.ts, and the services' composition it calls (root/).
    if (file === 'main.ts' || file.startsWith('root/')) return 'root';
    if (WIRE.has(file)) return 'wire';
    const top = file.split('/')[0];
    if (file.startsWith('ui/kit/')) return 'kit';
    if (['core', 'edits', 'state', 'commands', 'ui', 'testing', 'messages'].includes(top))
        return top;
    return file.includes('/') ? 'unknown' : 'legacy';
}

function sources(src, extension) {
    const out = [];
    const walk = (dir) => {
        for (const entry of fs
            .readdirSync(dir, { withFileTypes: true })
            .sort((a, b) => (a.name < b.name ? -1 : 1))) {
            const full = path.join(dir, entry.name);
            if (entry.isDirectory()) walk(full);
            else if (entry.name.endsWith(extension) && !entry.name.endsWith('.d.ts'))
                out.push(path.relative(src, full).split(path.sep).join('/'));
        }
    };
    walk(src);
    return out;
}

// Every value-import edge between modules of src/, from esbuild's metafile.
async function importGraph(src, files) {
    const result = await build({
        absWorkingDir: src,
        entryPoints: files,
        bundle: true,
        write: false,
        metafile: true,
        outdir: path.join(src, '.architecture-out'),
        format: 'esm',
        packages: 'external',
        external: ['*.woff2'],
        logLevel: 'silent',
        loader: Object.fromEntries(
            [
                '.litryn',
                '.png',
                '.jpg',
                '.tif',
                '.pdf',
                '.svg',
                '.icc',
                '.ttf',
                '.ttc',
                '.woff2',
                // What a unit test compares with: a native test's fixture (tests/fixtures), the
                // language's tables (docs/LANGUAGE.md).
                '.inc',
                '.md',
                '.html',
            ].map((extension) => [extension, 'empty']),
        ),
    });
    const graph = new Map(files.map((file) => [file, []]));
    for (const [file, input] of Object.entries(result.metafile.inputs)) {
        if (!graph.has(file)) continue;
        for (const edge of input.imports)
            graph.get(file).push(edge.external ? { package: edge.path } : { file: edge.path });
    }
    return graph;
}

// Files whose import edges stay inside a cycle (Tarjan's strongly connected components).
function cycles(graph) {
    const index = new Map(),
        low = new Map(),
        stack = [],
        on = new Set(),
        component = new Map();
    let next = 0;
    const visit = (file) => {
        index.set(file, next);
        low.set(file, next++);
        stack.push(file);
        on.add(file);
        for (const edge of graph.get(file) ?? []) {
            if (!edge.file || !graph.has(edge.file)) continue;
            if (!index.has(edge.file)) {
                visit(edge.file);
                low.set(file, Math.min(low.get(file), low.get(edge.file)));
            } else if (on.has(edge.file))
                low.set(file, Math.min(low.get(file), index.get(edge.file)));
        }
        if (low.get(file) !== index.get(file)) return;
        const members = [];
        for (let member; member !== file; ) {
            member = stack.pop();
            on.delete(member);
            members.push(member);
        }
        for (const member of members) component.set(member, members.length > 1 ? file : null);
    };
    for (const file of graph.keys()) if (!index.has(file)) visit(file);
    const counts = {};
    for (const [file, edges] of graph) {
        const own = component.get(file);
        const inside = own ? edges.filter((e) => e.file && component.get(e.file) === own) : [];
        if (inside.length) counts[file] = inside.length;
    }
    return counts;
}

function layerViolations(file, edges) {
    const layer = layerOf(file);
    const allowed = ALLOWED[layer];
    if (allowed === '*') return 0;
    if (!allowed) return edges.length || 1;
    let count = 0;
    for (const edge of edges) {
        // The host's codecs the app shares (apps/editor/host: the project archive) are wire.
        const target = edge.package
            ? 'package'
            : edge.file === '../host/protocol_constants.mjs'
              ? 'names'
              : edge.file.startsWith('../host/')
                ? 'wire'
                : layerOf(edge.file);
        if (target === layer || allowed.includes(target)) continue;
        // A stylesheet a component imports is its own; the checker reads stylesheets apart.
        if (edge.file?.endsWith('.css') && (layer === 'ui' || layer === 'kit')) continue;
        // A bundled example's files (source, images, fonts) are data a dialog's catalogue carries.
        if (layer === 'ui' && edge.file && DATA.test(edge.file)) continue;
        count++;
    }
    return count;
}

const walkAst = (node, visit, parent = null) => {
    if (!node || typeof node.type !== 'string') return;
    visit(node, parent);
    for (const key of Object.keys(node)) {
        if (key === 'loc' || key === 'range' || key === 'parent') continue;
        const value = node[key];
        if (Array.isArray(value)) for (const child of value) walkAst(child, visit, node);
        else if (value && typeof value === 'object') walkAst(value, visit, node);
    }
};
const nameOf = (property) => property?.name ?? property?.value;
const literal = (node) =>
    (node?.type === 'Literal' && typeof node.value === 'string') ||
    (node?.type === 'TemplateLiteral' && node.expressions.length === 0);

// The numbers one module is measured by.
async function measureModule(src, file) {
    const text = fs.readFileSync(path.join(src, file), 'utf8');
    const ast = await parsers.typescript.parse(text, { filepath: file });
    const layer = layerOf(file);
    const counts = { lines: text.split('\n').length - 1, function: 0, dom: 0 };
    counts.storage = counts.writers = counts.hooks = counts.tips = 0;
    walkAst(ast, (node) => {
        if (/^(FunctionDeclaration|FunctionExpression|ArrowFunctionExpression)$/.test(node.type))
            counts.function = Math.max(
                counts.function,
                node.loc.end.line - node.loc.start.line + 1,
            );
        if (node.type === 'CallExpression') {
            const callee = node.callee;
            const name = nameOf(callee.property);
            if (callee.type === 'Identifier' && callee.name === '$') counts.dom++;
            else if (callee.type === 'MemberExpression' && LOOKUPS.has(name)) {
                const onDocument =
                    callee.object.type === 'Identifier' && callee.object.name === 'document';
                if (
                    onDocument
                        ? file !== 'main.ts'
                        : !['ui', 'kit', 'root', 'test', 'testing'].includes(layer)
                )
                    counts.dom++;
            } else if (name === 'insertAdjacentHTML' && !MARKUP.has(file)) counts.dom++;
            if (name === 'setAttribute' && literal(node.arguments[0]) && layer !== 'kit')
                if (node.arguments[0].value === 'data-test' && !literal(node.arguments[1]))
                    counts.hooks++;
        }
        if (node.type === 'MemberExpression') {
            const name = nameOf(node.property);
            if (name === 'innerHTML' && !MARKUP.has(file)) counts.dom++;
            if (
                node.object.type === 'Identifier' &&
                node.object.name === 'writers' &&
                file !== 'main.ts' &&
                layer !== 'test'
            )
                counts.writers++;
        }
        if (
            node.type === 'Identifier' &&
            node.name === 'localStorage' &&
            file !== 'state/preferences.ts'
        )
            counts.storage++;
        // The page's own title is no control's.
        if (
            node.type === 'AssignmentExpression' &&
            node.left.type === 'MemberExpression' &&
            nameOf(node.left.property) === 'title' &&
            node.left.object?.name !== 'document'
        )
            counts.tips++;
        if (
            node.type === 'AssignmentExpression' &&
            node.left.type === 'MemberExpression' &&
            nameOf(node.left.property) === 'test' &&
            nameOf(node.left.object?.property) === 'dataset' &&
            !literal(node.right) &&
            layer !== 'kit'
        )
            counts.hooks++;
        if (
            node.type === 'Property' &&
            HOOK_KEYS.has(nameOf(node.key)) &&
            !node.computed &&
            !literal(node.value) &&
            // A hook forwarded from a field that holds it (a spec's menuTest, a table's test),
            // where it is written as a literal.
            !FORWARDS.has(nameOf((node.value.expression ?? node.value).property)) &&
            node.value.type !== 'FunctionExpression' &&
            node.value.type !== 'ArrowFunctionExpression' &&
            layer !== 'kit'
        )
            counts.hooks++;
    });
    return { text, counts };
}

// Colour literals and raw pixel lengths outside tokens.css; component classes prefixed by name.
function measureStyle(file, text) {
    const body = text.replace(/\/\*[\s\S]*?\*\//g, '');
    const base = path.basename(file);
    const counts = {};
    if (base !== 'tokens.css') {
        counts.colours = (body.match(/#[0-9a-fA-F]{3,8}\b|\b(?:rgba?|hsla?)\(/g) ?? []).length;
        counts.pixels = (body.match(/(?<![\w-])\d+(?:\.\d+)?px\b/g) ?? []).length;
    }
    if (file.startsWith('ui/') && base !== 'base.css' && base !== 'tokens.css') {
        // A kit control's classes are its name after `kit-` (`.kit-button`, `.kit-button--quiet`).
        // A component's sheet for what only lazily loaded parts show, `<component>.<part>.css`,
        // styles the component's classes.
        const name = base.replace(/(\.[a-z_]+)?\.css$/, '').replaceAll('_', '-');
        const prefix = file.startsWith('ui/kit/') ? 'kit-' + name : name;
        const selectors = body.replace(/\{[^{}]*\}/g, '{}');
        counts.selectors = [...selectors.matchAll(/\.([a-zA-Z][\w-]*)/g)].filter(
            (m) =>
                m[1] !== prefix &&
                !m[1].startsWith(prefix + '__') &&
                !m[1].startsWith(prefix + '--'),
        ).length;
    }
    return counts;
}

// The offending numbers of every module and stylesheet under src: { file: { metric: n } }.
export async function measure(src) {
    const files = sources(src, '.ts');
    const graph = await importGraph(src, files);
    const inCycle = cycles(graph);
    const offences = {};
    const note = (file, metric, value) => {
        if (value) (offences[file] ??= {})[metric] = value;
    };
    for (const file of files) {
        const { counts } = await measureModule(src, file);
        const exempt = SIZE_EXEMPT[file];
        if (file === 'ui/dialogs/example_catalogue.ts' && counts.function)
            note(file, 'function', counts.function);
        if (!exempt && counts.lines > LIMITS.lines) note(file, 'lines', counts.lines);
        if (!exempt && counts.function > LIMITS.function) note(file, 'function', counts.function);
        for (const metric of ['dom', 'storage', 'writers', 'hooks', 'tips'])
            note(file, metric, counts[metric]);
        if (layerOf(file) === 'unknown') note(file, 'layer', 1);
        else note(file, 'layer', layerViolations(file, graph.get(file)));
        note(file, 'cycle', inCycle[file]);
    }
    for (const file of sources(src, '.css')) {
        const counts = measureStyle(file, fs.readFileSync(path.join(src, file), 'utf8'));
        for (const [metric, value] of Object.entries(counts)) note(file, metric, value);
    }
    return offences;
}

// Differences between measured offences and the baseline, as messages; empty when equal.
export function compare(measured, baseline) {
    const problems = [];
    const files = [...new Set([...Object.keys(measured), ...Object.keys(baseline)])].sort();
    for (const file of files) {
        const now = measured[file] ?? {},
            then = baseline[file];
        for (const metric of [...new Set([...Object.keys(now), ...Object.keys(then ?? {})])]) {
            const a = now[metric] ?? 0,
                b = then?.[metric] ?? 0;
            if (a === b) continue;
            if (!then || !b) problems.push(`${file}: new offence ${metric} ${a}`);
            else if (a > b) problems.push(`${file}: ${metric} grew from ${b} to ${a}`);
            else problems.push(`${file}: ${metric} fell from ${b} to ${a}; lower the baseline`);
        }
    }
    return problems;
}

const METRICS = {
    lines: `module longer than ${LIMITS.lines} lines`,
    function: `longest function over ${LIMITS.function} lines`,
    dom: 'DOM lookups or markup outside the allowed modules',
    storage: 'localStorage outside state/preferences.ts',
    writers: 'store writers outside main.ts',
    hooks: 'test hooks that are not literals',
    tips: "the browser's own tooltip set beside the kit's (ui/kit/tooltip.ts)",
    layer: 'value imports against the layer table',
    cycle: 'imports inside an import cycle',
    colours: 'colour literals outside tokens.css',
    pixels: 'raw pixel lengths outside tokens.css',
    selectors: 'classes not prefixed by their component',
};

// The files of `folders` that take Buffer from Node's global scope: the browser engine runs them too
// (apps/editor/browser), where only the import of it names one.
export function nodeNames(folders) {
    return folders.flatMap((folder) =>
        sources(folder, '.mjs')
            .filter((file) => {
                const text = fs.readFileSync(path.join(folder, file), 'utf8');
                return (
                    /\bBuffer\.\w/.test(text) && !/^import \{ Buffer \} from 'buffer';$/m.test(text)
                );
            })
            .map((file) => `${path.basename(folder)}/${file}: uses Buffer without importing it`),
    );
}

async function main() {
    const src = path.join(root, 'apps/editor/src');
    const file = path.join(root, 'apps/editor/architecture-baseline.json');
    const measured = await measure(src);
    const baseline = fs.existsSync(file) ? JSON.parse(fs.readFileSync(file, 'utf8')).files : {};
    const problems = compare(measured, baseline);
    if (process.argv.includes('--write')) {
        const sorted = Object.fromEntries(
            Object.keys(measured)
                .sort()
                .map((k) => [k, measured[k]]),
        );
        const lines = [
            '{',
            `    "about": ${JSON.stringify('Numbers of the editor modules that break a rule of tools/editor_architecture.mjs; they only fall (docs/EDITOR_APP.md, Enforcement).')},`,
            `    "metrics": ${JSON.stringify(METRICS)},`,
            '    "files": {',
            Object.entries(sorted)
                .map(([k, v]) => `        ${JSON.stringify(k)}: ${JSON.stringify(v)}`)
                .join(',\n'),
            '    }',
            '}',
        ];
        fs.writeFileSync(file, lines.join('\n') + '\n');
        for (const problem of problems) console.log('changed: ' + problem);
        return;
    }
    problems.push(...nodeNames(['host', 'browser'].map((x) => path.join(root, 'apps/editor', x))));
    if (problems.length) {
        for (const problem of problems) console.error(problem);
        console.error(
            `The editor architecture check failed (${problems.length}). Bring the code within the ` +
                'rule, or, where a number only fell or a reviewed change raised it, run ' +
                '`node tools/editor_architecture.mjs --write` and commit the baseline.',
        );
        process.exit(1);
    }
    console.log(
        JSON.stringify({
            modules: sources(src, '.ts').length,
            offending: Object.keys(measured).length,
        }),
    );
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url))
    await main();
