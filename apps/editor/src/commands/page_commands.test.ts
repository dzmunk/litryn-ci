import { test } from 'node:test';
import assert from 'node:assert/strict';
import { Refusal } from '../messages/say';
import { pagePropertySpecs } from './page_commands';
import type { CommandContext } from './registry';

const run = (id: string, context: CommandContext, arg: unknown) =>
    pagePropertySpecs.find((spec) => spec.id === id)!.run!(context, arg);

/** A context whose session records each change and refuses when told to. */
function setup(refuse: string | null = null) {
    const changes: unknown[] = [];
    const context = {
        services: {
            session: {
                current: { document: '1', revision: '4' },
                pending: [],
                busy: false,
                wantedRender: false,
                disconnected: false,
                waitSlot: async () => {},
                changePublishing: async (intent: unknown) => {
                    if (refuse) throw new Refusal(refuse);
                    changes.push(intent);
                },
            },
            input: { continuation: { active: false }, interrupt() {} },
            source: { composing: false },
            publication: { frame: {}, upToDate: () => true },
            onPage: () => false,
        },
    } as unknown as CommandContext;
    return { context, changes };
}
const paginate = (field: string, value: string) => ({ paginate: 'body', field, value });

test('a paginate field is one flow change: lengths exact in any unit, columns, paper, balance', async () => {
    const { context, changes } = setup();
    await run('paginate.set', context, paginate('margin.left', '1.25in'));
    await run('paginate.set', context, paginate('width', '210mm'));
    await run('paginate.set', context, paginate('columns', '2'));
    await run('paginate.set', context, paginate('size', '0'));
    await run('paginate.set', context, paginate('column-balance', 'false'));
    const base = { kind: 'flow-set', flow: 'body' };
    assert.deepEqual(changes, [
        // Each length carries the unit it was typed in, which the source writes.
        { ...base, field: 'margin.left', value: { numerator: '5', denominator: '4' }, unit: 'in' },
        { ...base, field: 'width', value: { numerator: '1050', denominator: '127' }, unit: 'mm' },
        { ...base, field: 'columns', columns: 2 },
        { ...base, field: 'size', columns: 0 },
        { ...base, field: 'column-balance', balance: false },
    ]);
});

test('a paginate value the planner cannot take is refused before the session', async () => {
    const { context, changes } = setup();
    for (const [field, value] of [
        ['gutter', '6'],
        ['columns', '4294967295'],
        ['columns', '0'],
        ['columns', '1.5'],
        ['size', '9'],
    ]) {
        const outcome = await run('paginate.set', context, paginate(field!, value!));
        assert.equal((outcome as { kind: string }).kind, 'refused', `${field} ${value}`);
    }
    assert.equal(changes.length, 0);
});

test('numbering is written on its owner; a book says where its settings are', async () => {
    const { context, changes } = setup();
    await run('page.set-numbering', context, {
        owner: 'front',
        field: 'numbering',
        value: 'roman',
    });
    assert.deepEqual(changes, [
        { kind: 'page-numbering', owner: 'front', field: 'numbering', value: 'roman' },
    ]);
    const book = await run(
        'page.set-numbering',
        setup('In a book, front is chapter.litryn’s').context,
        {
            owner: 'front',
            field: 'start',
            value: '3',
        },
    );
    assert.deepEqual(book, { kind: 'refused', reason: 'In a book, front is chapter.litryn’s' });
});

/** A context whose state holds a cover page, then a page of the paginate guide, and the margins
 * given; it records events and notices. */
function marginSetup(margins: unknown[], page: { id: string }) {
    const events: unknown[] = [];
    const notices: unknown[] = [];
    const { context, changes } = setup();
    const graph = {
        outcome: 0,
        margins,
        pages: [
            { id: 'cover', flow: null, opening: 'page', side: null },
            { id: 'guide/1', flow: 0, opening: 'flow', side: null },
        ],
        flows: [{ id: 'guide' }],
        nodes: [],
    };
    Object.assign(context, {
        state: () => ({
            session: { document: '1' },
            selection: { page: page.id },
            model: { publishing: { key: { document: '1' }, graph } },
        }),
        events: { emit: (...e: unknown[]) => events.push(e) },
        notify: (text: string) => notices.push(text),
    });
    const run = (id: string) => pagePropertySpecs.find((s) => s.id === id)!.run!(context);
    return { run, changes, events, notices };
}
const slots = (...kinds: [string, string][]) =>
    kinds.map(([kind, text]) => ({ kind, text, start: 0, length: 0 }));
