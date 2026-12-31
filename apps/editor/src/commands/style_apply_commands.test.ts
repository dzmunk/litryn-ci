import { test } from 'node:test';
import assert from 'node:assert/strict';
import { initialState, type Outcome } from '../state/slices';
import type { CommandContext } from './registry';
import type { TypedFormat } from '../protocol';
import { styleApplySpecs } from './style_apply_commands';

const run = async (id: string, context: CommandContext, arg?: unknown) =>
    (await styleApplySpecs.find((spec) => spec.id === id)!.run!(context, arg)) as Outcome;

const graph = {
    styles: [{ id: 'body' }, { id: 'caption' }],
    stories: [
        { id: 'lead', style: null },
        { id: 'aside', style: null },
    ],
    frames: [{ id: 'side-frame', story: 1 }],
};

type Options = {
    onPage?: boolean;
    /** What is chosen at the page's caret for the text typed next. */
    chosen?: readonly TypedFormat[];
    target?: string[];
    story?: string;
    subject?: unknown;
    stories?: object[];
    shown?: string;
    selection?: { from: number; to: number } | null;
};

/** A context whose page holds `target` (a range from 8 to 9 by default), recording each change. */
function setup(options: Options = {}) {
    const changes: { change: unknown; document: string; revision: string }[] = [];
    let { chosen } = options;
    const target = options.target ?? ['1', '2', '1', '3', '4', '5', '6', '7', '8', '9'];
    const state = {
        ...initialState(),
        selection: { ...initialState().selection, subject: options.subject ?? { kind: 'nothing' } },
        model: {
            ...initialState().model,
            publishing: { graph: { ...graph, stories: options.stories ?? graph.stories } },
        },
    };
    const context = {
        state: () => state,
        services: {
            session: {
                current: { document: '1', revision: '4', selectedStory: options.shown ?? null },
                pending: [],
                busy: false,
                wantedRender: false,
                renderSchedule: { pending: false },
                disconnected: false,
                waitSlot: async () => {},
                sourceBarrier: async () => {},
                changePublishing: async (change: unknown, document: string, revision: string) => {
                    changes.push({ change, document, revision });
                },
            },
            input: {
                continuation: { active: false },
                interrupt() {},
                selectionCommand: () => {
                    if (options.selection === null) return null;
                    if (options.onPage === false)
                        return { visual: false, target: Array(10).fill('0'), ...options.selection };
                    return { visual: true, target, from: 0, to: 0 };
                },
                selectionStory: () => options.story ?? '',
                caret: () => chosen && { at: 'here', chosen },
                choosing: (run: () => Promise<Outcome>) => run(),
                goOn() {},
            },
            queries: {
                choose: async (next: readonly TypedFormat[]) => {
                    chosen = next;
                    return '';
                },
            },
            source: {
                composing: false,
                ready: true,
            },
            publication: { frame: { contentWindow: null }, upToDate: () => true },
            onPage: () => options.onPage ?? true,
        },
    } as unknown as CommandContext;
    return { context, changes, target, chosen: () => chosen };
}

test('selected text takes the style around it, at the current revision', async () => {
    const { context, changes, target } = setup();
    const outcome = await run('text.set-style', context, { style: 'caption', document: '1' });
    assert.deepEqual(outcome, { kind: 'ok' });
    assert.deepEqual(changes, [
        { change: { kind: 'text-style', target, style: 'caption' }, document: '1', revision: '4' },
    ]);
});

test('at a caret the text typed next takes the style, one at a time, and none again', async () => {
    const { context, changes, chosen } = setup({ chosen: [{ wrapper: 0, on: true }] });
    const choose = (style: string) => run('text.set-style', context, { style, document: '1' });
    assert.deepEqual(await choose('caption'), { kind: 'ok' });
    assert.deepEqual(await choose('body'), { kind: 'ok' });
    assert.deepEqual(chosen(), [{ wrapper: 0, on: true }, { style: 'body' }]);
    assert.deepEqual(await choose(''), { kind: 'ok' });
    assert.deepEqual(chosen(), [{ wrapper: 0, on: true }]);
    assert.equal((await choose('x')).kind, 'refused');
    assert.deepEqual(changes, []);
});

