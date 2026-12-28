import { test } from 'node:test';
import assert from 'node:assert/strict';
import { refusal } from '../../messages/say';
import type { Snapshot } from '../../protocol';
import { UNKNOWN_COMMAND } from '../../edits/problem_fixes';
import { declaredCommands } from './declared_commands';

const schema = JSON.stringify({
    commands: [{ name: 'greet', subject: '', takes: 'none', inputs: [{ name: 'who' }] }],
});

// A session whose state the test sets, answering the schema query as the session does: refused
// unless idle, else with the schema.
function session() {
    const s = {
        current: {
            document: 'd',
            revision: '1',
            libraryGeneration: 0,
            problems: [{ code: UNKNOWN_COMMAND, from: 0, to: 5 }],
        } as unknown as Snapshot,
        busy: false,
        querying: false,
        pending: [] as unknown[],
        disconnected: false,
        sourceComposition: false,
        asked: 0,
        queryCommandSchema: async () => {
            s.asked++;
            if (s.busy || s.querying || s.pending.length) throw refusal('editor.still-updating');
            return { document: '1', revision: '1', status: 0, commandSchema: schema };
        },
    };
    return s;
}

const settle = () => new Promise((done) => setTimeout(done, 0));

test('a revision rendered with its edit is asked once the session is idle', async () => {
    const s = session();
    let redrawn = 0;
    const known = declaredCommands(s as never);
    const redraw = () => redrawn++;
    const declared = () => known(redraw);
    // A Source edit whose render rides in its exchange: the shell is drawn while it is busy.
    s.busy = true;
    assert.deepEqual(declared(), []);
    await settle();
    assert.equal(s.asked, 0, 'not asked while the session is busy');
    s.busy = false;
    assert.deepEqual(declared(), []);
    await settle();
    assert.equal(s.asked, 1);
    assert.equal(redrawn, 1, 'what was drawn without them is drawn again, once');
    assert.deepEqual(declared(), [{ name: 'greet', options: ['who'] }]);
    declared();
    await settle();
    assert.equal(s.asked, 1, 'asked once a revision');
});

test('a refused reply is asked again at the next drawing', async () => {
    const s = session();
    const known = declaredCommands(s as never);
    const declared = () => known(() => {});
    // Idle when drawn, busy by the time the query arrives.
    const query = s.queryCommandSchema;
    s.queryCommandSchema = () => {
        s.busy = true;
        return query();
    };
    declared();
    await settle();
    assert.equal(s.asked, 1);
    s.queryCommandSchema = query;
    s.busy = false;
    declared();
    await settle();
    assert.equal(s.asked, 2);
    assert.deepEqual(declared(), [{ name: 'greet', options: ['who'] }]);
});

test('a failed reply is the revision answer, and a new revision is asked', async () => {
    const s = session();
    s.queryCommandSchema = async () => {
        s.asked++;
        throw Error('host failure');
    };
    const known = declaredCommands(s as never);
    const declared = () => known(() => {});
    declared();
    await settle();
    declared();
    await settle();
    assert.equal(s.asked, 1, 'a failure is not asked again for its revision');
    (s.current as { revision: string }).revision = '2';
    declared();
    await settle();
    assert.equal(s.asked, 2);
});
