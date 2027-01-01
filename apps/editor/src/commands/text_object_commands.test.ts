import { test } from 'node:test';
import assert from 'node:assert/strict';
import { initialState, type MadeObject, type Subject, type TextObject } from '../state/slices';
import type { CommandContext } from './registry';
import { revealInText, textObjectSpecs } from './text_object_commands';
import { textSpecs } from './text_specs';

const group: TextObject = {
    story: 'body',
    figure: 1,
    page: 2,
    command: 'group',
    free: true,
    inLine: false,
    align: 'center',
    sized: true,
    outlined: false,
    source: [10, 52],
    options: [
        ['anchor', 'free', 17],
        ['x', '9pt', 26],
    ],
};

/** Objects this file does not write itself: one a call written here made, one of another file. */
const made: MadeObject[] = [
    { story: 'body', figure: 2, page: 2, command: 'plate', source: [60, 66], file: '' },
    { story: 'part', figure: 0, page: 0, command: 'mark', source: null, file: 'lib/part.litryn' },
];

/** A context at revision 4 of publication p, whose objects in text were read under `read`; once
 * the session settles they are read under `settles` (by default, still `read`). */
function setup(
    read = 'p',
    subject: Subject = { kind: 'nothing' },
    settles = read,
    outlined: readonly [number, number] | null = null,
) {
    const log: unknown[] = [];
    const state = initialState();
    const key = { document: '1', revision: '4', publication: read };
    let model = { ...state.model, textObjects: { key, objects: [group], made } };
    const context = {
        state: () => ({ ...state, model, selection: { ...state.selection, subject } }),
        notify: (text: string) => log.push(['notify', text]),
        services: {
            session: {
                current: { document: '1', revision: '4', artifact: { publication: 'p' } },
                pending: [],
                busy: false,
                wantedRender: false,
                renderSchedule: { pending: false },
                disconnected: false,
                waitSlot: async () => {},
                settled: async () => {
                    log.push('settled');
                    model = {
                        ...model,
                        textObjects: {
                            key: { ...key, publication: settles },
                            objects: [group],
                            made,
                        },
                    };
                },
                changePublishing: async (intent: unknown, document: string, revision: string) =>
                    void log.push([intent, document, revision]),
            },
            queries: { textObjects: async () => void log.push('read') },
            selectInText: (o: unknown) => log.push(['select', o]),
            showSource: (focus: string) => log.push(['show', focus]),
            source: {
                composing: false,
                show: (from: number, to: number) => log.push(['source', from, to]),
                focus: () => log.push('focus'),
            },
            input: { continuation: { active: false }, interrupt() {} },
            publication: { frame: {}, upToDate: () => true },
            onPage: () => false,
            outlined: () => outlined,
        },
    } as unknown as CommandContext;
    return { context, log };
}
const run = (id: string, context: CommandContext, arg?: unknown) =>
    [...textObjectSpecs, ...textSpecs].find((spec) => spec.id === id)!.run!(context, arg);

test('an option is written on the object read under the current publication', async () => {
    const { context, log } = setup();
    const outcome = await run('object.set-in-text', context, {
        document: '1',
        key: 'body 1',
        name: 'anchor',
        value: 'above',
    });
    assert.deepEqual(outcome, { kind: 'ok' });
    assert.deepEqual(log, [
        'read',
        [
            { kind: 'text-object-set', story: 'body', figure: 1, options: [['anchor', 'above']] },
            '1',
            '4',
        ],
    ]);
});

test("an alignment key writes the align of the object chosen, or of the Outline's", async () => {
    const written = (align: string) => [
        { kind: 'text-object-set', story: 'body', figure: 1, options: [['align', align]] },
        '1',
        '4',
    ];
    const subject: Subject = {
        kind: 'in-text',
        key: 'body 1',
        what: 'Group',
        page: 3,
        publication: 'p',
    };
    const chosen = setup('p', subject);
    assert.deepEqual(await run('type.align-end', chosen.context), { kind: 'ok' });
    assert.deepEqual(chosen.log, ['read', written('end')]);
    // Shown by the Outline alone, it is chosen with its alignment.
    const shown = setup('p', { kind: 'nothing' }, 'p', [10, 52]);
    assert.deepEqual(await run('type.align-start', shown.context), { kind: 'ok' });
    assert.deepEqual(shown.log, ['read', 'read', written('start'), 'read', ['select', subject]]);
    // A heading's entry is no object.
    const heading = setup('p', { kind: 'nothing' }, 'p', [0, 8]);
    assert.equal(
        ((await run('type.align-center', heading.context)) as { kind: string }).kind,
        'refused',
    );
    assert.deepEqual(heading.log, ['read']);
});

