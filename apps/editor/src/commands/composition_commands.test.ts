import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createQueriesService } from '../core/queries';
import type { CompositionState } from '../protocol';
import { initialState } from '../state/slices';
import { createStore } from '../state/store';
import { ALIGNMENT_CHOICES, compositionValue } from '../edits/typography_units';
import { compositionSpecs, rangeOrder } from './composition_commands';
import type { CommandContext } from './registry';

const run = (id: string, context: CommandContext, arg?: unknown) =>
    compositionSpecs.find((spec) => spec.id === id)!.run!(context, arg);

const settings = {
    capabilities: 7,
    outcome: 0,
    alignment: 1,
    hyphenation: true,
    protrusion: false,
    scoring: [10, 50],
    language: { present: true, outcome: 0, text: 'en-us', revealable: false, from: 0, to: 0 },
    wordSpacing: { min: '75%', desired: '100%', max: '150%' },
    glyphScaling: { min: '99%', desired: '100%', max: '101%' },
    letterSpacing: { min: '-0.4%', desired: '0%', max: '0.8%' },
    revealable: 1,
    origins: [{ from: 3, to: 9 }],
} as unknown as CompositionState;

/** A context over a session that answers the composition reading, as `read` does where it is given,
 * and records each command; its barrier runs `during` before it lets the command go on. */
function setup(
    options: {
        onPage?: boolean;
        reading?: CompositionState | null;
        read?: (revision: string) => Promise<CompositionState>;
        status?: number;
    } = {},
) {
    const commands: { kind: string; payload: unknown }[] = [];
    const flags = { composing: false, continuation: false, preedit: false };
    let during = () => {};
    const session = {
        current: { document: '1', revision: '4', artifact: { publication: 'p' } },
        pending: [] as unknown[],
        busy: false,
        wantedRender: false,
        renderSchedule: { pending: false },
        disconnected: false,
        waitSlot: async () => {},
        sourceBarrier: async () => during(),
        queryComposition: async (_: string, revision: string) => ({
            status: 0,
            composition:
                (await options.read?.(revision)) ??
                (options.reading === undefined ? settings : options.reading),
        }),
        queryPublishing: async () => ({}),
        command: async (kind: string, payload: unknown) => {
            commands.push({ kind, payload });
            return { status: options.status ?? 0 };
        },
    };
    const { store, writers } = createStore(initialState());
    const queries = createQueriesService({
        session: session as never,
        page: {
            target: () => null,
            idle: () => true,
            typedAt: () => 0,
            caret: () => null,
            keep() {},
            story: () => null,
        },
        model: writers.model,
        chosen: { key: () => null, follow: () => {} },
    });
    const shown: unknown[] = [];
    const services = servicesOver({ flags, session, queries, shown, onPage: !!options.onPage });
    return {
        context: { ...services, state: () => store.get() } as CommandContext,
        commands,
        flags,
        session,
        store,
        shown,
        during: (f: () => void) => (during = f),
    };
}

/** The command's services over that session: input, source pane and page. */
function servicesOver(parts: {
    flags: Record<'composing' | 'continuation' | 'preedit', boolean>;
    session: unknown;
    queries: unknown;
    shown: unknown[];
    onPage: boolean;
}) {
    const { flags, session, queries, shown } = parts;
    return {
        services: {
            session,
            queries,
            input: {
                get continuation() {
                    return { active: flags.continuation, pending: Number(flags.continuation) };
                },
                interrupt() {},
                selectionCommand: () => ({ visual: true, target: ['t'], from: 0, to: 0 }),
            },
            source: {
                get composing() {
                    return flags.composing;
                },
                show: (from: number, to: number) => shown.push([from, to]),
                focus() {},
            },
            publication: {
                frame: {
                    contentWindow: {
                        litrynPreview: { observe: () => ({ input: { hasIntent: flags.preedit } }) },
                    },
                },
                upToDate: () => true,
            },
            onPage: () => parts.onPage,
            showSource() {},
            usePane() {},
        },
    } as unknown as CommandContext;
}

test('a value is checked as the field spells it, before the session', () => {
    assert.deepEqual(compositionValue('word-spacing.max', '150'), { value: '150%' });
    assert.deepEqual(compositionValue('letter-spacing.min', '-0.4%'), { value: '-0.4%' });
    assert.equal(typeof compositionValue('word-spacing.max', '150.5'), 'string', 'whole percents');
    assert.equal(typeof compositionValue('glyph-scaling.min', '97'), 'string', 'out of range');
    // Every alignment a list offers is one the engine numbers, and none past them.
    for (const { value } of ALIGNMENT_CHOICES)
        assert.deepEqual(compositionValue('align', value), { value: Number(value) });
    assert.equal(ALIGNMENT_CHOICES.length, 11);
    assert.equal(typeof compositionValue('align', '11'), 'string');
    assert.deepEqual(compositionValue('direction', '2'), { value: 2 });
    assert.equal(typeof compositionValue('direction', '0'), 'string', 'from its text is unwritten');
    assert.deepEqual(compositionValue('scoring.line-penalty', '1000000'), { value: 1000000 });
    assert.equal(typeof compositionValue('scoring.line-penalty', '-1'), 'string');
    assert.deepEqual(compositionValue('language', ' da '), { value: 'da' });
    // A tag of any length: the engine checks it.
    const tag = ['da', 'x', ...Array<string>(50).fill('abcdefgh')].join('-');
    assert.deepEqual(compositionValue('language', tag), { value: tag });
    assert.equal(typeof compositionValue('language', ' '), 'string');
});

