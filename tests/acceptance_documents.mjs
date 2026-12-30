// The acceptance documents through the real hosts: `litryn compile`, the experimental SDK client
// and the session the editor uses, each on its own process. They agree on canonical facts for the
// same source, files and profile, and every edit keeps exact bytes.
//
// Expectations here are written by hand from what the source says, never read back from the
// implementation: page lists, the logical order and numbers of the outline, paint order. Lua output
// is checked against a Lua-free document spelling the same text, which must paint identically.
// argv: worker, litryn CLI.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { createEditorHost } from '../apps/editor/host/session.mjs';
import { VERSION, WRAPPERS } from '../apps/editor/host/protocol_constants.mjs';
import { decodeProject } from '../apps/editor/host/project.mjs';
import { connectPublishing, nextCommand } from '../apps/publishing/client.mjs';
import { portableAssets } from './portable_assets.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const [executable, cli] = process.argv.slice(2).map((p) => path.resolve(p));
const faces = ['Regular', 'Bold', 'Italic', 'BoldItalic'];
const fontDir = path.resolve('dependencies/fonts/tinos');
const mathFont = [
    '--math-font',
    path.resolve('dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'),
];
const sha = (bytes) => createHash('sha256').update(bytes).digest('hex');
const base64 = (bytes) => Buffer.from(bytes).toString('base64');
const root = temporaryDirectory('litryn-acceptance-');
let counter = 0;

// One editor session: its own worker process, a portable profile and a lease.
const sessionAssets = async () => {
    const portable = await portableAssets(fontDir);
    return {
        fontIdentities: portable.fontIdentities,
        projectAssets: portable.projectAssets,
        manifest: {
            ...portable.manifest,
            workerProtocol: VERSION,
            nativeBuild: JSON.parse(await fs.readFile(executable + '.build.json', 'utf8'))
                .configuration,
        },
    };
};
const assets = await sessionAssets();
const startHost = async () => {
    const worker = new EditorWorker(executable, [
        'Tinos',
        ...faces.map((f) => path.join(fontDir, `Tinos-${f}.ttf`)),
        // The release's maths face, which the generated report's Lua sets maths in.
        mathFont[1],
    ]);
    const host = await createEditorHost({ worker, starter: Buffer.alloc(0), ...assets });
    return { worker, host };
};

class Session {
    constructor(worker, host, current) {
        Object.assign(this, { worker, host, current });
        this.owner = {
            writer: 'acceptance-writer-aaaaaaaaaa',
            page: 'acceptance-page-aaaaaaaaaaaa',
        };
    }
    static async start() {
        const { worker, host } = await startHost();
        const session = new Session(worker, host, null);
        session.current = await host.post('lease', session.owner);
        return session;
    }
    post(route, extra = {}) {
        return this.host.post(route, {
            ...this.owner,
            document: this.current.document,
            revision: this.current.revision,
            ...extra,
        });
    }
    next() {
        return String(BigInt(this.current.highWater) + 1n);
    }
    async open(source, { libraries = [] } = {}) {
        this.current = await this.post('open', {
            sequence: this.next(),
            bytes: base64(source),
            name: 'acceptance.litryn',
            ...(libraries.length
                ? {
                      libraries: libraries.map(({ path: p, bytes }) => ({
                          path: p,
                          bytes: base64(bytes),
                      })),
                  }
                : {}),
        });
        assert.equal(this.current.status, 0, 'open');
        return this;
    }
    async command(kind, extra = {}) {
        const reply = await this.post('command', { kind, sequence: this.next(), ...extra });
        this.current = reply;
        return reply;
    }
    get source() {
        return Buffer.from(this.current.source, 'base64');
    }
    get text() {
        return this.source.toString('utf8');
    }
    // Replaces the first occurrence, as one source edit a person could type.
    replace(from, to) {
        const text = this.text,
            at = text.indexOf(from);
        assert(at >= 0, `no ${from}`);
        const start = Buffer.byteLength(text.slice(0, at));
        return this.command('source', {
            changes: [{ from: start, to: start + Buffer.byteLength(from), text: to }],
        });
    }
    async render() {
        this.current = await this.post('render', { story: null, sections: true });
        return this.current;
    }
    async graph() {
        return (await this.post('publishing-state')).publishing;
    }
    async outline() {
        return JSON.parse((await this.post('outline')).outline);
    }
    // What Source offers at the caret after `before`, which the ASCII source holds.
    async offers(before) {
        assert(this.text.includes(before), `no ${before}`);
        const position = { line: 0, character: this.text.indexOf(before) + before.length };
        const { answered } = await this.post('language', {
            method: 'textDocument/completion',
            params: { position },
        });
        return JSON.parse(answered).items.map((item) => item.label);
    }
    // Canonical facts of the publication now installed.
    async facts() {
        await this.render();
        assert.equal(
            this.current.preview,
            'current',
            `${this.current.renderStatus} ${this.current.diagnostic} ${JSON.stringify(this.current.problems)} ${JSON.stringify(this.current.flow)}`,
        );
        const reply = await this.post('layout-facts', {
            publication: this.current.artifact.publication,
        });
        assert.equal(reply.status, 0);
        return Buffer.from(reply.facts, 'base64');
    }
    async pdf() {
        await this.render();
        const reply = await this.post('proof-export', {
            publication: this.current.artifact.publication,
            format: 'pdf',
        });
        assert.equal(reply.status, 0);
        return Buffer.from(reply.proof, 'base64');
    }
    // A proved edit position at source text, or null where generated output owns the place.
    async target(needle, offset = 0) {
        await this.render();
        const text = this.text,
            at = text.lastIndexOf(needle);
        assert(at >= 0, `no ${needle}`);
        const from = Buffer.byteLength(text.slice(0, at)) + offset;
        const reply = await this.post('reveal', {
            kind: 'format',
            visual: false,
            wrapper: 0,
            state: 0,
            from,
            to: from,
            target: Array(10).fill('0'),
        });
        return reply.status || !reply.reveal ? null : [...reply.reveal];
    }
    async type(target, text) {
        return this.command('visual', { target, action: 0, text });
    }
    // A command the session must refuse: nothing commits, and its sequence is spent or rejected.
    async refused(command) {
        const before = this.source;
        const reply = await this.post('command', { sequence: this.next(), ...command }).catch(
            (error) => error,
        );
        if (!(reply instanceof Error)) {
            assert.notEqual(reply.status, 0, 'refused');
            this.current = reply;
        }
        assert.deepEqual(this.source, before);
    }
    async saveProject() {
        const checkpoint = await this.command('export');
        const captured = await this.post('project-snapshot', { snapshot: checkpoint.snapshot });
        return Buffer.from(captured.project, 'base64');
    }
    async close() {
        await this.host.close?.();
        await this.worker.close?.();
    }
}

// The SDK client, on another worker process, over its own transport adapter.
async function sdk() {
    const { worker, host } = await startHost();
    return connectPublishing({
        state: async () => host.snapshot(),
        post: (route, body) => host.post(route, body),
        close: () => worker.close(),
    });
}
// What the SDK host composes from these bytes, untouched by any earlier session.
async function sdkFacts(projectBytes, { trust = false } = {}) {
    const engine = await sdk();
    try {
        let state = await engine.snapshot();
        state = await engine.openProject(nextCommand(state), projectBytes, 'sdk.litryn');
        assert.equal(state.result.status, 0);
        if (trust) state = await engine.mutate(nextCommand(state), { kind: 'trust' });
        state = await engine.compose({ document: state.document, revision: state.revision });
        assert.equal(state.layout.state, 'current', state.layout.diagnostic);
        const facts = await engine.facts(
            { document: state.document, revision: state.revision },
            state.layout.publication.publication,
        );
        return { facts: facts.bytes, source: state.source };
    } finally {
        engine.close();
    }
}

// Saved source in a fresh directory, with only its declared files beside it: no session, history
// or remembered state. Returns the process result and, when asked, its output bytes.
async function compile(source, { files = [], flags = [], format = 'facts' } = {}) {
    const directory = path.join(root, `compile-${++counter}`);
    await fs.mkdir(directory);
    const input = path.join(directory, 'saved.litryn');
    await fs.writeFile(input, source);
    for (const { path: p, bytes } of files) {
        await fs.mkdir(path.dirname(path.join(directory, p)), { recursive: true });
        await fs.writeFile(path.join(directory, p), bytes);
    }
    const output = path.join(directory, 'out.' + (format === 'facts' ? 'ltf' : format));
    const args = format === 'check' ? ['--check'] : ['-o', output];
    // Every host here has the release's maths face, as the sessions' worker does.
    const done = spawnSync(
        cli,
        ['compile', input, ...args, '--font-dir', fontDir, ...mathFont, ...flags],
        {
            encoding: 'utf8',
        },
    );
    const bytes = done.status === 0 && format !== 'check' ? await fs.readFile(output) : null;
    return { status: done.status, stderr: done.stderr, stdout: done.stdout, bytes };
}
const compiled = async (source, options) => {
    const done = await compile(source, options);
    assert.equal(done.status, 0, done.stderr);
    return done.bytes;
};

const rows = (graph, page) =>
    graph.layers
        .filter((layer) => layer.page === page)
        .map((layer) => {
            // A flow's text on this page: one row, named by its flow.
            if (layer.kind === 'region') return `text:${graph.flows[graph.pages[page].flow].id}`;
            // A decoration is a use with no id of its own: named by its artwork.
            if (layer.kind === 'instance' && !graph.nodes[layer.node].id)
                return `decoration:${graph.owners[graph.nodes[layer.node].artwork].id}`;
            if (layer.kind === 'item')
                return `item:${graph.furniture[graph.instances[layer.object].item].id}`;
            // A group, an image or a drawn shape has no id: named by its kind.
            return graph.nodes[layer.node].id || layer.kind;
        });
// A figure's title is its caption; these lists name it by its label.
const figureless = (entries) =>
    entries.map(([kind, number, title, story, label]) => [
        kind,
        number,
        kind === 'figure' ? '' : title,
        story,
        label,
    ]);
const headings = (outline) =>
    outline.entries.map((e) => [e.kind, e.number ?? '', e.title ?? '', e.story, e.label ?? '']);