test('an object read under another publication, or not read, is refused unchanged', async () => {
    const stale = setup('old');
    const outcome = await run('object.set-in-text', stale.context, {
        document: '1',
        key: 'body 1',
        name: 'x',
        value: '1in',
    });
    assert.equal((outcome as { kind: string }).kind, 'refused');
    const gone = setup();
    const missing = await run('object.set-in-text', gone.context, {
        document: '1',
        key: 'body 7',
        name: 'x',
        value: '1in',
    });
    assert.equal((missing as { kind: string }).kind, 'refused');
    assert.deepEqual([...stale.log, ...gone.log], ['read', 'read'], 'read, and nothing sent');
});

test('a queued field cannot change the same object number in another document', async () => {
    const { context, log } = setup();
    const outcome = await run('object.set-in-text', context, {
        document: 'previous',
        key: 'body 1',
        name: 'width',
        value: '12pt',
    });
    assert.equal((outcome as { kind: string }).kind, 'refused');
    assert.deepEqual(log, ['read']);
});

test('choosing an object reads its publication first and names it with its page', async () => {
    const { context, log } = setup();
    assert.deepEqual(await run('object.select-in-text', context, 'body 1'), { kind: 'ok' });
    assert.deepEqual(log, [
        'read',
        ['select', { kind: 'in-text', key: 'body 1', what: 'Group', page: 3, publication: 'p' }],
    ]);
    const none = setup();
    await run('object.select-in-text', none.context, '');
    assert.deepEqual(none.log, [['select', null]], 'none chosen');
});

test('a choice asked while its publication is on its way waits for it, then reads it there', async () => {
    const { context, log } = setup('old', { kind: 'nothing' }, 'p');
    assert.deepEqual(await run('object.select-in-text', context, 'body 1'), { kind: 'ok' });
    assert.deepEqual(log, [
        'read',
        'settled',
        'read',
        ['select', { kind: 'in-text', key: 'body 1', what: 'Group', page: 3, publication: 'p' }],
    ]);
});

test('a choice is refused only where the publication it settled on has no such object', async () => {
    const gone = setup();
    const outcome = await run('object.select-in-text', gone.context, 'body 7');
    assert.deepEqual(outcome, {
        kind: 'refused',
        reason: 'That object is no longer in the document.',
    });
    assert.deepEqual(gone.log, ['read'], 'read once, nothing chosen');
    const unread = setup('old');
    const waited = await run('object.select-in-text', unread.context, 'body 1');
    assert.equal((waited as { kind: string }).kind, 'refused');
    assert.deepEqual(unread.log, ['read', 'settled', 'read'], 'one wait, then refused');
});

test('a choice asked after one still waiting takes its place', async () => {
    const { context, log } = setup('old', { kind: 'nothing' }, 'p');
    const first = run('object.select-in-text', context, 'body 1');
    const second = run('object.select-in-text', context, '');
    assert.deepEqual(await Promise.all([first, second]), [{ kind: 'ok' }, { kind: 'ok' }]);
    assert.deepEqual(
        log.filter((entry) => Array.isArray(entry)),
        [['select', null]],
        'the first waited, and chose nothing once the second was asked',
    );
});

test('an object offered is chosen while the person has chosen nothing since', async () => {
    const { context, log } = setup();
    const offer = (wanted: boolean) =>
        run('object.select-in-text', context, { key: 'body 1', wanted: () => wanted });
    assert.deepEqual(await offer(false), { kind: 'ok' });
    assert.deepEqual(log, ['read'], 'nothing chosen');
    await offer(true);
    assert.deepEqual(log.slice(1), [
        'read',
        ['select', { kind: 'in-text', key: 'body 1', what: 'Group', page: 3, publication: 'p' }],
    ]);
});

test('Show in Source shows the selected object’s whole command', async () => {
    const subject: Subject = {
        kind: 'in-text',
        key: 'body 1',
        what: 'Group',
        page: 3,
        publication: 'p',
    };
    const { context, log } = setup('p', subject);
    await import('./text_object_choice');
    assert.equal(revealInText(context), true);
    await new Promise((resolve) => setTimeout(resolve));
    assert.deepEqual(log, [['show', 'source'], ['source', 10, 52], 'focus']);
    const other = setup();
    assert.equal(revealInText(other.context), false, 'no object in text selected');
});