test('a range keeps min ≤ desired ≤ max against the parts as they stand', () => {
    assert.equal(rangeOrder(settings, 'word-spacing.max', '150%'), null);
    assert.match(rangeOrder(settings, 'word-spacing.desired', '160%')!, /min ≤ desired ≤ max/);
    assert.equal(rangeOrder(settings, 'align', '1'), null);
});

test('a field is one command with the value committed and the page’s caret kept', async () => {
    const { context, commands } = setup({ onPage: true });
    const outcome = await run('composition.set', context, {
        field: 'hyphenate',
        value: '0',
        document: '1',
    });
    assert.deepEqual(outcome, { kind: 'ok' });
    assert.deepEqual(commands, [
        { kind: 'composition', payload: { field: 'hyphenate', value: 0, target: ['t'] } },
    ]);
    await run('composition.set', context, { field: 'language', value: 'da', document: '1' });
    assert.deepEqual(commands[1], { kind: 'language', payload: { value: 'da', target: ['t'] } });
});

test('composition and a changed document refuse with no command; typing still landing is waited for', async () => {
    const { context, commands, flags, session, during } = setup();
    const set = () =>
        run('composition.set', context, { field: 'hyphenate', value: '0', document: '1' });
    for (const flag of ['composing', 'preedit'] as const) {
        flags[flag] = true;
        const outcome = await set();
        assert.equal((outcome as { kind: string }).kind, 'refused', flag);
        flags[flag] = false;
    }
    // Typed input still landing: the field waits for it, then is written.
    flags.continuation = true;
    const waiting = set();
    setTimeout(() => (flags.continuation = false), 30);
    assert.deepEqual(await waiting, { kind: 'ok' });
    commands.length = 0;
    // A composition that begins while the barrier waits still refuses.
    during(() => (flags.preedit = true));
    assert.match(((await set()) as { reason: string }).reason, /composing/);
    during(() => (session.current = { ...session.current, document: '2' }));
    flags.preedit = false;
    const outcome = (await set()) as { kind: string; reason: string };
    assert.match(outcome.reason, /Another document/);
    assert.equal(commands.length, 0);
});

test('a source change overtaking the field reads the settings at the new revision', async () => {
    const { context, commands, session, store, during } = setup();
    during(() => (session.current = { ...session.current, revision: '5' }));
    const outcome = await run('composition.set', context, {
        field: 'word-spacing.max',
        value: '150',
        document: '1',
    });
    assert.deepEqual(outcome, { kind: 'ok' });
    assert.equal(store.get().model.composition?.revision, '5', 'read where it was set');
    assert.deepEqual(commands[0]!.payload, { field: 'word-spacing.max', value: '150%' });
});

test('a field set while its revision is read waits for the reading that stands when it lands', async () => {
    const asked: { revision: string; give: (state: CompositionState) => void }[] = [];
    const { context, commands, session } = setup({
        read: (revision) => new Promise((give) => asked.push({ revision, give })),
    });
    const set = run('composition.set', context, {
        field: 'word-spacing.max',
        value: '110',
        document: '1',
    });
    const landed = () => new Promise((resolve) => setTimeout(resolve, 0));
    await landed();
    assert.deepEqual([asked.length, commands.length], [1, 0], 'waiting for the reading');
    // Another change lands meanwhile: what the reading says is of what stood there before it.
    session.current = { ...session.current, revision: '5' };
    asked[0]!.give(settings);
    await landed();
    assert.deepEqual([asked[1]!.revision, commands.length], ['5', 0], 'read again');
    const wordSpacing = { min: '75%', desired: '105%', max: '150%' };
    asked[1]!.give({ ...settings, wordSpacing } as CompositionState);
    assert.deepEqual(await set, { kind: 'ok' });
    assert.deepEqual(
        [asked.length, commands.map((c) => c.payload)],
        [2, [{ field: 'word-spacing.max', value: '110%' }]],
        'written once, on what the last reading says',
    );
});

test('a field the revision writes in a form only Source edits says so', async () => {
    const { context, commands } = setup({ status: 1 });
    const outcome = (await run('composition.set', context, {
        field: 'hyphenate',
        value: '0',
        document: '1',
    })) as { reason: string };
    assert.match(outcome.reason, /Source/);
    assert.equal(commands.length, 1);
});

test('a refused reading or a range out of order refuses with the reason', async () => {
    const unread = setup({ reading: null });
    const refused = (await run('composition.set', unread.context, {
        field: 'align',
        value: '1',
        document: '1',
    })) as { reason: string };
    assert.match(refused.reason, /could not be read/);
    const ordered = setup();
    const outcome = (await run('composition.set', ordered.context, {
        field: 'word-spacing.min',
        value: '120',
        document: '1',
    })) as { reason: string };
    assert.match(outcome.reason, /min is 120%, desired 100%/);
    assert.equal(ordered.commands.length, 0);
});

test('a starting set is one record; Show in Source selects the first written field', async () => {
    const { context, commands, shown } = setup();
    assert.deepEqual(await run('composition.preset', context, { preset: 3, document: '1' }), {
        kind: 'ok',
    });
    assert.deepEqual(commands[0], {
        kind: 'composition-record',
        payload: {
            fields: [
                ['align', 1],
                ['protrusion', 1],
            ],
        },
    });
    assert.deepEqual(await run('composition.show-source', context), { kind: 'ok' });
    assert.deepEqual(shown, [[3, 9]]);
});