async function editorialDocument() {
    const source = await fs.readFile('examples/editorial-publication/publication.litryn');
    const library = await fs.readFile('examples/editorial-publication/styles/press.litryn');
    const river = await fs.readFile('examples/editorial-publication/images/river.png');
    const swatch = await fs.readFile('examples/editorial-publication/images/gradient.png');
    // The images name their files in the project, beside the library.
    const images = [
        { path: 'images/river.png', bytes: river },
        { path: 'images/gradient.png', bytes: swatch },
    ];
    const libraries = [{ path: 'styles/press.litryn', bytes: library }, ...images];
    const closure = { files: libraries };

    // No Lua anywhere in its closure, and nothing needs trust.
    assert(!source.includes('\\lua') && !library.includes('\\lua'));
    assert.equal((await compile(source, { ...closure, format: 'check' })).status, 0);

    const session = await Session.start();
    try {
        await session.open(source, { libraries });
        assert.equal(session.current.authorized, true, 'no Lua: nothing asks for trust');
        const before = await session.facts();
        const graph = await session.graph();

        // The page order the source declares, with generated pages at their flows' positions and
        // the page written in the feature's text after the page its position falls on.
        assert.deepEqual(
            graph.pages.map((p) => p.id),
            [
                'cover',
                '@feature/1',
                'sidebar-page',
                '@feature/2',
                '@feature/3',
                '@dispatch/1',
                'back',
            ],
        );
        // Stories are written dispatch first. Reading order puts the feature first, so its heading
        // is section 1 and its figure Figure 1. Written out from the document's own text.
        const logical = [
            ['heading', '1', 'The river in a dry year', 'feature', 'feature-head'],
            ['figure', 'Figure 1', '', 'feature', 'fig-channel'],
            ['heading', '1.1', 'The bars', 'feature', 'feature-bars'],
            ['heading', '1.2', 'The lower reach', 'feature', 'feature-reach'],
            ['heading', '1.3', 'What comes next', 'feature', 'feature-next'],
            ['heading', '2', 'Dispatch from the lower reach', 'dispatch', 'dispatch-head'],
            ['figure', 'Figure 2', '', 'dispatch', 'fig-gauge'],
            ['heading', '2.1', 'On the quay', 'dispatch', 'dispatch-quay'],
            ['heading', '2.2', 'What the weather may do', 'dispatch', 'dispatch-weather'],
        ];
        const outline = await session.outline();
        assert.deepEqual(figureless(headings(outline)), logical);
        assert(outline.entries.every((e) => e.reading));

        // The page written in the feature's text paints the feature's decorations (the wash, then
        // the folio), then its own body in source order; it holds none of the feature's text.
        assert.deepEqual(rows(graph, 2), [
            'decoration:feature-wash',
            'decoration:running',
            'item:folio',
            // The margin panel, a rectangle; the crop window, a group, around the art, an image:
            // none has an id.
            'graphic',
            'group',
            'image',
            'sidebar-frame',
        ]);
        // A generated page has only its decorations and its text.
        assert.deepEqual(rows(graph, 1), [
            'decoration:feature-wash',
            'decoration:running',
            'item:folio',
            'text:feature',
        ]);

        // Host equivalence: the same closure gives the same canonical facts.
        const cliFacts = await compiled(source, closure);
        assert(cliFacts.equals(before), 'CLI and session facts');
        const project = await session.saveProject();
        const decoded = await decodeProject(project);
        assert.deepEqual(decoded.entries.get('source.litryn'), source, 'exact saved source');
        assert.equal(decoded.libraries[0].sha256, sha(library));
        assert.deepEqual(decoded.assets.map((a) => a.path).sort(), [
            'images/gradient.png',
            'images/river.png',
        ]);
        assert(!('resources' in decoded), 'located bytes travel once, with their paths');
        const viaSdk = await sdkFacts(project);
        assert(viaSdk.facts.equals(before), 'SDK facts from the saved project');
        assert.deepEqual(viaSdk.source, source);
        const projectPath = path.join(root, 'editorial.litryn-project');
        await fs.writeFile(projectPath, project);
        const projectOutput = projectPath + '.ltf';
        const fromProject = spawnSync(cli, ['compile', projectPath, '-o', projectOutput], {
            encoding: 'utf8',
        });
        assert.equal(fromProject.status, 0, fromProject.stderr);
        assert((await fs.readFile(projectOutput)).equals(before), 'CLI facts from the project');

        // Logical order is independent of paint and page order: swapping it renumbers everything
        // and restacks nothing. One source edit, Undo exact.
        const swapped = 'reading-order: [cover-line, dispatch, sidebar, feature, colophon]';
        await session.replace(
            'reading-order: [cover-line, feature, sidebar, dispatch, colophon]',
            swapped,
        );
        await session.render();
        assert.deepEqual(figureless(headings(await session.outline())), [
            ['heading', '1', 'Dispatch from the lower reach', 'dispatch', 'dispatch-head'],
            ['figure', 'Figure 1', '', 'dispatch', 'fig-gauge'],
            ['heading', '1.1', 'On the quay', 'dispatch', 'dispatch-quay'],
            ['heading', '1.2', 'What the weather may do', 'dispatch', 'dispatch-weather'],
            ['heading', '2', 'The river in a dry year', 'feature', 'feature-head'],
            ['figure', 'Figure 2', '', 'feature', 'fig-channel'],
            ['heading', '2.1', 'The bars', 'feature', 'feature-bars'],
            ['heading', '2.2', 'The lower reach', 'feature', 'feature-reach'],
            ['heading', '2.3', 'What comes next', 'feature', 'feature-next'],
        ]);
        const reordered = await session.graph();
        assert.deepEqual(rows(reordered, 2), rows(graph, 2), 'no restack');
        assert.deepEqual(
            reordered.pages.map((p) => p.id),
            graph.pages.map((p) => p.id),
        );
        await session.command('undo');
        assert.deepEqual(session.source, source);

        // A story the order omits keeps its page order after the listed ones (LANGUAGE §12).
        await session.replace(
            'reading-order: [cover-line, feature, sidebar, dispatch, colophon]',
            'reading-order: [cover-line, feature, sidebar, colophon]',
        );
        await session.render();
        const partial = await session.outline();
        assert.deepEqual(
            partial.entries.filter((e) => e.reading).map((e) => e.number),
            ['1', 'Figure 1', '1.1', '1.2', '1.3', '2', 'Figure 2', '2.1', '2.2'],
        );
        assert.equal((await session.graph()).pages.length, 7, 'its pages stay');
        await session.command('undo');
        assert.deepEqual(session.source, source);

        // Text before the map moves the map to a later page, and the page written after it follows;
        // the session's output equals a cold compile of the same bytes.
        {
            const before = Array(14)
                .fill('The survey party kept to the east bank, measuring as it went. '.repeat(5))
                .join('\n\n');
            await session.replace('\\figure(fig-channel', `${before}\n\n\\figure(fig-channel`);
            await session.render();
            assert.equal(session.current.renderStatus, 0, session.current.diagnostic);
            const moved = (await session.graph()).pages.map((p) => p.id);
            const at = moved.indexOf('sidebar-page');
            assert(at > 2 && moved[at - 1].startsWith('@feature/'), JSON.stringify(moved));
            assert(
                (await compiled(session.source, closure)).equals(await session.facts()),
                'a moved written page composes as a cold compile does',
            );
            await session.command('undo');
            assert.deepEqual(session.source, source);
            await session.render();
            assert.deepEqual(
                (await session.graph()).pages.map((p) => p.id),
                graph.pages.map((p) => p.id),
            );
        }

        // A source edit and a visual edit: each one Undo step, each exact, unrelated bytes kept.
        await session.replace('A river in a dry year', 'A river in any dry year');
        const sourceEdited = session.source;
        assert.deepEqual(
            sourceEdited,
            Buffer.from(
                source.toString().replace('A river in a dry year', 'A river in any dry year'),
            ),
        );
        const target = await session.target('The surveyors came in the second week');
        assert(target, 'authored story text takes a caret');
        const steps = session.current.cursor;
        await session.type(target, 'Then ');
        assert.equal(session.current.status, 0);
        assert.equal(session.current.cursor, steps + 1, 'one Undo step');
        const visualEdited = session.source;
        assert.deepEqual(
            visualEdited,
            Buffer.from(
                sourceEdited
                    .toString()
                    .replace('The surveyors came in', 'Then The surveyors came in'),
            ),
        );
        await session.command('undo');
        assert.deepEqual(session.source, sourceEdited);
        await session.command('undo');
        assert.deepEqual(session.source, source);
        await session.command('redo');
        await session.command('redo');
        assert.deepEqual(session.source, visualEdited);
        await session.command('undo');
        await session.command('undo');
        assert.deepEqual(session.source, source);
        assert((await session.facts()).equals(before), 'exact bytes compose the same output');

        // Dynamic growth stays in its own flow, writes nothing, and comes back on Undo.
        const longer = Array(8)
            .fill('The ferry keeps to its timetable by loading from the outer steps. '.repeat(4))
            .join('\n\n');
        await session.replace(
            '\\heading(dispatch-quay, level: 2',
            `${longer}\n\n\\heading(dispatch-quay, level: 2`,
        );
        const grown = await session.facts();
        const growth = await session.graph();
        const pagesOf = (g) => g.pages.map((p) => p.id);
        assert.deepEqual(pagesOf(growth), [
            'cover',
            '@feature/1',
            'sidebar-page',
            '@feature/2',
            '@feature/3',
            '@dispatch/1',
            '@dispatch/2',
            'back',
        ]);
        const saved = session.source;
        assert(!saved.includes('@dispatch') && !saved.includes('dispatch/'));
        assert.equal(
            (saved.toString().match(/\\page\(/g) ?? []).length,
            3,
            'derived occurrences are never serialized',
        );
        // The same source outside the GUI behaves the same.
        assert((await compiled(saved, closure)).equals(grown), 'grown source compiles the same');
        await session.command('undo');
        assert.deepEqual(session.source, source);
        await session.render();
        assert.deepEqual(pagesOf(await session.graph()), pagesOf(graph));

        // Shrink: the feature fits on one page, and the page written in it follows that page.
        const featureOpen = session.text.indexOf('\\heading(feature-head');
        const featureEnd = session.text.indexOf('\n}\n\n\\paginate(dispatch', featureOpen);
        const written = session.text.slice(
            session.text.indexOf('\\page(sidebar-page)'),
            session.text.indexOf('\n}\n', session.text.indexOf('\\page(sidebar-page)')) + 2,
        );
        const featureBytes = Buffer.byteLength(session.text.slice(0, featureOpen));
        await session.command('source', {
            changes: [
                {
                    from: featureBytes,
                    to: Buffer.byteLength(session.text.slice(0, featureEnd)),
                    text:
                        '\\heading(feature-head, level: 1, numbering: arabic){Short}\nOne short line.\n\n\\figure(fig-channel){\\group(width: 1in, height: 0.5in, fit: contain, alt: "x"){\\image("images/river.png")}\\caption{Small.}}\n\n' +
                        written +
                        '\n\n\\heading(feature-bars, level: 2, numbering: arabic){A}\n\\heading(feature-reach, level: 2, numbering: arabic){B}\n\\heading(feature-next, level: 2, numbering: arabic){C}',
                },
            ],
        });
        await session.render();
        assert.equal(session.current.renderStatus, 0, session.current.diagnostic);
        assert.deepEqual(pagesOf(await session.graph()), [
            'cover',
            '@feature/1',
            'sidebar-page',
            '@dispatch/1',
            'back',
        ]);
        await session.command('undo');
        assert.deepEqual(session.source, source);
        await session.render();

        // A style change reflows through a checked one-value write and Undo is exact.
        await session.command('style-property', {
            style: 'caption',
            field: 'font-size',
            inherit: false,
            value: { numerator: '1', denominator: '6' },
        });
        assert.equal(session.current.status, 0);
        const styled = session.source;
        assert.notDeepEqual(styled, source);
        assert.deepEqual(
            styled,
            Buffer.from(
                source
                    .toString()
                    .replace(
                        '\\style(caption, for: \\caption, base: press.note)',
                        styled.toString().match(/\\style\(caption[,)][^\n]*/)[0],
                    ),
            ),
            'only the caption declaration changed',
        );
        assert(!(await session.facts()).equals(before), 'the page reflowed');
        assert((await compiled(styled, closure)).equals(await session.facts()));
        await session.command('undo');
        assert.deepEqual(session.source, source);

        // A library edit is the library's own: dependents follow, the document's bytes, revision
        // and history do not move, and saved output follows the edited bytes.
        const revision = session.current.revision;
        const editedLibrary = Buffer.from(
            library
                .toString()
                .replace('leading: 14pt, space-after: 6pt', 'leading: 16pt, space-after: 6pt'),
        );
        session.current = await session.post('library-supply', {
            path: 'styles/press.litryn',
            bytes: base64(editedLibrary),
        });
        assert.equal(session.current.status, 0);
        const relaid = await session.facts();
        assert.deepEqual(session.source, source);
        assert.equal(session.current.revision, revision);
        assert(!relaid.equals(before));
        assert(
            (
                await compiled(source, {
                    files: [{ path: 'styles/press.litryn', bytes: editedLibrary }, ...images],
                })
            ).equals(relaid),
        );
        session.current = await session.post('library-supply', {
            path: 'styles/press.litryn',
            bytes: base64(library),
        });
        assert((await session.facts()).equals(before));

        // Rename a label: its declaration and every reference in any story, one Undo step, and
        // the page does not change at all.
        await session.command('label-rename', { from: 'fig-channel', to: 'fig-survey' });
        assert.equal(session.current.status, 0);
        const relabelled = session.source;
        assert.deepEqual(
            relabelled,
            Buffer.from(source.toString().replaceAll('fig-channel', 'fig-survey')),
        );
        assert((await session.facts()).equals(before), 'a rename changes no layout');
        await session.command('undo');
        assert.deepEqual(session.source, source);
        // A taken name refuses, without mutation.
        const refused = await session.command('label-rename', {
            from: 'fig-channel',
            to: 'fig-gauge',
        });
        assert.notEqual(refused.status, 0);
        assert.deepEqual(session.source, source);

        // A Layers restack: one move in the body and nothing else.
        await session.render();
        // The margin panel has no id: it is `#N`, the one shape painted on that page.
        const panel = graph.layers.find((layer) => layer.page === 2 && layer.kind === 'graphic');
        await session.command('page-tree', { action: 'front', ids: [`#${panel.node}`] });
        assert.equal(session.current.status, 0);
        assert.notDeepEqual(session.source, source);
        await session.render();
        assert.deepEqual(rows(await session.graph(), 2), [
            'decoration:feature-wash',
            'decoration:running',
            'item:folio',
            'group',
            'image',
            'sidebar-frame',
            'graphic',
        ]);
        assert.deepEqual(
            figureless(headings(await session.outline())),
            logical,
            'restacking changes no logical order',
        );
        assert.deepEqual(
            (await session.graph()).pages.map((p) => p.id),
            graph.pages.map((p) => p.id),
        );
        await session.command('undo');
        assert.deepEqual(session.source, source);
        // Stale revisions never reach the journal.
        const stale = session.current.revision;
        await session.replace('A river in a dry year', 'A river in one dry year');
        const held = session.source;
        await session.refused({
            kind: 'source',
            revision: stale,
            changes: [{ from: 0, to: 0, text: 'x' }],
        });
        assert.deepEqual(session.source, held, 'a stale edit changes nothing');
        await session.command('undo');
        assert.deepEqual(session.source, source);
        assert.notDeepEqual(held, source);

        // Malformed input stays open and exact, reports where, stands in and recovers.
        const closing = '}\n\n\\story(colophon';
        await session.replace(closing, '\n\n\\story(colophon');
        const broken = session.source;
        await session.render();
        assert.equal(session.current.renderStatus, 0, 'an unterminated story stands in');
        assert(session.current.problems.length > 0, 'located');
        assert.deepEqual(session.source, broken);
        assert.equal((await compile(broken, closure)).status, 3);
        await session.replace('\n\n\\story(colophon', closing);
        assert.deepEqual(session.source, source, 'typing the brace back restores the bytes');
        assert((await session.facts()).equals(before));

        // Missing dependencies are problems in every host, standing in, and supplying them
        // recovers.
        await session.open(source, { libraries: images });
        await session.render();
        assert(
            session.current.problems.some((p) => p.code === 3000 + 2),
            'a missing library is a problem at its \\use',
        );
        assert.equal((await compile(source, { files: images })).status, 3);
        session.current = await session.post('library-supply', {
            path: 'styles/press.litryn',
            bytes: base64(library),
        });
        assert((await session.facts()).equals(before), 'supplying the library recovers');
        assert.deepEqual(session.source, source);
        const noImage = await compile(source, { files: libraries.slice(0, 1) });
        assert.equal(noImage.status, 3, 'a missing image file is a problem');
        assert.match(noImage.stderr, /:\d+:\d+: .*no file is at this path/);
    } finally {
        await session.close();
    }
    console.log('PASS editorial publication');
}

// A document spelling the extension document's output with no Lua: the expansion a reader would
// write out by hand. Painting the same page proves generated text, exact sizes and the block scope.
const authorityWithoutLua = `\\style(basic,font-family:"Tinos",font-size:11pt)
\\document(style:basic)

\\style(aside-text,font-size:10pt,italic:true,leading:14pt,space-after:6pt,composer:line)
\\style(marked,font-weight:700)

\\paginate(authority){
This direct paragraph is authored here and edits like any other text.

This forwarded input is the caller's own text, so it edits in this source.

\\block(aside-text){\\format(marked){Warning: }Only the words after the generated label edit; the label comes from Lua.}

(withheld)

This shown input is forwarded and edits normally.

Generated literal text: \\\\strong\\{this is not markup\\} and takes no caret.

Repeated output has no one place to edit. Repeated output has no one place to edit.

Call number 1 in this VM.

Call number 1 in this VM.

\\format(font-size: 10.7pt){The share is exactly one tenth, and a Lua third is 0.333333333.}
}
`;

async function extensionAuthority() {
    const source = await fs.readFile('examples/extension-authority.litryn');
    const session = await Session.start();
    try {
        await session.open(source);
        // Explicit trust: nothing runs on Open; the page renders with each Lua call a Needs trust
        // stand-in (LANGUAGE §9), and what is declared reads anyway. Facts wait for trust.
        assert.equal(session.current.authorized, false);
        await session.render();
        assert.equal(session.current.preview, 'current');
        await assert.rejects(() => session.facts());
        // What the document declares is offered first.
        assert.deepEqual((await session.offers('like any other text.\n\n\\')).slice(0, 7), [
            'aside',
            'calls',
            'keep',
            'measured',
            'only-if',
            'stamp',
            'twice',
        ]);
        assert.deepEqual(await session.offers('\\aside('), ['kind']);
        assert.deepEqual(await session.offers('\\aside(kind: '), ['Note', 'Warning']);
        assert.deepEqual(session.source, source);
        const refused = await compile(source, { format: 'check' });
        assert.notEqual(refused.status, 0, 'no evaluation without the flag');
        assert.match(refused.stderr, /evaluat|trust/i);

        await session.command('trust');
        assert.equal(session.current.authorized, true);
        const facts = await session.facts();

        // Host equivalence with the grant stated in each.
        assert((await compiled(source, { flags: ['--evaluate'] })).equals(facts));
        const project = await session.saveProject();
        const viaSdk = await sdkFacts(project, { trust: true });
        assert(viaSdk.facts.equals(facts), 'SDK agrees');

        // Generated text, exact numbers, doc.block and isolated calls, against the same
        // page written out with no Lua: "Call number 1" twice, 10.7pt, the literal backslash.
        const expected = await compiled(Buffer.from(authorityWithoutLua), { format: 'pdf' });
        assert(
            (await compiled(source, { format: 'pdf', flags: ['--evaluate'] })).equals(expected),
            'the Lua output paints as the page written out by hand',
        );

        // Direct and forwarded text take a caret and edit the caller's bytes. Each is one step.
        for (const [needle, inserted] of [
            ['This direct paragraph', 'A'],
            ['This forwarded input', 'B'],
            ['Only the words after', 'C'],
            ['This shown input', 'D'],
        ]) {
            const target = await session.target(needle);
            assert(target, `${needle} is editable`);
            const steps = session.current.cursor;
            await session.type(target, inserted);
            assert.equal(session.current.status, 0, needle);
            assert.equal(session.current.cursor, steps + 1);
            const at = source.lastIndexOf(needle);
            assert.deepEqual(
                session.source,
                Buffer.concat([source.subarray(0, at), Buffer.from(inserted), source.subarray(at)]),
                `${needle} lands at its own source`,
            );
            await session.command('undo');
            assert.deepEqual(session.source, source);
        }
        // A paste's source goes with its text: the document takes it, or, where a call in it would
        // run Lua with what the clipboard gives it, the text and the reason. Trust stays.
        for (const [sent, written, paste] of [
            ['\\strong{a} ', '\\strong{a} ', null],
            ['\\stamp("b") ', 'a ', { reason: 'lua', problem: null, name: 'stamp' }],
        ]) {
            const place = 'This direct paragraph',
                target = await session.target(place);
            await session.command('visual', { target, action: 0, text: 'a ', source: sent });
            assert.equal(session.current.status, 0, sent);
            assert.deepEqual(session.current.paste ?? null, paste);
            assert.equal(session.current.authorized, true);
            assert.equal(
                session.text,
                source.toString().replace(place, () => written + place),
            );
            await session.command('undo');
            assert.deepEqual(session.source, source);
        }
        // Omitted, generated and repeated output gets no invented inverse.
        for (const needle of [
            'This omitted input',
            'Generated literal text',
            'Repeated output has',
            '\\calls',
            'size: 0.1in',
        ])
            assert.equal(await session.target(needle), null, `${needle} has no edit target`);
        // A target from before an unrelated edit is refused, not relocated.
        const staleTarget = await session.target('This direct paragraph');
        await session.replace('This forwarded input', 'This forwarded words');
        await session.render();
        await session.refused({ kind: 'visual', target: staleTarget, action: 0, text: 'x' });
        await session.command('undo');
        assert.deepEqual(session.source, source);

        // Omitted Content is not evaluated: the same input, reached, stands in at the call inside
        // it, forwarded with its body, and is a problem located there (LANGUAGE "Problems and their
        // stand-ins").
        await session.replace('\\only-if{This omitted', '\\only-if(shown: true){This omitted');
        const reached = session.source;
        await session.render();
        const call = reached.toString();
        const at = call.indexOf('\\never-registered');
        assert.equal(session.current.renderStatus, 0, 'reached, it composes');
        assert(
            session.current.problems.some((p) => p.code === 2005 && p.from === at),
            JSON.stringify(session.current.problems),
        );
        const reachedCompile = await compile(reached, { flags: ['--evaluate'], format: 'check' });
        assert.notEqual(reachedCompile.status, 0);
        const before = call.slice(0, at);
        const line = before.split('\n').length,
            column = before.length - before.lastIndexOf('\n');
        assert(
            reachedCompile.stderr.includes(
                `saved.litryn:${line}:${column}: no command has this name`,
            ),
            `located at the call: ${reachedCompile.stderr}`,
        );
        await session.command('undo');
        assert.deepEqual(session.source, source);
        assert((await session.facts()).equals(facts));

        // Signatures bind before the body runs: a value outside them is a problem at its call,
        // which stands as its bytes, the declaration being the only signature, and a quoted string
        // is not a symbol.
        for (const [name, from, to, call] of [
            ['enum', 'kind: Warning', 'kind: Danger', '\\aside(kind'],
            ['string for a symbol', 'kind: Warning', 'kind: "Warning"', '\\aside(kind'],
            ['type', 'size: 0.1in + 3pt', 'size: 2', '\\measured(size'],
            ['declaration', '\\choice([Note, Warning])', '\\choice([Note, Other])', '\\aside(kind'],
        ]) {
            await session.replace(from, to);
            const changed = session.source;
            await session.render();
            assert.equal(session.current.renderStatus, 0, name);
            assert.deepEqual(
                session.current.problems.map((p) => [p.code, p.from]),
                [[3038, session.text.indexOf(call)]],
                name,
            );
            assert.deepEqual(session.source, changed, `${name} keeps the bytes`);
            assert.notEqual(
                (await compile(changed, { flags: ['--evaluate'], format: 'check' })).status,
                0,
                name,
            );
            await session.command('undo');
            assert.deepEqual(session.source, source);
        }
        // Parsing and Open never run it, and trust does not persist through a saved project.
        const reopened = await decodeProject(project);
        session.current = await session.post('open', {
            sequence: session.next(),
            bytes: base64(reopened.entries.get('source.litryn')),
            name: 'reopened.litryn',
            profile: base64(reopened.entries.get('profile.json')),
        });
        assert.equal(session.current.authorized, false, 'a project imports no trust');
        assert.deepEqual(session.source, source);
    } finally {
        await session.close();
    }
    console.log('PASS extension authority');
}

// The same page with no Lua: what the generated report's sections spell, in the same order.
const generatedReportWithoutLua = String.raw`\style(basic,font-family:"Tinos",font-size:11pt)
\document(style:basic, footer: {\rectangle(width:9pt, height:5pt, fill:river) River survey \page-number})

\style(caption, for: \caption,italic:true,space-after:8pt)
\style(link, for: \link,underline:true)
\style(finding,space-after:6pt,composer:line)
\let(river: (c: 75%, m: 35%, y: 0%, k: 10%))
\style(summary-head,font-weight:700,stroke:(bottom:(paint:(r:60,g:110,b:160),width:0.5pt)))
\style(for: \cell, color: river)

\artwork(chart, inputs: (legend: string)){
\group{
\rectangle(x: 0pt, y: 12pt, width: 43pt, height: 24pt, fill: river)
\rectangle(x: 50pt, y: 24pt, width: 43pt, height: 12pt, fill: river)
\rectangle(x: 100pt, y: 0pt, width: 43pt, height: 36pt, fill: river)
} \frame(x: 0pt, y: 0pt, width: 100pt, height: 12pt){\block(font-size: 7pt, leading: 8pt){\legend}}
}

\artwork(all-bars){
\group{
\rectangle(x: 0pt, y: 12pt, width: 43pt, height: 24pt, fill: river)
\rectangle(x: 50pt, y: 24pt, width: 43pt, height: 12pt, fill: river)
\rectangle(x: 100pt, y: 0pt, width: 43pt, height: 36pt, fill: river)
}
}

\paginate(report){
\contents(depth:2)

\heading(survey,level:1,numbering: arabic){The river survey}
Three findings follow. The first is section \ref(sec-reach), with \ref(fig-reach) beside it, and the data behind \link(sec-quay){the last one} is new this year; \ref(summary) lists all three, and \ref(mean-depth) gives their mean depth.

\heading(sec-reach,level:2,numbering: arabic){The lower reach}
\block(finding){The comment under each generated heading is authored here and edits like any other text.}

\list(kind: numbered, numbering: "({n:a})"){\item{Channel holds}\item{Banks stable}}

\block(finding){\rectangle(fill: river, height: 7pt, width: 8pt)\space(thin)\format(caps: small, tracking: 0.05em){\strong{Source}}\space(thin)\color(river){\verb{reach}}\strong{: }\link("https://example.org/survey/reach"){\underline{\nobreak{the survey}}}\footnote{Survey sheet R-12.}. Next: \ref(sec-bars,show:title), section \ref(sec-bars)}

\figure(fig-reach){\group(width:2in,height:0.5in,alt:"The lower reach"){\chart(legend: "2 notes")}\caption{The lower reach}}

\heading(sec-bars,level:2,numbering: arabic){The bars}
\block(finding){Generated numbers, lists and captions take no caret, and nothing renames their labels.}

\list(kind: numbered, numbering: "({n:a})"){\item{Two new shoals}}

\block(finding){\rectangle(fill: river, height: 7pt, width: 4pt)\space(thin)\format(caps: small, tracking: 0.05em){\strong{Source}}\space(thin)\color(river){\verb{bars}}\strong{: }\link("https://example.org/survey/bars"){\underline{\nobreak{the survey}}}\footnote{Survey sheet B-4.}. Next: \ref(sec-quay,show:title), section \ref(sec-quay)}

\figure(fig-bars){\group(width:2in,height:0.5in,alt:"The bars"){\chart(legend: "1 note")}\caption{The bars}}

\heading(sec-quay,level:2,numbering: arabic){On the quay}
\block(finding){Reorder these calls in Source and every number, reference and outline line follows.}

\list(kind: numbered, numbering: "({n:a})"){\item{Repairs finished}\item{Lights replaced}\item{Crane removed}}

\block(finding){\rectangle(fill: river, height: 7pt, width: 12pt)\space(thin)\format(caps: small, tracking: 0.05em){\strong{Source}}\space(thin)\color(river){\verb{quay}}\strong{: }\link("https://example.org/survey/quay"){\underline{\nobreak{the survey}}}\footnote{Survey sheet Q-7.}. Mean depth \(\bar{d} = 2.4\)}

\figure(fig-quay){\group(width:2in,height:0.5in,alt:"On the quay"){\chart(legend: "3 notes")}\caption{On the quay}}

\table(summary, column-widths: [18mm, 2fr, 1fr], header-rows: 1, header-style: summary-head){
\row{Section | Finding | Notes}
\row{\ref(sec-reach, show: number) | The lower reach | 2}
\row{\ref(sec-bars, show: number) | The bars | 1}
\row{\ref(sec-quay, show: number) | On the quay | 3}
\caption{The findings, one row each.}
}

\equation(mean-depth, numbering: arabic){\bar{d} = \frac{1}{n}\sum_{i=1}^{n} d_i}

\quote{The whole report runs to \page-count pages; this line is on page \page-number.}

\figure(overview){\all-bars\caption{All three findings, one bar each}}

\heading(after,level:1,numbering: arabic){After the survey}
Numbers keep counting across what was generated: this heading is written by hand.
}
`;

async function generatedReport() {
    const source = await fs.readFile('examples/generated-report.litryn');
    const session = await Session.start();
    try {
        await session.open(source);
        // Open executes nothing; the declaration and the source's own structure read anyway, and
        // the page renders with each call a Needs trust stand-in.
        assert.equal(session.current.authorized, false);
        await session.render();
        assert.equal(session.current.preview, 'current');
        // The chart's \bars, read with its artwork though no figure shows it yet, and the
        // overview's, its figure's picture, are warned 4010 at each call; each \section and
        // \summary stands in as its Needs trust block.
        const chart = source.indexOf('{\n  \\bars ') + 4,
            overview = source.indexOf('{\\bars\\caption') + 1;
        assert.deepEqual(
            session.current.problems.filter((p) => p.code === 4010),
            [
                { code: 4010, at: chart, length: 5, from: chart, to: chart + 5 },
                { code: 4010, at: overview, length: 5, from: overview, to: overview + 5 },
            ],
        );
        assert.deepEqual(await session.offers('\\section(key: '), ['reach', 'bars', 'quay']);
        assert.deepEqual(headings(await session.outline()), [
            ['heading', '1', 'The river survey', 'report', 'survey'],
            ['figure', 'Figure 1', 'All three findings, one bar each', 'report', 'overview'],
            ['heading', '2', 'After the survey', 'report', 'after'],
        ]);
        assert.notEqual((await compile(source, { format: 'check' })).status, 0, 'no flag, no run');

        // A setup that would fail if it ran proves none of that ran it.
        const poisoned = Buffer.from(
            source.toString().replace('\\lua{\n', "\\lua{\nerror('ran')\n"),
        );
        assert.notEqual(poisoned.toString(), source.toString(), 'the poison is in the setup');
        const reading = await Session.start();
        try {
            await reading.open(poisoned);
            await reading.render();
            assert.equal(reading.current.preview, 'current', 'rendered without running it');
            // What it declares is offered first, its artwork `chart` too.
            const offered = await reading.offers('outline line follows.}\n\n\\');
            assert.deepEqual(offered.slice(0, 5), [
                'bars',
                'chart',
                'section',
                'summary',
                'swatch',
            ]);
            assert.equal((await reading.outline()).entries.length, 3);
        } finally {
            await reading.close();
        }

        await session.command('trust');
        assert.equal(session.current.authorized, true);
        const facts = await session.facts();
        assert.equal(session.current.renderStatus, 0);

        // Logical order and numbers across authored and generated, as the source reads.
        assert.deepEqual(headings(await session.outline()), [
            ['heading', '1', 'The river survey', 'report', 'survey'],
            ['heading', '1.1', 'The lower reach', 'report', 'sec-reach'],
            ['figure', 'Figure 1', 'The lower reach', 'report', 'fig-reach'],
            ['heading', '1.2', 'The bars', 'report', 'sec-bars'],
            ['figure', 'Figure 2', 'The bars', 'report', 'fig-bars'],
            ['heading', '1.3', 'On the quay', 'report', 'sec-quay'],
            ['figure', 'Figure 3', 'On the quay', 'report', 'fig-quay'],
            ['table', 'Table 1', 'The findings, one row each.', 'report', 'summary'],
            ['figure', 'Figure 4', 'All three findings, one bar each', 'report', 'overview'],
            ['heading', '2', 'After the survey', 'report', 'after'],
        ]);
        const outline = await session.outline();
        assert.deepEqual(
            outline.entries.map((e) => e.generated),
            [false, true, true, true, true, true, true, true, false, false],
        );
        // A generated entry's only source is its call.
        const call = outline.entries[1];
        const callStart = source.indexOf('\\section(key: reach)');
        assert.equal(call.source[0], callStart);

        // Hosts agree, and the Lua output paints as the same page written out by hand.
        assert((await compiled(source, { flags: ['--evaluate'] })).equals(facts), 'CLI agrees');
        const project = await session.saveProject();
        assert((await sdkFacts(project, { trust: true })).facts.equals(facts), 'SDK agrees');
        const handwritten = await compiled(Buffer.from(generatedReportWithoutLua), {
            format: 'pdf',
        });
        assert(
            (await compiled(source, { format: 'pdf', flags: ['--evaluate'] })).equals(handwritten),
            'generated structure paints as authored structure',
        );

        // Genuine forwarded text edits the caller's bytes; generated text has no inverse.
        const needle = 'The comment under each';
        const target = await session.target(needle);
        assert(target, 'a forwarded input is editable');
        const steps = session.current.cursor;
        await session.type(target, 'X');
        assert.equal(session.current.status, 0);
        assert.equal(session.current.cursor, steps + 1);
        assert(session.text.includes('X' + needle), 'the edit lands in the call input');
        // The edited document, its generated table after the edit, equals a cold compile.
        assert(
            (await compiled(Buffer.from(session.source), { flags: ['--evaluate'] })).equals(
                await session.facts(),
            ),
            'an edit before a generated table equals cold',
        );
        await session.command('undo');
        assert.deepEqual(session.source, source);
        for (const generated of [
            'The lower reach',
            'Channel holds',
            'Banks stable',
            'Notes',
            'one row each',
            'Survey sheet ',
            'R-12',
            'The whole report runs to ',
        ]) {
            assert.equal(await session.target(generated), null, `${generated} is not editable`);
        }

        // Reordering calls renumbers everything, with one Undo back to exact bytes and facts.
        const reach = '\\section(key: reach){',
            bars = '\\section(key: bars){';
        const text = source.toString();
        const swapped = text.replace(reach, '@@').replace(bars, reach).replace('@@', bars);
        await session.replace(text, swapped);
        await session.render();
        assert.equal(session.current.renderStatus, 0);
        const moved = headings(await session.outline());
        assert.deepEqual(moved.slice(1, 3), [
            ['heading', '1.1', 'The bars', 'report', 'sec-bars'],
            ['figure', 'Figure 1', 'The bars', 'report', 'fig-bars'],
        ]);
        assert(
            (await compiled(Buffer.from(swapped), { flags: ['--evaluate'] })).equals(
                await session.facts(),
            ),
        );
        await session.command('undo');
        assert.deepEqual(session.source, source);
        assert((await session.facts()).equals(facts));

        // One document-wide namespace across repeated calls, located at the call that made it.
        const duplicate = text.replace("id = 'sec-' .. key,", "id = 'same',");
        const twice = await compile(Buffer.from(duplicate), {
            flags: ['--evaluate'],
            format: 'check',
        });
        assert.equal(twice.status, 7, twice.stderr);
        assert.match(
            twice.stderr,
            /another element already has this id; rename one of them \(same\)/,
        );
        const line = duplicate
            .slice(0, duplicate.indexOf('\\section(key: bars)'))
            .split('\n').length;
        assert(twice.stderr.includes(`:${line}:`), twice.stderr);
        const dangling = text.replace(
            "c.ref({target = 'sec-' .. found.next})",
            "c.ref({target = 'nowhere'})",
        );
        const missing = await compile(Buffer.from(dangling), {
            flags: ['--evaluate'],
            format: 'check',
        });
        assert.equal(missing.status, 7, missing.stderr);
        assert.match(
            missing.stderr,
            /no heading, figure, table, equation, page, frame, story or text flow has this id: give the target this id, or name an existing one \(nowhere\)/,
        );
        // A reference to a label only an omitted input declared is missing too: that input is
        // never reached, and only evaluation can know.
        const unreached = String.raw`\command(skip, takes: inline){ return doc.text('kept') }
\paginate(s){\skip{\heading(gone,level:1){Omitted}}

\ref(gone)}
`;
        const omitted = await compile(Buffer.from(unreached), {
            flags: ['--evaluate'],
            format: 'check',
        });
        assert.equal(omitted.status, 7, omitted.stderr);
        assert.match(
            omitted.stderr,
            /no heading, figure, table, equation, page, frame, story or text flow has this id: give the target this id, or name an existing one \(gone\)/,
        );
    } finally {
        await session.close();
    }

    // Retained stories read generated numbers: a call in one story renumbers another that ran no
    // extension and was kept from the last publication. Reused and cold agree.
    const stories = String.raw`\command(part, inputs: (title: string), returns: blocks){ return doc.heading({level = 1, numbering = 'arabic', body = doc.text(title)}) }
\style(plain,font-size:11pt)
\document(reading-order:[first,second])
\paginate(first){\part(title:"One")}
\paginate(second){\heading(later,level:1,numbering: arabic){Later}

Back to \ref(later).}
`;
    const retained = await Session.start();
    try {
        await retained.open(Buffer.from(stories));
        await retained.command('trust');
        await retained.facts();
        assert.deepEqual(headings(await retained.outline())[1].slice(1, 3), ['2', 'Later']);
        const more = stories.replace(
            '\\part(title:"One")',
            '\\part(title:"One")\n\n\\part(title:"Two")',
        );
        await retained.replace(stories, more);
        await retained.render();
        assert.equal(retained.current.renderStatus, 0);
        assert.deepEqual(headings(await retained.outline())[2].slice(1, 3), ['3', 'Later']);
        assert(
            (await compiled(Buffer.from(more), { flags: ['--evaluate'] })).equals(
                await retained.facts(),
            ),
            'a retained story takes the new number, as a cold compile does',
        );
    } finally {
        await retained.close();
    }
    // A library's generated labels are its own: the qualifier keeps them from the document's.
    const library = String.raw`\command(part, returns: blocks){ return doc.heading({level = 1, numbering = 'arabic', id = 'x', body = doc.text('Lib')}) }
`;
    const usesLibrary = String.raw`\use(house,file:"styles/house.litryn")
\style(basic,font-family:"Tinos",font-size:11pt)
\document(style:basic)
\paginate(s){\house.part

\heading(x,level:1,numbering: arabic){Own}

\ref(house.x) and \ref(x)}
`;
    const qualified = await compiled(Buffer.from(usesLibrary), {
        files: [{ path: 'styles/house.litryn', bytes: Buffer.from(library) }],
        flags: ['--evaluate'],
        format: 'svg',
    });
    const spelled = await compiled(
        Buffer.from(String.raw`\style(basic,font-family:"Tinos",font-size:11pt)
\document(style:basic)
\paginate(s){\heading(a,level:1,numbering: arabic){Lib}

\heading(b,level:1,numbering: arabic){Own}

\ref(a) and \ref(b)}
`),
        { format: 'svg' },
    );
    // Paint, because a PDF's named destinations spell the labels themselves.
    assert(qualified.equals(spelled), 'a library label resolves by its qualified name');

    // A library's Lua table names its own id, style and header style; the qualifier applies.
    const tableLibrary = String.raw`\style(head,font-weight:700)
\style(box,italic:true)
\command(tide-table, returns: blocks){ return doc.table({id = 't', style = 'box', header_rows = 1, header_style = 'head', body = {doc.row({body = {'A', 'B'}}), doc.row({body = {'c', 'd'}}), doc.caption({body = 'Lib table.'})}}) }
`;
    const usesTable = String.raw`\use(house,file:"styles/house.litryn")
\style(basic,font-family:"Tinos",font-size:11pt)
\document(style:basic)
\paginate(s){\house.tide-table

\ref(house.t)}
`;
    const libraryTable = await compiled(Buffer.from(usesTable), {
        files: [{ path: 'styles/house.litryn', bytes: Buffer.from(tableLibrary) }],
        flags: ['--evaluate'],
        format: 'svg',
    });
    const writtenTable = await compiled(
        Buffer.from(String.raw`\style(basic,font-family:"Tinos",font-size:11pt)
\document(style:basic)
\style(head,font-weight:700)
\style(box,italic:true)
\paginate(s){\table(t, style: box, header-rows: 1, header-style: head){
\row{A | B}
\row{c | d}
\caption{Lib table.}
}

\ref(t)}
`),
        { format: 'svg' },
    );
    assert(libraryTable.equals(writtenTable), "a library's table takes its own styles and id");

    // A cell body forwarded from the call is the author's text: typed into, it edits the call.
    const forwarded = String.raw`\style(basic,font-family:"Tinos",font-size:11pt)
\document(style:basic)
\command(grid, takes: inline, returns: blocks){ return doc.table({body = {doc.row({body = {'Fixed', doc.cell({body = doc.forward(body)})}})}}) }
\paginate(s){\grid{Typed here}}
`;
    const cells = await Session.start();
    try {
        await cells.open(Buffer.from(forwarded));
        await cells.command('trust');
        await cells.facts();
        assert.equal(await cells.target('Fixed'), null, 'a generated cell takes no caret');
        const typed = await cells.target('Typed here');
        assert(typed, 'a forwarded cell body is editable');
        await cells.type(typed, 'X');
        assert.equal(cells.current.status, 0);
        assert(cells.text.includes('\\grid{XTyped here}'), 'the edit lands in the call input');
        assert(
            (await compiled(Buffer.from(cells.source), { flags: ['--evaluate'] })).equals(
                await cells.facts(),
            ),
            'the edited forwarded cell equals cold',
        );
        await cells.command('undo');
        assert.equal(cells.text, forwarded);
    } finally {
        await cells.close();
    }

    console.log('PASS generated report');
}

async function technicalArticle() {
    const source = await fs.readFile('examples/technical-article.litryn');
    assert(!source.includes('\\lua'), 'the article has no Lua');
    assert(!source.includes('\\command('), 'nor declared commands');
    assert.equal((await compile(source, { format: 'check' })).status, 0, 'no --evaluate');
    const session = await Session.start();
    try {
        await session.open(source);
        assert.equal(session.current.authorized, true, 'nothing asks for trust');
        const facts = await session.facts();
        assert((await compiled(source)).equals(facts));
        const project = await session.saveProject();
        assert((await sdkFacts(project)).facts.equals(facts));

        // Native structure, as the source spells it.
        assert.deepEqual(headings(await session.outline()), [
            ['heading', '1', 'Recoverable writing', 'article', 'intro'],
            ['heading', '1.1', 'Installing', 'article', 'install'],
            ['heading', '1.2', 'Using', 'article', 'usage'],
        ]);
        assert.deepEqual(
            (await session.outline()).references.map((r) => [r.kind, r.label, r.url]),
            [
                ['ref', 'install', false],
                ['link', 'usage', false],
                ['link', '', true],
                ['ref', 'install', false],
                ['ref', 'usage', false],
            ],
        );

        // Source edit, visual edit in a list item, one step each, exact Undo and Redo.
        await session.replace('Run it.', 'Run it twice.');
        const sourceEdited = session.source;
        const item = await session.target('Download the release');
        assert(item, 'an item is direct text');
        await session.type(item, 'First: ');
        assert.deepEqual(
            session.source,
            Buffer.from(
                sourceEdited
                    .toString()
                    .replace('Download the release', 'First: Download the release'),
            ),
        );
        await session.command('undo');
        assert.deepEqual(session.source, sourceEdited);
        await session.command('undo');
        assert.deepEqual(session.source, source);
        await session.command('redo');
        assert.deepEqual(session.source, sourceEdited);
        await session.command('undo');

        // Literal text takes a caret; generated references take none.
        assert.notEqual(
            await session.target('\\heading(contents: false){Literal'),
            null,
            'listing',
        );
        assert.equal(await session.target('\\ref(install), then', 5), null, 'generated reference');

        // Rename with references: exactly those bytes, no layout change, one step.
        await session.command('label-rename', { from: 'install', to: 'setup' });
        assert.equal(session.current.status, 0);
        assert.deepEqual(
            session.source,
            Buffer.from(
                source
                    .toString()
                    .replace('\\heading(install,', '\\heading(setup,')
                    .replaceAll('\\ref(install)', '\\ref(setup)'),
            ),
        );
        assert((await session.facts()).equals(facts));
        await session.command('undo');
        assert.deepEqual(session.source, source);
        // A missing reference never stops editing, and blocks output in every host.
        await session.replace('\\ref(install), then', '\\ref(absent), then');
        const dangling = session.source;
        await session.render();
        assert.equal(session.current.renderStatus, 0, 'still composes');
        const checked = await session.post('preflight', {
            publication: session.current.artifact.publication,
        });
        assert.equal(checked.status, 0);
        assert.equal(checked.preflight.blocked, 1, 'preflight says so');
        assert(checked.preflight.flags[0] & 4, 'as a problem of the document');
        const proof = await session.post('proof-export', {
            publication: session.current.artifact.publication,
            format: 'pdf',
        });
        assert.notEqual(proof.status, 0, 'and proof refuses');
        assert.equal((await compile(dangling, { format: 'check' })).status, 7);
        await session.command('undo');
        assert.deepEqual(session.source, source);
    } finally {
        await session.close();
    }
    console.log('PASS technical article');
}

async function fixedCapacity() {
    const source = await fs.readFile('examples/fixed-capacity.litryn');
    const overset = async (session, story) => {
        await session.render();
        const checked = await session.post('preflight', {
            publication: session.current.artifact.publication,
        });
        assert.equal(
            checked.status,
            0,
            `${session.current.preview} ${session.current.renderStatus} ${session.current.diagnostic} ${JSON.stringify(session.current.problems)}`,
        );
        const graph = await session.graph();
        const index = graph.stories.findIndex((s) => s.id === story);
        return (checked.preflight.flags[index] & 1) !== 0;
    };
    const session = await Session.start();
    try {
        await session.open(source);
        assert.equal(await overset(session, 'brief-text'), true);
        assert.equal((await compile(source)).status, 7, 'overset blocks output outside the GUI');

        // Fit writes one numerical height in the frame's own unit. Undo restores the bytes
        // and the overset.
        await session.command('frame-fit', { frame: 'brief-frame', action: 'fit' });
        assert.equal(session.current.fit.outcome, 'ready');
        const fitted = session.source;
        const height = /x: 0\.75in, y: 0\.75in, width: 4\.5in, height: ([0-9.]+)in\)/.exec(
            fitted.toString(),
        );
        assert(height, 'one plain value');
        assert.deepEqual(
            fitted,
            Buffer.from(source.toString().replace('height: 2in)', `height: ${height[1]}in)`)),
        );
        assert.equal(await overset(session, 'brief-text'), false);
        assert(
            (await compiled(fitted)).equals(await session.facts()),
            'fitted source compiles the same',
        );
        await session.command('undo');
        assert.deepEqual(session.source, source);
        assert.equal(await overset(session, 'brief-text'), true);

        // Extend adds explicit pages and frames as ordinary source, one step, nothing else.
        const steps = session.current.cursor;
        const unextended = session.source;
        await session.command('frame-fit', { frame: 'brief-frame', action: 'extend' });
        assert.equal(session.current.fit.outcome, 'ready');
        assert.equal(session.current.cursor, steps + 1, 'one Undo step');
        const extended = session.source;
        const added = session.current.fit.added;
        assert(added >= 1);
        // Each new page has no id (nothing names it); each new frame has one, its story's thread.
        assert.equal(
            String(extended).split('\\page(width:').length -
                String(unextended).split('\\page(width:').length,
            added,
            'explicit',
        );
        assert(extended.includes('\\page(notes, width: 6in, height: 9in)'), 'the blank page stays');
        assert(
            extended.includes('\\line(x: 0.75in, y: 8.4in, to: (x: 4.5in, y: 0in),'),
            'the rule stays',
        );
        assert(extended.includes('The harbour board meets'), 'the story stays');
        assert(
            extended
                .toString()
                .startsWith(source.toString().slice(0, source.indexOf('\\frame(brief-frame'))),
        );
        assert.equal(await overset(session, 'brief-text'), false);
        // Saved expanded source needs no editor state, and it has its explicit pages.
        const expandedFacts = await session.facts();
        assert(
            (await compiled(extended)).equals(expandedFacts),
            'expanded source compiles headlessly',
        );
        assert.deepEqual(
            (await session.graph()).pages.map((p) => p.id),
            ['brief', ...Array.from({ length: added }, (_, i) => `@page${i + 1}`), 'notes'],
        );
        // Project save and reopen keep exactly these bytes.
        const project = await session.saveProject();
        const decoded = await decodeProject(project);
        assert.deepEqual(decoded.entries.get('source.litryn'), extended);
        const viaSdk = await sdkFacts(project);
        assert(viaSdk.facts.equals(expandedFacts), 'SDK agrees on the expanded document');
        // A later edit is simply overset again: the helper never reruns.
        await session.replace(
            'The harbour board meets',
            'More words. '.repeat(200) + 'The harbour board meets',
        );
        assert.equal(await overset(session, 'brief-text'), true, 'nothing reran');
        assert(session.source.includes('\\page(width:'));
        await session.command('undo');
        assert.deepEqual(session.source, extended);
        await session.command('undo');
        assert.deepEqual(session.source, source, 'one Undo removes every added page');
        assert.equal(await overset(session, 'brief-text'), true);
        await session.command('redo');
        assert.deepEqual(session.source, extended);
        await session.command('undo');
        assert.deepEqual(session.source, source);

        // The SDK's checked action writes the identical result.
        const engine = await sdk();
        try {
            let state = await engine.snapshot();
            state = await engine.openSource(nextCommand(state), source, 'sdk.litryn');
            state = await engine.mutate(nextCommand(state), {
                kind: 'frame-fit',
                frame: 'brief-frame',
                action: 'extend',
            });
            assert.deepEqual(state.source, extended, 'SDK and session write the same source');
        } finally {
            engine.close();
        }

        // Failure paths: no change, a stated reason, stale measurement refused.
        const refusal = await session.command('frame-fit', { frame: 'missing', action: 'fit' });
        assert.notEqual(refusal.status, 0);
        assert.equal(refusal.fit.outcome, 'no-frame');
        assert.deepEqual(session.source, source);
        const staleRevision = session.current.revision;
        await session.replace('The harbour board meets', 'The harbour board convenes');
        await session.refused({
            kind: 'frame-fit',
            revision: staleRevision,
            frame: 'brief-frame',
            action: 'fit',
        });
        await session.command('undo');
        assert.deepEqual(session.source, source);
        // Every frame has one text owner: a frame no story lists is a located refusal.
        await session.replace('through: brief-frame', 'through: []');
        await session.render();
        assert(session.current.problems.some((p) => p.code === 3047));
        await session.command('undo');
        assert.deepEqual(session.source, source);
        // Braces hold a body (LANGUAGE §12 "Tokens"): one after a command that takes none is a
        // located syntax problem, at the braces.
        await session.replace(
            'text-style: brief-body){',
            'text-style: brief-body){\\page-number{}',
        );
        await session.render();
        const empty = session.current.problems.find((p) => p.code === 16);
        assert(empty, JSON.stringify(session.current.problems));
        assert.equal(session.source.slice(empty.from, empty.to).toString(), '{}');
        await session.command('undo');
        assert.deepEqual(session.source, source);

        // The starter: New copies its bytes through Open, and from then on it is not consulted.
        const starterPath = path.join(root, 'fixed-page-starter.litryn');
        const starter = await fs.readFile('examples/starters/fixed-page.litryn');
        await fs.writeFile(starterPath, starter);
        await session.open(await fs.readFile(starterPath));
        assert.deepEqual(session.source, starter, 'created with the exact bytes');
        assert.equal(session.current.steps, 0, 'and empty history');
        await session.replace('The Night Sky over Millbrook', 'Harbour open day');
        const createdSource = session.source;
        const createdFacts = await session.facts();
        const createdProject = await session.saveProject();
        // The starter changes afterwards.
        const editedStarter = Buffer.from(
            starter
                .toString()
                .replace('font-size: 52pt', 'font-size: 20pt')
                .replace('The Night Sky over Millbrook', 'Another title'),
        );
        await fs.writeFile(starterPath, editedStarter);
        // The created document does not change: session, saved source and saved project.
        assert.deepEqual(session.source, createdSource);
        assert((await session.facts()).equals(createdFacts));
        assert((await compiled(createdSource)).equals(createdFacts), 'saved source is independent');
        const again = await sdkFacts(createdProject);
        assert(again.facts.equals(createdFacts), 'the saved project is independent');
        assert(!createdSource.includes('starters'), 'and names no starter');
        // Only a later New sees the edited starter.
        await session.open(await fs.readFile(starterPath));
        assert.deepEqual(session.source, editedStarter);
        assert(!(await session.facts()).equals(createdFacts));
        assert.equal(
            (await compile(starter, { format: 'check' })).status,
            0,
            'an ordinary document',
        );
    } finally {
        await session.close();
    }
    console.log('PASS fixed capacity and its starter');
}

