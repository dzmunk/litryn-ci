// The commands on a value paragraphs share and on a field's expression (paragraph_settings.ts):
// Change for All Readers, Replace with Fixed Value and Show in Source.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { run, setup } from '../testing/paragraph_commands_fixture';

test('Change for All Readers writes the shared value’s definition', async () => {
    const { context, changes } = setup();
    assert.deepEqual(
        await run('value.set', context, { value: 'gap', expression: ' 8pt ', document: '1' }),
        { kind: 'ok' },
    );
    assert.deepEqual(changes, [
        {
            change: { kind: 'value-set', value: 'gap', expression: '8pt' },
            document: '1',
            revision: '4',
        },
    ]);
});

test('Replace with Fixed Value and Show in Source act on the expression where the revision shown has it', async () => {
    const { context, changes, session } = setup();
    // The panel's reading at each revision; the document moves on while the one at 4 is read.
    const asked: string[] = [];
    const at = async (revision: string) => {
        asked.push(revision);
        if (revision === '4') session.current.revision = '5';
        return { start: revision === '5' ? 121 : 120, from: 50, to: 59 };
    };
    assert.deepEqual(await run('value.fix', context, { at, document: '1' }), { kind: 'ok' });
    assert.deepEqual(asked, ['4', '5'], 'read again where the document changed meanwhile');
    const change = { kind: 'value-fix', starts: [121] };
    assert.deepEqual(changes, [{ change, document: '1', revision: '5' }]);
    const seen: unknown[] = [];
    Object.assign(context.services, {
        showSource: () => {},
        usePane: (pane: string) => void seen.push(pane),
        source: {
            composing: false,
            show: (from: number, to: number) => void seen.push([from, to]),
            focus: () => {},
        },
    });
    const where = async () => ({ start: 7, from: 3, to: 9 });
    await run('value.show-source', context, { at: where, document: '1' });
    assert.deepEqual(seen, [[3, 9], 'source']);
    const none = { kind: 'refused', reason: 'This field is not written as an expression.' };
    assert.deepEqual(
        await run('value.fix', context, { at: async () => null, document: '1' }),
        none,
    );
    assert.equal(changes.length, 1, 'nothing written where the field is no expression any more');
});