const unset: [string, string] = ['unset', ''];

test('Insert › Page Number writes the footer the page shows, or ends each text with the number', async () => {
    const margins: unknown[] = [];
    const { run, changes } = marginSetup(margins, { id: 'cover' });
    // Nothing written: the document's footer.
    await run('insert.page-number');
    margins.push({
        owner: 'document',
        index: 0,
        field: 'footer',
        slots: slots(unset, ['none', ''], unset, unset, ['text', 'Draft']),
    });
    // The document's footer there: each text ends with the number.
    await run('insert.page-number');
    const footer = { kind: 'margin-text', owner: '', field: 'footer' };
    assert.deepEqual(changes, [
        { ...footer, slots: [{ text: '\\page-number' }, null, null, null, null] },
        { ...footer, slots: [null, 'none', null, null, { text: 'Draft \\page-number' }] },
    ]);
});

test('on a paginate’s page whose footer holds the number, Insert says so; Header is the document’s', async () => {
    const margins = [
        {
            owner: 'flow',
            index: 0,
            field: 'footer',
            slots: slots(['text', 'Page \\page-number'], unset, unset, unset, unset),
        },
    ];
    const { run, changes, events, notices } = marginSetup(margins, { id: 'guide/1' });
    const shown = await run('insert.page-number');
    assert.equal((shown as { kind: string }).kind, 'refused');
    // A footer already written takes Properties' field; an unwritten header is the document's,
    // written empty.
    await run('insert.footer');
    await run('insert.header');
    assert.deepEqual(changes, [
        {
            kind: 'margin-text',
            owner: '',
            field: 'header',
            slots: [{ text: '' }, null, null, null, null],
        },
    ]);
    assert.deepEqual(notices, [
        "This page's footer already has a page number. It's written in the paginate guide.",
    ]);
    assert.deepEqual(events, [
        ['show-document'],
        ['edit-margin-text', 'footer'],
        ['show-document'],
        ['edit-margin-text', 'header'],
    ]);
});

test("a page's decorations are planned on the source as it is now; composing refuses", async () => {
    const owners = [
        { kind: 'page', id: 'p' },
        { kind: 'artwork', id: 'base' },
        { kind: 'artwork', id: 'band' },
    ];
    const instance = { owner: 0, kind: 'instance', id: '', depth: 0, on: 'all', artwork: 1 };
    const page = { id: 'p', flow: null, inherits: false, written: null };
    const held = { outcome: 0, pages: [page], flows: [], owners, nodes: [] as unknown[] };
    // Since the panel read it, the page took `base`.
    const now = { ...held, nodes: [instance] };
    const { context, changes } = setup();
    let model = { key: { document: '1', revision: '3' }, graph: held };
    Object.assign(context, { state: () => ({ model: { publishing: model } }) });
    Object.assign(context.services, {
        queries: {
            publishing: async () => {
                model = { key: { document: '1', revision: '4' }, graph: now };
            },
        },
    });
    const ask = { document: '1', page: 'p', artwork: 'band', action: 'add' };
    assert.deepEqual(await run('page.decorate', context, ask), { kind: 'ok' });
    assert.deepEqual(changes, [
        { kind: 'owner-decorations', owner: 'p', decorations: ['base', 'band'] },
    ]);
    const removed = await run('page.decorate', context, {
        ...ask,
        artwork: '',
        action: 'remove-last',
    });
    assert.deepEqual(changes.at(-1), { kind: 'owner-decorations', owner: 'p', decorations: [] });
    assert.deepEqual(removed, { kind: 'ok' });
    (context.services as unknown as { source: { composing: boolean } }).source.composing = true;
    const composing = await run('page.decorate', context, ask);
    assert.equal((composing as { kind: string }).kind, 'refused');
    assert.equal(changes.length, 2);
    // Another document's ask changes nothing.
    (context.services as unknown as { source: { composing: boolean } }).source.composing = false;
    const other = await run('page.decorate', context, { ...ask, document: '2' });
    assert.equal((other as { kind: string }).kind, 'refused');
    assert.equal(changes.length, 2);
});