async function conciseExamples() {
    const attachment = await fs.readFile('examples/command-attachment.litryn', 'utf8');
    assert(!attachment.includes('\\lua'));
    await compiled(Buffer.from(attachment));
    const written = Buffer.from(
        attachment.replace('\\strong{bold again}', '\\strong\n\n{bold again}'),
    );
    const diagnosed = await compile(written, { format: 'check' });
    assert.equal(diagnosed.status, 3, 'a detached input is diagnosed');
    const detached = written.toString().indexOf('\\strong\n\n{bold again}');
    const before = written.toString().slice(0, detached);
    assert.match(
        diagnosed.stderr,
        new RegExp(`saved\\.litryn:${before.split('\n').length}:[0-9]+: this is incomplete`),
    );
    assert.match(
        diagnosed.stderr,
        new RegExp(
            `saved\\.litryn:${before.split('\n').length + 2}:[0-9]+: braces open no command's body here`,
        ),
        'the detached group is a group no command takes',
    );
    // Equivalent spellings by the rule, painted identically to the words written plainly.
    const prose = (body) => Buffer.from(`\\paginate(s){${body}}\n`);
    const pdf = (bytes) => compiled(bytes, { format: 'pdf' });
    for (const [head, body] of [
        ['\\strong', 'bold'],
        ['\\emph()', 'italic'],
        ['\\format(font-size: 14pt)', 'larger'],
        ['\\verb', '\\strong{literal}'],
        ['\\figure', '\\caption {test}'],
    ]) {
        const inline = (gap) => prose(`Before ${head}${gap}{${body}} after.`);
        const reference = await pdf(inline(''));
        for (const gap of [' ', ' \t\r\n  ']) {
            assert(reference.equals(await pdf(inline(gap))), `${head} preserves the page`);
        }
    }
    const lua = await compiled(
        Buffer.from('\\command(label)\n  {return doc.text("text")}\n\\paginate(s){\\label}\n'),
        { format: 'pdf', flags: ['--evaluate'] },
    );
    assert(lua.equals(await pdf(prose('text'))), 'the Lua body starts at the brace');
    // A space ends a spacing command, with or without its list; the parentheses are prose.
    assert(
        (await pdf(prose('one\\newline (a)'))).equals(await pdf(prose('one\\newline()(a)'))),
        'an optional empty list attaches only when adjacent',
    );
    // A group after a command's one body is no second input but a group no command takes: a
    // located error. Escaped braces are text.
    const bare = await compile(prose('\\strong{bold} {plain}'), { format: 'check' });
    assert.equal(bare.status, 3, 'a bare group is diagnosed');
    assert.match(
        bare.stderr,
        new RegExp(
            `saved\\.litryn:1:${'\\paginate(s){\\strong{bold} '.length + 1}: braces open no command's body here`,
        ),
    );
    await compiled(prose('\\strong{bold} \\{plain\\}'), { format: 'pdf' });
    // Lua decimals are exact: the example's text and sizes, spelled with no Lua.
    const decimals = await fs.readFile('examples/exact-decimals.litryn');
    const spelled = Buffer.from(`\\paginate(text){
A Lua number becomes the nearest decimal with nine fractional digits when it meets a length, so (0.1 + 0.2) * inch is exactly 0.3in although 0.1 + 0.2 is not 0.3 in Lua, and (180 - 10) / 3 * mm is the same length on every machine. doc.decimal("0.1", "in") reads its digits exactly, the same value as the source spelling 0.1in.

\\format(font-size: 11.5pt){Tenths add to exactly 0.3, and a third is 0.333333333.}

\\format(font-size: 0.1in + 3pt){Tenths add to exactly 0.3, and a third is 0.333333333.}
}
`);
    assert(
        (await compiled(decimals, { format: 'pdf', flags: ['--evaluate'] })).equals(
            await pdf(spelled),
        ),
        'doc.decimal gives exactly the source quantities',
    );
    console.log('PASS command attachment and exact decimals');
}

