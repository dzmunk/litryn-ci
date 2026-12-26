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
    source?: string;
    selection?: { from: number; to: number };
};

/** A context whose page holds `target` (a range from 8 to 9 by default), recording each change
 * and each source edit. */
function setup(options: Options = {}) {
    const changes: { change: unknown; document: string; revision: string }[] = [];
    const edits: { changes: unknown; userEvent: string }[] = [];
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
                selectionCommand: () => ({ visual: true, target, from: 0, to: 0 }),
                selectionStory: () => options.story ?? '',
                caret: () => chosen && { at: 'here', typing: 1, chosen },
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
                text: () => options.source ?? '',
                selection: () => options.selection ?? { from: 0, to: 0 },
                edit: (changes: unknown, _caret: unknown, userEvent: string) =>
                    edits.push({ changes, userEvent }),
                show() {},
                focus() {},
            },
            publication: { frame: { contentWindow: null }, upToDate: () => true },
            onPage: () => options.onPage ?? true,
        },
    } as unknown as CommandContext;
    return { context, changes, edits, target, chosen: () => chosen };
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

test('a heading at the source caret takes or loses its own style, as Source input', async () => {
    const source = '\\heading(intro, level: 1){Title}';
    const set = setup({ onPage: false, source, selection: { from: 3, to: 3 } });
    const outcome = await run('element.set-style', set.context, {
        style: 'caption',
        document: '1',
    });
    assert.deepEqual(outcome, { kind: 'ok' });
    assert.equal(set.edits.length, 1);
    assert.equal(set.edits[0]!.userEvent, 'input.heading');
    assert.deepEqual(set.changes, [], 'a Source edit, not a publishing change');
    const page = setup({ source });
    assert.equal(
        (await run('element.set-style', page.context, { style: 'caption', document: '1' })).kind,
        'refused',
    );
    const outside = setup({ onPage: false, source: 'Plain text.', selection: { from: 2, to: 2 } });
    const refused = await run('element.set-style', outside.context, { style: '', document: '1' });
    assert.equal(refused.kind, 'refused');
    assert.match((refused as { reason: string }).reason, /heading, list, item or figure/);
    assert.deepEqual(outside.edits, []);
});
