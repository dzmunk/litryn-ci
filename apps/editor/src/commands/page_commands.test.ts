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