// A page written in a paginate's text, moved by one edit that keeps the page count: the place a
// speculative composition at the last counts would give is refused, and the session composes as
// a cold compile does.
async function writtenPages() {
    const paragraph = (i) => `Paragraph ${i} keeps the measure full with ordinary words in it.`;
    const before = Array.from({ length: 50 }, (_, i) => paragraph(i)).join('\n\n');
    const after = Array.from({ length: 50 }, (_, i) => paragraph(50 + i)).join('\n\n');
    const plate = '\\page(plate){}\n\n';
    const source = Buffer.from(`\\paginate(text){${before}\n\n${plate}${after}}\n`);
    const session = await Session.start();
    try {
        await session.open(source);
        await session.render();
        const pagesOf = async () => (await session.graph()).pages.map((p) => p.id);
        const opened = await pagesOf();
        assert((await compiled(source)).equals(await session.facts()));
        const from = Buffer.byteLength(source.toString().slice(0, source.indexOf(plate)));
        const to = Buffer.byteLength(source.toString().slice(0, source.indexOf(paragraph(3))));
        await session.command('source', {
            changes: [
                { from: to, to, text: plate },
                { from, to: from + plate.length, text: '' },
            ],
        });
        await session.render();
        assert.equal(session.current.renderStatus, 0, session.current.diagnostic);
        const moved = await pagesOf();
        assert.equal(moved.length, opened.length, 'the page count stays');
        assert.equal(moved.indexOf('plate'), 1, JSON.stringify(moved));
        assert.notEqual(opened.indexOf('plate'), 1, JSON.stringify(opened));
        assert((await compiled(session.source)).equals(await session.facts()), 'as a cold compile');
        await session.command('undo');
        await session.render();
        assert.deepEqual(await pagesOf(), opened);
        assert((await compiled(source)).equals(await session.facts()));
    } finally {
        await session.close();
    }
    console.log('PASS written pages: a moved page is placed by its layout, as a cold compile');
}

