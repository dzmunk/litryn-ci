// The composition root (apps/editor/src/main.ts) as the app runs it, with each core service and
// each owner not yet moved to components replaced by a recording stand-in: the order things are
// created in, one connection after all of them, the typed dependencies reaching the service they
// name once it exists, and the owners' view of the services reading live state, never a copy.
import assert from 'node:assert/strict';
import path from 'node:path';
import { build } from '../apps/editor/node_modules/esbuild/lib/main.js';

const created = [];
const stand = {};
const record = (name, value) => {
    created.push(name);
    stand[name] = value;
    return value.made;
};
// Each stand-in keeps what it was created with (`deps` or `ports`) and returns `made`.
globalThis.litrynComposition = {
    createSourceService: (deps) =>
        record('source', { deps, made: { ready: false, composing: false, view: 'view-1' } }),
    createPublicationService: (deps) =>
        record('publication', { deps, made: { frame: 'frame-1', upToDate: () => true } }),
    createVisualInputService: (deps) =>
        record('input', {
            deps,
            made: {
                continuation: { active: false, recovery: '', recoveryActions: [] },
                left: 0,
                interrupt() {},
                leave() {
                    this.left++;
                },
                holdPresses(presses) {
                    this.presses = presses;
                },
            },
        }),
    createFilesService: (deps) => record('files', { deps, made: { download() {} } }),
    createLoadCaret: (deps) => {
        const calls = [];
        return record('caret', {
            deps,
            calls,
            made: {
                begin: () => calls.push('begin'),
                place: (win) => calls.push(['place', win]),
                moved: () => calls.push('moved'),
            },
        });
    },
    NOWHERE: { viewport: [0, 0], list: [0, 0], ends: [0, 0] },
    createTransport: (deps) =>
        record('transport', {
            deps,
            made: {
                writer: 'w',
                page: 'p',
                post: async (route) => ({ route }),
                ask: async (route) => ({ route, asked: true }),
            },
        }),
    createSessionService: (deps) =>
        record('session', {
            deps,
            made: {
                current: null,
                pending: [],
                connect() {
                    created.push('connect');
                    return Promise.resolve();
                },
            },
        }),
    createUi: (ports) => {
        const zooms = [];
        return record('ui', {
            ports,
            zooms,
            made: {
                activePane: 'source',
                applyZoom: (...args) => zooms.push(args),
                message() {},
                status() {},
            },
        });
    },
    createDependencies: (ports) =>
        record('dependencies', { ports, made: { openDependencies() {} } }),
    createPublishing: (ports) =>
        record('publishing', {
            ports,
            made: {
                refreshPublishing() {},
                revealSubject: () => false,
                outlined: () => null,
                presses: 'presses-1',
            },
        }),
};
const replaced = {
    'core/source.ts': ['createSourceService'],
    'core/publication.ts': ['createPublicationService'],
    'core/visual_input.ts': ['createVisualInputService'],
    'core/files.ts': ['createFilesService'],
    'core/load_caret.ts': ['createLoadCaret'],
    'transport.ts': ['createTransport', 'NOWHERE'],
    'core/session.ts': ['createSessionService'],
    'ui.ts': ['createUi'],
    'dependencies.ts': ['createDependencies'],
    'publishing.ts': ['createPublishing'],
};
const src = path.resolve('apps/editor/src');
const bundle = await build({
    entryPoints: [path.join(src, 'main.ts')],
    bundle: true,
    platform: 'node',
    format: 'esm',
    write: false,
    // The app's stylesheets are the browser's; a module test bundles none.
    loader: { '.css': 'empty' },
    plugins: [
        {
            // A lazily loaded part's own stylesheet (`./x.css?text`): none here either.
            name: 'stylesheet-text',
            setup(builder) {
                builder.onResolve({ filter: /\.css\?text$/ }, () => ({
                    path: 'stylesheet',
                    namespace: 'stylesheet-text',
                }));
                builder.onLoad({ filter: /.*/, namespace: 'stylesheet-text' }, () => ({
                    contents: '',
                    loader: 'text',
                }));
            },
        },
        {
            name: 'stand-ins',
            setup(builder) {
                builder.onLoad({ filter: /\.ts$/ }, (args) => {
                    const names = replaced[path.relative(src, args.path).split(path.sep).join('/')];
                    if (!names) return undefined;
                    return {
                        contents: names
                            .map((n) => `export const ${n} = globalThis.litrynComposition.${n};`)
                            .join('\n'),
                        loader: 'ts',
                    };
                });
            },
        },
    ],
});
// Importing the root starts the editor: the root composes without a page.
await import(
    'data:text/javascript;base64,' + Buffer.from(bundle.outputFiles[0].contents).toString('base64')
);
await Promise.resolve();

