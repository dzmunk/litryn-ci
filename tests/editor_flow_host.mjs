// The one flow model through the real shared host and native worker: every
// publication shape, generated page identities, the one Continuation control,
// flow_set, page-order units, independent flows, removed spellings and visible
// continuation failures.
import assert from 'node:assert/strict';
import path from 'node:path';
import fs from 'node:fs/promises';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { createEditorHost } from '../apps/editor/host/session.mjs';
import { VERSION } from '../apps/editor/host/protocol_constants.mjs';
import { storySource } from './story_fixture.mjs';

const worker = new EditorWorker(path.resolve(process.argv[2]), [
    'Tinos',
    ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
]);
const starter = await fs.readFile('examples/starters/blank.litryn');
const host = await createEditorHost({
    worker,
    starter,
    manifest: { workerProtocol: VERSION },
    fontIdentities: [],
});
const writer = 'story-flow-writer-aaaaaaaaa',
    page = 'story-flow-page-aaaaaaaaaaa';
const paragraph =
    'Continuation places complete lines in the body frames of generated pages, in order, without searching unrelated frames. ';
const long = (n) => Array(n).fill(paragraph.trim()).join('\n\n');
try {
    let current = await host.post('lease', { writer, page });
    // New opens the starter's empty story on its first generated page, trusted and current.
    assert(current.trusted);
    assert.equal(current.source, starter.toString('base64'));
    assert.equal(current.compositionView, 'Publication');
    const post = (route, extra = {}) =>
        host.post(route, {
            writer,
            page,
            document: current.document,
            revision: current.revision,
            ...extra,
        });
    const command = async (kind, extra = {}) =>
        (current = await post('command', {
            kind,
            sequence: String(BigInt(current.highWater) + 1n),
            ...extra,
        }));
    const graph = async () => {
        const reply = await post('publishing-state');
        assert.equal(reply.status, 0);
        assert.equal(reply.publishing.outcome, 0);
        return reply.publishing;
    };
    const render = async () => {
        current = await post('render', { story: null, sections: true });
        assert.equal(current.preview, 'current');
        return current;
    };
    const open = async (source, name = 'Flow.litryn') => {
        current = await post('open', {
            sequence: String(BigInt(current.highWater) + 1n),
            bytes: Buffer.from(source).toString('base64'),
            name,
        });
        await command('trust');
        await render();
    };
    const text = () => Buffer.from(current.source, 'base64').toString();
    const ids = (state) => state.pages.map((p) => p.id);
    const facts = async () => {
        await render();
        const reply = await post('layout-facts', { publication: current.artifact.publication });
        assert.equal(reply.status, 0);
        return reply.facts;
    };
    const preflight = async () => {
        await render();
        const reply = await post('preflight', { publication: current.artifact.publication });
        assert.equal(reply.status, 0);
        return reply.preflight;
    };
    // Retired routes and options refuse instead of silently degrading.
    await assert.rejects(post('conversion-preview'), /./);

    await render();
    // flow.failed names only a failing flow.
    assert.deepEqual(
        { ...current.flow, passes: 0 },
        {
            outcome: 'ready',
            failed: null,
            passes: 0,
            unplaced: 0,
        },
    );
    let state = await graph();
    assert.equal('mainStory' in state, false);
    assert.equal(state.stories[0].id, 'text');
    assert.equal('main' in state.stories[0], false);
    assert.equal(state.flows.length, 1);
    assert.equal(state.flows[0].id, 'text');
    assert.equal('implicit' in state.flows[0], false);
    assert.equal(state.stories[0].flow, 0);
    // Generated identity is `@flow/N`, not a display number.
    assert.deepEqual(
        state.pages.map((p) => [p.id, p.flow, p.occurrence]),
        [['@text/1', 0, 1]],
    );
    assert(state.frames.every((frame) => frame.generated && frame.flow === 0));

    // Empty source: no story, no flow and no page, with nothing written to source.
    await open('');
    state = await graph();
    assert.deepEqual(ids(state), []);
    assert.equal(state.stories.length, 0);
    assert.equal(state.flows.length, 0);
    assert.equal(text(), '');
    assert.equal(current.flow.unplaced, 0);

    // A story grows its flow; the body is 171.9mm x 258.9mm, A4 less 0.75in margins.
    const report = long(40)
        .split('\n\n')
        .map((p) => p + ' ' + p + ' ' + p)
        .join('\n\n');
    const reportSource = storySource('', report);
    await open(reportSource, 'Report.litryn');
    assert.equal(current.flow.outcome, 'ready');
    state = await graph();
    const generated = state.pages.length;
    assert(generated >= 2, `expected generated pages, got ${generated}`);
    assert.deepEqual(
        ids(state),
        Array.from({ length: generated }, (_, i) => `@text/${i + 1}`),
    );
    assert.equal(state.flows[0].occurrences, generated);
    const reportFacts = await facts();

    // \paginate(text) with no other field is exactly the language defaults.
    await open(
        storySource('', report, {
            pages: 'size:a4,margin:0.75in,gutter:4mm',
        }),
    );
    state = await graph();
    assert.deepEqual(ids(state).length, generated);
    assert.equal(current.flow.unplaced, 0);
    // `main` is an ordinary story name with the same layout and no other meaning.
    await open(storySource('', report, { id: 'main' }));
    state = await graph();
    assert.deepEqual(ids(state).length, generated);

    // Editing the flow writes only the changed field; Undo restores.
    await open(reportSource, 'Report.litryn');
    const before = current.source;
    await command('flow-set', { flow: 'text', field: 'columns', columns: 2 });
    assert.equal(current.status, 0);
    assert.equal(text(), reportSource.replace('\\paginate(text)', '\\paginate(text, columns: 2)'));
    await render();
    state = await graph();
    assert.equal(state.flows[0].columns, 2);
    assert(state.frames.filter((f) => f.generated).every((f) => f.columns === 2));
    assert(!state.flows[0].columnBalance);
    // `column-balance`: on writes it true, every generated frame takes it; off removes it.
    await command('flow-set', { flow: 'text', field: 'column-balance', balance: true });
    assert.equal(current.status, 0);
    assert.equal(
        text(),
        reportSource.replace(
            '\\paginate(text)',
            '\\paginate(text, column-balance: true, columns: 2)',
        ),
    );
    await render();
    state = await graph();
    assert(state.flows[0].columnBalance);
    assert(state.frames.filter((f) => f.generated).every((f) => f.columnBalance));
    for (const shape of [
        { field: 'column-balance' },
        { field: 'column-balance', balance: 1 },
        { field: 'column-balance', balance: true, columns: 2 },
        { field: 'columns', columns: 2, balance: true },
    ])
        await assert.rejects(
            command('flow-set', { flow: 'text', ...shape }),
            /Invalid flow change/,
        );
    await command('flow-set', { flow: 'text', field: 'column-balance', balance: false });
    assert.equal(current.status, 0);
    assert.equal(text(), reportSource.replace('\\paginate(text)', '\\paginate(text, columns: 2)'));
    state = await graph();
    assert(!state.flows[0].columnBalance);
    await command('flow-set', {
        flow: 'text',
        field: 'margin.left',
        value: { numerator: '1', denominator: '1' },
    });
    assert.equal(current.status, 0);
    state = await graph();
    assert.deepEqual(state.flows[0].lengths[5], {
        numerator: '1',
        denominator: '1',
        negative: false,
    });
    await assert.rejects(
        command('flow-set', { flow: 'text', field: 'columns', columns: 0 }),
        /Invalid flow change/,
    );
    await assert.rejects(
        command('flow-set', { flow: 'text', field: 'width', columns: 2 }),
        /Invalid flow change/,
    );
    // A named paper (`size:`): 1 to 8 in a3 … tabloid order, 0 removes it; the
    // pages take that paper exactly.
    await command('flow-set', { flow: 'text', field: 'size', columns: 3 });
    assert.equal(current.status, 0);
    assert(text().includes('\\paginate(text, size: a5,'), text());
    state = await graph();
    assert.deepEqual(
        state.flows[0].lengths.slice(0, 2).map((q) => `${q.numerator}/${q.denominator}`),
        ['740/127', '1050/127'],
    );
    for (const shape of [
        { field: 'size', columns: 9 },
        { field: 'size', columns: -1 },
        { field: 'size' },
        { field: 'size', columns: 1, value: { numerator: '1', denominator: '1' } },
    ])
        await assert.rejects(
            command('flow-set', { flow: 'text', ...shape }),
            /Invalid flow change/,
        );
    await command('flow-set', { flow: 'text', field: 'size', columns: 0 });
    assert.equal(current.status, 0);
    assert(!text().includes('size:'), text());
    for (let i = 0; i < 6; ++i) await command('undo');
    assert.equal(current.source, before);
    await render();
    state = await graph();
    assert.equal(state.flows[0].columns, 1);
    assert.equal(state.pages.length, generated);

    // Layout depends on source, never on edit history: facts after an edit and its
    // Undo equal the facts of a fresh session of the same bytes.
    const end = reportSource.lastIndexOf('\n}');
    await command('source', { changes: [{ from: end, to: end, text: '\n\n' + long(40) }] });
    await render();
    assert((await graph()).pages.length > generated);
    await command('undo');
    assert.equal(current.source, before);
    await render();
    assert.equal((await graph()).pages.length, generated);
    assert.equal(await facts(), reportFacts);

    // A fixed flyer has no flow and no phantom page; nothing blocks.
    await open(
        '\\page(flyer,width:8.5in,height:11in){\n' +
            '  \\frame(block,x:1in,y:1in,width:6.5in,height:3in)\n' +
            '}\n' +
            '\\story(notice,through:[block]){\\strong{Open studio}.}\n' +
            '\n',
    );
    state = await graph();
    assert.equal(state.flows.length, 0);
    assert.deepEqual(ids(state), ['flyer']);
    assert.equal(current.flow.unplaced, 0);
    assert.equal((await preflight()).blocked, 0);

    // Mixed publication: a story beside a page is unplaced, not appended. It stays
    // valid content, is visible in the reply, and blocks preflight until placed.
    await open(
        '\\page(back,width:6in,height:9in)\n\\story(text,through:[]){A story with no place.}\n',
    );
    state = await graph();
    assert.deepEqual(ids(state), ['back']);
    assert.equal(state.stories[0].firstFrame, null);
    assert.equal(current.flow.unplaced, 1);
    let checked = await preflight();
    assert.equal(checked.blocked, 1);
    assert(checked.flags[0] & 2, 'unplaced');

    // Cover, body, back: the paginate's pages sit at its declaration position.
    await open(
        '\\page(cover,width:6in,height:9in)\n\\paginate(body){\n' +
            long(30) +
            '\n}\n\\page(back,width:6in,height:9in)\n',
    );
    state = await graph();
    const body = state.pages.filter((p) => p.flow === 0);
    assert(body.length >= 2);
    assert.equal(state.pages[0].id, 'cover');
    assert.equal(state.pages.at(-1).id, 'back');
    assert.deepEqual(
        body.map((p) => p.id),
        body.map((_, i) => `@body/${i + 1}`),
    );

    // Every frame has one text owner: a frame no story lists is left out, its problem located
    // at the frame, the rest composing, and the source stays exactly as written.
    const framed = [
        '\\page(cover, width: 6in, height: 9in){',
        '  \\frame(lead,x:0.75in,y:1in,width:4.5in,height:2in)',
        '}',
        '\\paginate(article){' + long(20) + '}',
        '',
    ].join('\n');
    current = await post('open', {
        sequence: String(BigInt(current.highWater) + 1n),
        bytes: Buffer.from(framed).toString('base64'),
        name: 'Article.litryn',
    });
    await command('trust');
    current = await post('render', { story: null, sections: true });
    assert.equal(current.preview, 'current');
    const refusedFlow = (current.problems ?? []).find((p) => p.code === 3047);
    assert(refusedFlow, JSON.stringify(current.problems));
    assert(framed.slice(refusedFlow.from).startsWith('(lead'));
    assert.equal(text(), framed);

    // Two independent paginates: each sized once in page order; editing one text
    // changes only its own group's count.
    const two = [
        '\\paginate(a){' + long(8) + '}',
        '\\page(between,width:6in,height:9in)',
        '\\paginate(b){' + long(20) + '}',
        '',
    ].join('\n');
    await open(two);
    assert.equal(current.flow.outcome, 'ready');
    assert(current.flow.passes === 0 || current.flow.passes === 2);
    state = await graph();
    const counts = (s) => s.flows.map((f) => f.occurrences);
    const [a0, b0] = counts(state);
    assert(a0 >= 1 && b0 >= 1);
    assert.equal(state.pages.length, a0 + 1 + b0);
    assert.deepEqual(state.pages[a0].id, 'between');
    const twoBefore = current.source,
        at = two.indexOf('}\n\\page(between');
    await command('source', { changes: [{ from: at, to: at, text: '\n\n' + long(30) }] });
    await render();
    assert(current.flow.passes === 0 || current.flow.passes === 2);
    state = await graph();
    const [a1, b1] = counts(state);
    assert(a1 > a0, `first flow grows: ${a0} -> ${a1}`);
    assert.equal(b1, b0, 'second flow keeps its count');
    assert.equal(state.pages[a1].id, 'between');
    await command('undo');
    assert.equal(current.source, twoBefore);
    await render();
    assert.deepEqual(counts(await graph()), [a0, b0]);

    // A problem outside text: left out and located, explained through the problem list, the
    // rest composing and the source kept.
    for (const [source, code, spelled] of [
        ['\\story(s,through:[],nonsense:t){A}\n', 3018, 'nonsense:t'],
        // Root content has no owner: located, and the bytes stay exactly as written.
        ['\n\nRoot prose.\n', 3005, 'Root prose.'],
        ['\n{Content.}\n', 3006, '{Content.}'],
        ['\n\\strong{Call.}\n', 3321, '\\strong{Call.}'],
        ['\n\\nosuch{Call.}\n', 3007, '\\nosuch{Call.}'],
    ]) {
        current = await post('open', {
            sequence: String(BigInt(current.highWater) + 1n),
            bytes: Buffer.from(source).toString('base64'),
            name: 'Refused.litryn',
        });
        await command('trust');
        current = await post('render', { story: null, sections: true });
        assert.equal(current.preview, 'current');
        const problems = current.problems ?? [];
        const problem = problems.find((p) => p.code === code);
        assert(problem, `${code}: ${JSON.stringify(problems)}`);
        assert(source.slice(problem.from).startsWith(spelled), source);
        assert.equal(text(), source);
    }

    // A body too short for any line holds one on each page, over its foot: no text is left out, and
    // the first line's paragraph has the problem.
    const short = storySource(
        '\\style(basic,font-family:"Tinos",font-size:24pt)\n\\document(style:basic)\n',
        paragraph,
        {
            pages: 'height:1in,margin:(top:0.45in,right:0in,bottom:0.45in,left:0in)',
        },
    );
    await open(short, 'Short.litryn');
    const { flow } = current;
    assert.equal(flow.outcome, 'ready');
    assert.equal(flow.unplaced, 0);
    assert.deepEqual(
        current.problems.map((p) => p.code),
        [3091],
    );
    // The flow report survives replies that make no render: the session's state keeps it, and a
    // query's answer carries none (EDITOR_APP "Replies").
    const query = await post('publishing-state');
    assert.equal(query.flow, undefined);
    assert.deepEqual(host.snapshot().flow, flow);

    // Dispatch is one at a time (EDITOR_APP "Protocol"): requests made while one is served are
    // served after it, in the order made, never refused for it. A completion and the reads its
    // publication starts, with a reveal and an Open made meanwhile: each is answered, the Open
    // last, and the reads before it at the document they named.
    {
        await open(storySource('', long(40)), 'Queued.litryn');
        const at = current,
            asked = { writer, page, document: at.document, revision: at.revision };
        const order = [];
        const served = (name, route, body) =>
            host.post(route, { ...asked, ...body }).then((reply) => {
                order.push(name);
                return reply;
            });
        const replies = await Promise.all([
            served('completion', 'render', { sections: true, complete: true }),
            served('graph', 'publishing-state'),
            served('outline', 'outline'),
            served('reveal', 'reveal', {
                kind: 'format',
                visual: false,
                wrapper: 0,
                state: 0,
                from: 0,
                to: 0,
                target: Array(10).fill('0'),
            }),
            served('open', 'open', {
                sequence: String(BigInt(at.highWater) + 1n),
                bytes: Buffer.from(storySource('', long(2))).toString('base64'),
                name: 'Opened.litryn',
            }),
        ]);
        assert.deepEqual(order, ['completion', 'graph', 'outline', 'reveal', 'open']);
        for (const reply of replies.slice(0, 4)) assert.equal(reply.document, at.document);
        assert.equal(replies[1].publishing.outcome, 0);
        assert.notEqual(replies[4].document, at.document, 'the Open is served after them');
        current = replies[4];
    }
    // A request whose page has gone (its connection closed) while it waited for its turn is
    // dropped when the turn comes, never served: an edit it carried is not made, and the
    // requests after it are served.
    {
        const at = current,
            asked = { writer, page, document: at.document, revision: at.revision };
        const gone = new AbortController();
        const completion = host.post('render', { ...asked, sections: true, complete: true });
        const edit = host.post(
            'command',
            {
                ...asked,
                kind: 'source',
                sequence: String(BigInt(at.highWater) + 1n),
                changes: [{ from: 0, to: 0, text: 'Gone ' }],
            },
            gone.signal,
        );
        const outline = host.post('outline', asked);
        gone.abort();
        await completion;
        await assert.rejects(edit, /The page is gone/);
        const read = await outline;
        assert.equal(read.status, 0);
        assert.equal(read.revision, at.revision, 'the edit of the page that went was never made');
        assert.equal(host.snapshot().revision, at.revision);
    }
    // The publication shown stays current while a completion of its own revision is made: the
    // state read meanwhile says so, never outdated.
    {
        const at = current;
        assert.equal(host.snapshot().preview, 'current');
        let done = false;
        const completion = host
            .post('render', {
                writer,
                page,
                document: at.document,
                revision: at.revision,
                sections: true,
                complete: true,
            })
            .finally(() => (done = true));
        const seen = new Set();
        while (!done) {
            seen.add(host.snapshot().preview);
            await new Promise((resolve) => setImmediate(resolve));
        }
        assert.equal((await completion).preview, 'current');
        assert.deepEqual(
            [...seen],
            ['current'],
            'a completion keeps the shown publication current',
        );
    }
    // The pages a request asks for (EDITOR_APP "Protocol") reach the worker requests serving it
    // alone, never a later one; an ask that names no page refuses.
    {
        const at = current,
            asked = { writer, page, document: at.document, revision: at.revision };
        const seen = [];
        const request = worker.request;
        worker.request = function (...args) {
            seen.push([...this.ask]);
            return request.apply(this, args);
        };
        try {
            const render = await host.post('render', { ...asked, sections: true, ask: [0, 1] });
            assert.equal(render.status, 0);
            assert(seen.length && seen.every(([a, b]) => a === 0 && b === 1), `${seen}`);
            seen.length = 0;
            assert.equal((await host.post('outline', asked)).status, 0);
            assert(seen.length && seen.every(([a, b]) => a === 0 && b === 0), `${seen}`);
            for (const ask of [[1, 1], [2, 1], [-1, 1], [0], 'page']) {
                await assert.rejects(
                    host.post('render', { ...asked, sections: true, ask }),
                    /Invalid ask/,
                );
                assert.deepEqual(worker.ask, [0, 0]);
            }
        } finally {
            worker.request = request;
        }
    }
    // Find (EDITOR_APP "Find"): one request answers every match's place in the publication shown,
    // on its JSON field; ranges out of order refuse.
    {
        const source = storySource('', long(40)),
            word = 'searching';
        await open(source, 'Find.litryn');
        const asked = { writer, page, document: current.document, revision: current.revision };
        const ranges = [];
        for (let from = source.indexOf(word); from >= 0; from = source.indexOf(word, from + 1))
            ranges.push([from, from + word.length]);
        const reply = await host.post('find', { ...asked, ranges });
        assert.equal(reply.status, 0);
        assert.equal(reply.found.found.length, 40);
        assert(reply.found.found.every(([k], i) => k === i));
        await assert.rejects(
            host.post('find', { ...asked, ranges: ranges.slice(0, 2).reverse() }),
            /Invalid find ranges/,
        );
    }
} finally {
    worker.close();
}
console.log('editor flow host: ok');
