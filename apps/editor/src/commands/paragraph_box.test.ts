import { test } from 'node:test';
import assert from 'node:assert/strict';
import { run, setup } from '../testing/paragraph_commands_fixture';

test('an inset side is set and reset alone', async () => {
    const { context, changes } = setup();
    await run('paragraph.set', context, { field: 'inset-top', value: '0pt', document: '1' });
    await run('paragraph.reset', context, { field: 'inset-left', document: '1' });
    assert.deepEqual(
        changes.map((c) => c.change),
        [
            { box: { field: 'inset-top', value: '0' } },
            { box: { field: 'inset-left', value: '' } },
        ].map((part) => ({ kind: 'paragraph-fields', target: ['t'], action: 'set', ...part })),
    );
});

test('a rule is set, its width written in points, and Reset takes its paint or its width away', async () => {
    const { context, changes } = setup();
    await run('paragraph.set', context, { field: 'rule-top', value: 'black', document: '1' });
    await run('paragraph.set', context, { field: 'rule-top-width', value: '0.5pt', document: '1' });
    await run('paragraph.reset', context, { field: 'rule-top', document: '1' });
    await run('paragraph.reset', context, { field: 'rule-top-width', document: '1' });
    assert.deepEqual(
        changes.map((c) => (c.change as { box: unknown }).box),
        [
            { field: 'rule-top', value: 'black' },
            { field: 'rule-top-width', value: '0.5' },
            { field: 'rule-top', value: '' },
            { field: 'rule-top-width', value: '' },
        ],
    );
});

test('the box switch sends one checked action for the paragraph that is still selected', async () => {
    for (const on of [false, true]) {
        const { context, changes } = setup();
        assert.equal(
            (await run('paragraph.box', context, { document: 'other', on }))?.kind,
            'refused',
        );
        assert.deepEqual(changes, []);
        assert.deepEqual(await run('paragraph.box', context, { document: '1', on }), {
            kind: 'ok',
        });
        assert.deepEqual(changes, [
            {
                change: {
                    kind: 'paragraph-fields',
                    action: on ? 'box-on' : 'box-off',
                    target: ['t'],
                },
                document: '1',
                revision: '4',
            },
        ]);
    }
});

test('a selection across paragraphs cannot overwrite their individual paints', async () => {
    const { context, changes } = setup({ paragraphs: 2 });
    const result = await run('paragraph.box', context, { document: '1', on: false });
    assert.equal(result?.kind, 'refused');
    assert.deepEqual(changes, []);
});