// \page-count is the last page's label (LANGUAGE §7): an edit that adds a page changes every
// folio's count, live as in a cold compile.
async function pageCount() {
    const paragraph = (i) => `Paragraph ${i} keeps the measure full with ordinary words in it.`;
    const text = Array.from({ length: 30 }, (_, i) => paragraph(i)).join('\n\n');
    const source = Buffer.from(
        '\\document(decorations:[folio])\n' +
            '\\artwork(folio){\\frame(n,x:1in,y:8.6in,width:4in,height:0.3in){' +
            'Page \\page-number of \\page-count}}\n' +
            `\\paginate(text,numbering:roman){${text}}\n`,
    );
    const session = await Session.start();
    try {
        await session.open(source);
        await session.render();
        const opened = (await session.graph()).pages.length;
        assert((await compiled(source)).equals(await session.facts()));
        const end = source.lastIndexOf('}');
        const more = Array.from({ length: 30 }, (_, i) => `\n\n${paragraph(30 + i)}`).join('');
        await session.command('source', { changes: [{ from: end, to: end, text: more }] });
        await session.render();
        assert.equal(session.current.renderStatus, 0, session.current.diagnostic);
        const grown = (await session.graph()).pages;
        assert(grown.length > opened, 'the text needs more pages');
        assert.equal(
            grown.at(-1).label,
            ['', 'i', 'ii', 'iii', 'iv', 'v', 'vi', 'vii'][grown.length],
        );
        assert((await compiled(session.source)).equals(await session.facts()), 'as a cold compile');
    } finally {
        await session.close();
    }
    console.log('PASS page count: an added page changes every folio, as a cold compile');
}