test('the source pane or an undeclared style gives selected text nothing', async () => {
    const source = setup({ onPage: false });
    assert.equal(
        (await run('text.set-style', source.context, { style: 'caption', document: '1' })).kind,
        'refused',
    );
    const missing = setup();
    assert.deepEqual(await run('text.set-style', missing.context, { style: 'x', document: '1' }), {
        kind: 'refused',
        reason: 'Choose a declared style.',
    });
    const none = setup();
    assert.equal(
        (await run('text.set-style', none.context, { style: '', document: '1' })).kind,
        'refused',
    );
    assert.deepEqual([...source.changes, ...missing.changes, ...none.changes], []);
});

test('a story is the caret’s, else the selected frame’s, else the shown one, else the only one', async () => {
    const caret = setup({ story: 'aside' });
    await run('story.set-style', caret.context, { style: 'caption', document: '1' });
    assert.deepEqual(caret.changes[0]!.change, {
        kind: 'story-style',
        story: 'aside',
        style: 'caption',
    });
    const frame = setup({ subject: { kind: 'object', key: 'side-frame' } });
    await run('story.set-style', frame.context, { style: 'body', document: '1' });
    assert.deepEqual(frame.changes[0]!.change, {
        kind: 'story-style',
        story: 'aside',
        style: 'body',
    });
    const shown = setup({ shown: 'aside' });
    await run('story.set-style', shown.context, { style: 'body', document: '1' });
    assert.deepEqual(shown.changes[0]!.change, {
        kind: 'story-style',
        story: 'aside',
        style: 'body',
    });
    const only = setup({ stories: [{ id: 'lead', style: null }] });
    await run('story.set-style', only.context, { style: '', document: '1' });
    assert.deepEqual(only.changes[0]!.change, { kind: 'story-style', story: 'lead', style: '' });
    const unknown = setup();
    const outcome = await run('story.set-style', unknown.context, { style: 'body', document: '1' });
    assert.equal(outcome.kind, 'refused');
    assert.deepEqual(unknown.changes, []);
});

test('another document refuses a choice made in the one before it', async () => {
    const { context, changes } = setup({ story: 'lead' });
    const outcome = await run('story.set-style', context, { style: 'body', document: '0' });
    assert.equal(outcome.kind, 'refused');
    assert.deepEqual(changes, []);
});

test('an element takes its style at the page selection or loses it at the Source caret', async () => {
    const page = setup();
    const set = await run('element.set-style', page.context, { style: 'caption', document: '1' });
    assert.deepEqual(set, { kind: 'ok' });
    assert.deepEqual(page.changes, [
        {
            change: {
                kind: 'element-style',
                visual: true,
                target: page.target,
                from: 0,
                to: 0,
                style: 'caption',
            },
            document: '1',
            revision: '4',
        },
    ]);
    const source = setup({ onPage: false, selection: { from: 3, to: 3 } });
    const removed = await run('element.set-style', source.context, { style: '', document: '1' });
    assert.deepEqual(removed, { kind: 'ok' });
    assert.deepEqual(source.changes, [
        {
            change: {
                kind: 'element-style',
                visual: false,
                target: Array(10).fill('0'),
                from: 3,
                to: 3,
                style: '',
            },
            document: '1',
            revision: '4',
        },
    ]);
});

test('applying an element style needs a current target and a declared style', async () => {
    for (const [options, style] of [
        [{ selection: null }, 'body'],
        [{}, 'missing'],
    ] as const) {
        const { context, changes } = setup(options);
        assert.equal(
            (await run('element.set-style', context, { style, document: '1' })).kind,
            'refused',
        );
        assert.deepEqual(changes, []);
    }
});
