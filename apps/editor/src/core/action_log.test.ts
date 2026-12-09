import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createActionLog } from './action_log';

// The action log (EDITOR_APP "Problem reports"): spans begin at idle moments with the source they
// start from, typing joins, the ring keeps two spans, and another document starts it afresh.
function setup(limit = 3) {
    const doc = { document: '1', revision: 'r0', name: 'a.litryn', source: 'AA==' };
    let idle = true;
    const log = createActionLog(
        {
            current: () => doc,
            idle: () => idle,
            command: (id) => (id === 'edit.undo' ? { menu: 'menu.edit', test: 'edit.undo' } : {}),
        },
        limit,
    );
    const key = (key: string, extra: Partial<KeyboardEvent> = {}) =>
        ({
            key,
            isTrusted: true,
            isComposing: false,
            shiftKey: false,
            ctrlKey: false,
            altKey: false,
            metaKey: false,
            ...extra,
        }) as KeyboardEvent;
    return { doc, log, key, setIdle: (v: boolean) => (idle = v) };
}

test('typing joins; keys, pastes and commands are recorded by name', () => {
    const { log, key } = setup(10);
    log.text('a', true);
    log.text('b', true);
    log.key(key('ArrowLeft', { shiftKey: true }));
    log.key(key('q')); // a printable key arrives as text, not as a key
    log.key(key('c', { ctrlKey: true }));
    log.text('x', false);
    log.command('edit.undo');
    log.command('help.about');
    assert.deepEqual(log.spans()[0].actions, [
        { type: 'ab' },
        { key: 'ArrowLeft', with: ['Shift'] },
        { key: 'c', with: ['Control'] },
        { paste: 'x' },
        { command: 'edit.undo', menu: 'menu.edit', test: 'edit.undo' },
    ]);
});

test('spans begin at idle moments with their source; the ring keeps two', () => {
    const { doc, log, key, setIdle } = setup(2);
    for (let k = 0; k < 6; k++) {
        doc.revision = `r${k}`;
        doc.source = `s${k}`;
        log.key(key('ArrowRight'));
    }
    const spans = log.spans();
    assert.equal(spans.length, 2);
    assert.deepEqual(
        spans.map((s) => [s.revision, s.source, s.actions.length]),
        [
            ['r2', 's2', 2],
            ['r4', 's4', 2],
        ],
    );
    // With no idle moment a span grows to four times its limit, then the log ends.
    setIdle(false);
    for (let k = 0; k < 7; k++) log.key(key('ArrowRight'));
    assert.equal(log.spans().length, 0);
    setIdle(true);
    log.key(key('ArrowRight'));
    assert.equal(log.spans().length, 1);
    // Another document begins the log afresh.
    doc.document = '2';
    log.key(key('ArrowLeft'));
    assert.deepEqual(
        log.spans().map((s) => s.document),
        ['2'],
    );
});