// Running heads (LANGUAGE §8) are read after layout: renaming a heading and adding text that
// moves the sections to other pages change every head, live as in a cold compile.
async function runningHeads() {
    const paragraph = (i) => `Paragraph ${i} keeps the measure full with ordinary words in it.`;
    const section = (k, n) =>
        `\\heading(level: 2){Section ${k}}\n\n` +
        Array.from({ length: n }, (_, i) => paragraph(i)).join('\n\n');
    const source = Buffer.from(
        '\\document(decorations:(first:[folio],rest:[head,folio]))\n' +
            '\\style(for: \\heading(level: 2), numbering: "{n}")\n' +
            '\\artwork(head){\\frame(h,x:1in,y:0.3in,width:6in,height:0.3in){' +
            '\\ref(\\heading(level: 1), show: title) / ' +
            '\\ref(\\heading(level: 2), which: first)}}\n' +
            '\\artwork(folio){\\frame(n,x:1in,y:10.4in,width:4in,height:0.3in){' +
            'Page \\page-number of \\page-count}}\n' +
            `\\paginate(text){\\heading(level: 1){The reach}\n\n${section(1, 20)}\n\n` +
            `${section(2, 20)}\n\n${section(3, 20)}}\n`,
    );
    const session = await Session.start();
    try {
        await session.open(source);
        await session.render();
        assert.equal(session.current.renderStatus, 0, session.current.diagnostic);
        assert((await compiled(source)).equals(await session.facts()), 'as a cold compile');
        const title = Buffer.byteLength(source.toString().slice(0, source.indexOf('reach}')));
        await session.command('source', {
            changes: [{ from: title, to: title + 5, text: 'lower reach' }],
        });
        await session.render();
        assert.equal(session.current.renderStatus, 0, session.current.diagnostic);
        assert((await compiled(session.source)).equals(await session.facts()), 'a renamed head');
        const text = session.source.toString();
        const before = Buffer.byteLength(
            text.slice(0, text.indexOf('\\heading(level: 2){Section 1}')),
        );
        const more = Array.from({ length: 12 }, (_, i) => `${paragraph(40 + i)}\n\n`).join('');
        await session.command('source', { changes: [{ from: before, to: before, text: more }] });
        await session.render();
        assert.equal(session.current.renderStatus, 0, session.current.diagnostic);
        assert((await compiled(session.source)).equals(await session.facts()), 'moved sections');
        await session.command('undo');
        await session.command('undo');
        await session.render();
        assert((await compiled(source)).equals(await session.facts()), 'undone');
    } finally {
        await session.close();
    }
    console.log('PASS running heads: a renamed heading and moved sections, as a cold compile');
}