assert.deepEqual(created, [
    'ui',
    'source',
    'publication',
    'input',
    'files',
    'transport',
    'session',
    'caret',
    'publishing',
    'connect',
]);
console.log('PASS the root creates the owners and services in order and connects once, last');

const { ui, source, publication, input, files, session, publishing, caret } = stand;
const ports = ui.ports;
assert.equal(publishing.ports, ports, 'one view for every owner');
// File › Dependencies… creates its owner when first opened, with the same view.
await ports.commands.run('file.project-files');
for (let i = 0; i < 10 && !stand.dependencies; i++) await new Promise((r) => setTimeout(r, 0));
assert.equal(stand.dependencies?.ports, ports, 'Dependencies loads on first use');
assert.equal(created.at(-1), 'dependencies');
console.log('PASS File › Dependencies… creates its owner on first use');
// A service's dependency names the service it reads, read once it exists.
assert.equal(source.deps.session, session.made);
assert.equal(input.deps.session, session.made);
assert.equal(input.deps.publication, publication.made);
assert.equal(input.deps.source, source.made);
assert.equal(session.deps.source, source.made);
assert.equal(session.deps.publication, publication.made);
assert.equal(session.deps.writer, 'w');
assert.equal(session.deps.page, 'p');
assert.deepEqual(
    await input.deps.ask('format-state', {}),
    { route: 'format-state', asked: true },
    'questions reach the wire',
);
assert.deepEqual(await session.deps.ask('outline', {}), { route: 'outline', asked: true });
assert.deepEqual(await session.deps.post('render', {}), { route: 'render' }, 'posts reach it');
assert.deepEqual(await files.deps.session.post('open', {}), { route: 'open' });
// The views the services report to are the shell's owner's.
publication.deps.applyZoom('frame', true);
assert.deepEqual(ui.zooms, [['frame', true]]);
assert.equal(input.deps.onPage(), false);
input.deps.takePage();
assert.equal(ui.made.activePane, 'document', 'visual input gives the page the keyboard');
source.deps.focused();
assert.equal(ui.made.activePane, 'source', 'the source pane takes it back');
assert.equal(input.made.left, 1, 'and the paragraph the page was in is left');
// Without a page there is no local recovery: a checkpoint keeps nothing and refuses nothing.
files.deps.checkpoint({ document: '1' });
session.deps.checkpoint({ document: '1' });
// A document's caret: Files says when another begins to load, the publication when its first
// page is adopted, and the caret reads the session and the page as they are then.
files.deps.loadBegins();
publication.deps.loadCaret.place('window-1');
assert.deepEqual(caret.calls, ['begin', ['place', 'window-1']]);
assert.equal(caret.deps.page(), undefined, 'the page is read from the publication, live');
console.log('PASS each service reaches the services and views it is created with');

// The owners' view reads each member from its owner when it is read.
session.made.current = { document: '7', revision: '1' };
assert.equal(ports.current, session.made.current);
session.made.pending.push('intent');
assert.equal(ports.pending.length, 1);
source.made.composing = true;
assert.equal(ports.sourceComposition, true);
assert.equal(ports.view, 'view-1');
assert.equal(ports.frame, 'frame-1');
assert.equal(ports.upToDate(), true);
assert.equal(ports.continuation, input.made.continuation);
assert.equal(input.made.presses, 'presses-1', "the canvas holds the page's presses in text");
// Only the active pane is written through it.
ports.activePane = 'document';
assert.equal(ui.made.activePane, 'document');
assert.throws(() => {
    ports.current = null;
}, TypeError);
assert.equal(ports.current, session.made.current, 'a refused write changes nothing');
console.log('PASS the owners read the services live and write only the active pane');