test('Float frees the chosen object where it stands, or puts a free one back in its line', async () => {
    const spec = (id: string) => textObjectSpecs.find((s) => s.id === id)!;
    const float = spec('object.float-in-text');
    const subject: Subject = {
        kind: 'in-text',
        key: 'body 1',
        what: 'Group',
        page: 3,
        publication: 'p',
    };
    const none = setup();
    assert.equal(float.hidden!(none.context.state()), true, 'shown only for an object in text');
    const free = setup('p', subject);
    assert.equal(float.hidden!(free.context.state()), false);
    assert.equal(float.checked!(free.context.state()), true, 'pressed for a free object');
    assert.deepEqual(await float.run!(free.context), { kind: 'ok' });
    assert.deepEqual(free.log, [
        'read',
        [
            { kind: 'text-object-set', story: 'body', figure: 1, options: [['anchor', 'inline']] },
            '1',
            '4',
        ],
    ]);
    const stale = setup('old', subject);
    assert.equal(typeof float.enabled!(stale.context.state()), 'string', 'not read: why not');
});

test('Delete on the action bar uses the exact in-text subject and refuses an older publication', async () => {
    const subject: Subject = {
        kind: 'in-text',
        key: 'body 1',
        what: 'Group',
        page: 1,
        publication: 'p',
    };
    const { context, log } = setup('p', subject);
    assert.deepEqual(await run('object.delete', context), { kind: 'ok' });
    assert.deepEqual(log, [
        'read',
        [{ kind: 'text-object-delete', story: 'body', figure: 1, publication: 'p' }, '1', '4'],
        ['select', null],
    ]);
    const stale = setup('p', { ...subject, publication: 'older' });
    assert.equal(((await run('object.delete', stale.context)) as { kind: string }).kind, 'refused');
    assert.deepEqual(stale.log, []);
});

test('an object a call made is chosen by its command; one pressed with no entry is said to be the document’s', async () => {
    const { context, log } = setup();
    assert.deepEqual(await run('object.select-in-text', context, 'body 2'), { kind: 'ok' });
    assert.deepEqual(log, [
        'read',
        [
            'select',
            {
                kind: 'made',
                key: 'body 2',
                what: 'plate',
                source: [60, 66],
                file: '',
                page: 3,
                publication: 'p',
            },
        ],
    ]);
    const own = setup();
    const pressed = { key: 'body 9', painted: true };
    assert.deepEqual(await run('object.select-in-text', own.context, pressed), { kind: 'ok' });
    assert.deepEqual(own.log, ['read', ['notify', 'The document makes this object itself.']]);
    const asked = setup();
    assert.deepEqual(await run('object.select-in-text', asked.context, 'body 9'), {
        kind: 'refused',
        reason: 'That object is no longer in the document.',
    });
    assert.deepEqual(asked.log, ['read'], 'asked for by its key alone, it is gone');
});

test('Delete says where an object not written here changes; Show in Source shows its call', async () => {
    const plate: Subject = {
        kind: 'made',
        key: 'body 2',
        what: 'plate',
        source: [60, 66],
        file: '',
        page: 3,
        publication: 'p',
    };
    const kept = setup('p', plate);
    assert.deepEqual(await run('object.delete', kept.context, 'body 2'), {
        kind: 'refused',
        reason: "A command's call makes this object: it changes where that call is written.",
    });
    assert.deepEqual(kept.log, ['read'], 'nothing sent');
    await import('./text_object_choice');
    assert.equal(revealInText(kept.context), true);
    await new Promise((resolve) => setTimeout(resolve));
    assert.deepEqual(kept.log.slice(1), [['show', 'source'], ['source', 60, 66], 'focus']);
    const file = 'lib/part.litryn';
    const part = { ...plate, key: 'part 0', what: 'mark', source: null, file, page: 1 };
    const elsewhere = setup('p', part);
    const reason =
        'This object is written in lib/part.litryn, another file of this book: open that file ' +
        'from File › Dependencies.';
    assert.equal(revealInText(elsewhere.context), true);
    await new Promise((resolve) => setTimeout(resolve));
    assert.deepEqual(elsewhere.log, [['notify', reason]]);
    assert.deepEqual(await run('object.delete', elsewhere.context, 'part 0'), {
        kind: 'refused',
        reason,
    });
});