// OpenType properties (LANGUAGE §6) are shaping inputs: turning kerning off live re-shapes the
// paragraph exactly as a cold compile does, and back again.
async function openTypeLive() {
    const text = Array.from({ length: 4 }, () => 'AVATAR Toward WAVE Yawning LT AV.').join(' ');
    // Several paragraphs; only the middle one's text carries the setting, inside a \format.
    const source = Buffer.from(
        '\\style(set, kerning: metrics)\n' +
            `\\paginate(text){${text}\n\nWAVE \\format(set){${text}} AVATAR\n\n${text}}\n`,
    );
    const session = await Session.start();
    try {
        await session.open(source);
        await session.render();
        const before = await session.facts();
        assert((await compiled(source)).equals(before));
        const at = source.indexOf('metrics');
        await session.command('source', {
            changes: [{ from: at, to: at + 'metrics'.length, text: 'none' }],
        });
        await session.render();
        assert.equal(session.current.renderStatus, 0, session.current.diagnostic);
        const after = await session.facts();
        assert(!after.equals(before), 'kerning off moves the glyphs');
        assert((await compiled(session.source)).equals(after), 'as a cold compile');
        await session.command('undo');
        await session.render();
        assert((await session.facts()).equals(before));
    } finally {
        await session.close();
    }
    console.log('PASS OpenType live: kerning off re-shapes as a cold compile, and back');
}

// Prose scripts (LANGUAGE §12) are set when shaped: typing into a synthesized superscript, making
// a word a subscript and removing it live each set the paragraph as a cold compile does, and Undo
// returns each step's pages.
async function scriptsLive() {
    const text = Array.from({ length: 5 }, () => 'The flow was 3 m^{3} of H_{2}O a second.').join(
        ' ',
    );
    const source = Buffer.from(
        `\\paginate(text){${text}\n\nCO2 and the 1^{st} gauge.\n\n${text}}\n`,
    );
    const session = await Session.start();
    try {
        await session.open(source);
        await session.render();
        const before = await session.facts();
        assert((await compiled(source)).equals(before));
        const steps = [];
        // Typing in the superscript, then wrapping the 2 of CO2 in a subscript, then unwrapping 1st.
        const typed = source.indexOf('^{st}') + 2;
        steps.push([{ from: typed, to: typed, text: 'x' }]);
        steps.push((s) => {
            const at = s.indexOf('CO2') + 2;
            return [{ from: at, to: at + 1, text: '_{2}' }];
        });
        steps.push((s) => {
            const at = s.indexOf('^{xst}');
            return [{ from: at, to: at + 6, text: 'xst' }];
        });
        const pages = [before];
        for (const step of steps) {
            const changes = typeof step === 'function' ? step(session.source.toString()) : step;
            await session.command('source', { changes });
            await session.render();
            assert.equal(session.current.renderStatus, 0, session.current.diagnostic);
            const now = await session.facts();
            assert(!now.equals(pages[pages.length - 1]), 'each step changes the pages');
            assert((await compiled(session.source)).equals(now), 'as a cold compile');
            pages.push(now);
        }
        for (let i = pages.length - 2; i >= 0; --i) {
            await session.command('undo');
            await session.render();
            assert((await session.facts()).equals(pages[i]), `undo to step ${i}`);
        }
    } finally {
        await session.close();
    }
    console.log('PASS scripts live: typed, made and removed, each as a cold compile, and undone');
}

// The OpenType path live (Source Serif has `sups`): a long superscript broken and hyphenated in a
// narrow measure, and one straddling a first line's style, each as a cold compile, warm after an
// edit in Source Serif's script and after an edit elsewhere that keeps the script's paragraph.
async function scriptsLiveOpenType() {
    const font = await fs.readFile(
        new URL('fonts/source-serif/SourceSerif4-Regular.ttf', import.meta.url),
    );
    const files = [{ path: 'SourceSerif4-Regular.ttf', bytes: font }];
    const source = Buffer.from(
        '\\font("Source Serif 4", file: "SourceSerif4-Regular.ttf")\n' +
            '\\style(basic, font-family: "Source Serif 4", font-size: 12pt, language: "en-US", hyphenate: true)\n' +
            '\\style(lead, caps: small)\n' +
            '\\style(opening, first-line-style: lead)\n' +
            '\\document(style: basic)\n' +
            '\\paginate(text, width: 1.3in, height: 6in, margin: 0.2in){' +
            'Water ^{nonstandardization} and more words follow here.\n\n' +
            '\\block(opening){A 2^{nd and the third} script across it.}\n\n' +
            'A last paragraph.}\n',
    );
    const session = await Session.start();
    try {
        await session.open(source, { libraries: files });
        await session.render();
        assert.equal(session.current.renderStatus, 0, session.current.diagnostic);
        assert((await compiled(source, { files })).equals(await session.facts()), 'cold');
        const steps = [
            (s) => {
                const at = s.indexOf('standard');
                return [{ from: at, to: at, text: 'x' }];
            },
            (s) => {
                const at = s.indexOf('last');
                return [{ from: at, to: at + 4, text: 'final' }];
            },
            (s) => {
                const at = s.indexOf('the third');
                return [{ from: at, to: at + 3, text: 'a' }];
            },
        ];
        for (const step of steps) {
            await session.command('source', { changes: step(session.source.toString()) });
            await session.render();
            assert.equal(session.current.renderStatus, 0, session.current.diagnostic);
            assert(
                (await compiled(session.source, { files })).equals(await session.facts()),
                'as a cold compile',
            );
        }
    } finally {
        await session.close();
    }
    console.log(
        'PASS scripts live, OpenType: a hyphenated superscript and one across a first line, warm as cold',
    );
}

// Tracking (LANGUAGE §6) is in every line's width: changing it live moves the middle
// paragraph's glyphs and breaks exactly as a cold compile does, and back again.
async function trackingLive() {
    const text = Array.from(
        { length: 6 },
        () => 'The pilots read the channel from the colour of the water.',
    ).join(' ');
    const source = Buffer.from(
        '\\style(set, tracking: 0.02em)\n' +
            `\\paginate(text){${text}\n\n\\block(set){${text}}\n\n${text}}\n`,
    );
    const session = await Session.start();
    try {
        await session.open(source);
        await session.render();
        const before = await session.facts();
        assert((await compiled(source)).equals(before));
        const at = source.indexOf('0.02em');
        await session.command('source', {
            changes: [{ from: at, to: at + '0.02em'.length, text: '0.12em' }],
        });
        await session.render();
        assert.equal(session.current.renderStatus, 0, session.current.diagnostic);
        const after = await session.facts();
        assert(!after.equals(before), 'wider tracking moves the glyphs');
        assert((await compiled(session.source)).equals(after), 'as a cold compile');
        await session.command('undo');
        await session.render();
        assert((await session.facts()).equals(before));
    } finally {
        await session.close();
    }
    console.log('PASS tracking live: a wider amount re-breaks as a cold compile, and back');
}

// A selection's format states (EDITOR_APP "Formats at a caret"): one question names the wrappers it
// asks about, each answered in the order asked with the worker's status for it.
async function formatStates() {
    const source = Buffer.from(
        '\\paginate(text){Plain \\strong{bold} and \\emph{leaning} text.}\n',
    );
    const session = await Session.start();
    try {
        await session.open(source);
        await session.render();
        const text = source.toString();
        const ask = (wrappers, needle) => {
            const from = Buffer.byteLength(text.slice(0, text.indexOf(needle)));
            return session.post('format-state', {
                kind: 'format',
                visual: false,
                state: 1,
                wrappers,
                from,
                to: from + Buffer.byteLength(needle),
                target: Array(10).fill('0'),
            });
        };
        // The buttons' four: Strong, Emphasis, Strike and Underline.
        const shown = ['strong', 'emphasis', 'strike', 'underline'].map((w) => WRAPPERS.indexOf(w));
        const bold = await ask(shown, 'bold');
        assert.deepEqual(Object.keys(bold).sort(), ['document', 'formats', 'revision']);
        // On is 2, off 1.
        assert.deepEqual(
            bold.formats.map((f) => [f.status, f.state]),
            [
                [0, 2],
                [0, 1],
                [0, 1],
                [0, 1],
            ],
        );
        const leaning = await ask([shown[1], shown[0]], 'leaning');
        assert.deepEqual(
            leaning.formats.map((f) => f.state),
            [2, 1],
            'answered in the order asked',
        );
        // None, one twice or one the engine has not: refused.
        for (const wrappers of [[], [0, 0], [WRAPPERS.length], undefined])
            await assert.rejects(ask(wrappers, 'bold'), /Invalid formatting intention/);
    } finally {
        await session.close();
    }
    console.log('PASS format states: one question for the wrappers it names, in their order');
}

async function paragraphStory() {
    const text = '\\paginate(text){A first paragraph.}\n';
    const session = await Session.start();
    try {
        await session.open(Buffer.from(text));
        await session.render();
        const at = text.indexOf('first');
        const ask = (story, from = at) =>
            session.post('paragraph-settings', {
                source: { from, to: from },
                ...(story === undefined ? {} : { story }),
            });
        const alone = await ask();
        assert.equal(alone.status, 0);
        assert.equal('story' in alone, false, 'a story only when named');
        const story = await session.post('story-settings', { story: 'text' });
        assert.equal(story.status, 0);
        const both = await ask('text');
        assert.deepEqual(both, { ...alone, story: { status: 0, composition: story.composition } });
        // A story refused leaves the paragraph answered, and a paragraph refused the story.
        const unknown = await ask('nosuch');
        assert.notEqual(unknown.story.status, 0);
        assert.deepEqual({ ...unknown, story: undefined }, { ...alone, story: undefined });
        const outside = await ask('text', 0);
        assert(outside.status !== 0 || outside.composition === null, 'no paragraph there');
        assert.deepEqual(outside.story, both.story);
        await assert.rejects(ask('1st'), /Invalid publication object ID/);
    } finally {
        await session.close();
    }
    console.log('PASS paragraph settings: the story named besides, each part with its own status');
}

try {
    await formatStates();
    await paragraphStory();
    await editorialDocument();
    await writtenPages();
    await pageCount();
    await runningHeads();
    await openTypeLive();
    await scriptsLive();
    await scriptsLiveOpenType();
    await trackingLive();
    await extensionAuthority();
    await generatedReport();
    await technicalArticle();
    await fixedCapacity();
    await conciseExamples();
    console.log('PASS acceptance documents');
} finally {
    await fs.rm(root, { recursive: true, force: true });
}
