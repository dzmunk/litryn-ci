import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { PublishingState } from '../protocol';
import { initialState, type ModelState } from '../state/slices';
import { createStore } from '../state/store';
import type { CommandContext } from './registry';
import { styleSpecs } from './style_commands';

const run = (id: string, context: CommandContext, arg?: unknown) =>
    styleSpecs.find((spec) => spec.id === id)!.run!(context, arg);

const style = (id: string) => ({ id, base: null, for: null }) as PublishingState['styles'][number];

/** A context over a session that records each publishing change. */
function setup(styles = [style('Body'), style('Heading')]) {
    const changes: { change: unknown; document: string; revision: string }[] = [];
    const flags = { composing: false, preedit: false, continuation: false };
    let barrier = () => {};
    const session = {
        current: { document: '1', revision: '4' },
        pending: [],
        busy: false,
        wantedRender: false,
        renderSchedule: { pending: false },
        disconnected: false,
        waitSlot: async () => {},
        sourceBarrier: async () => barrier(),
        changePublishing: async (change: unknown, document: string, revision: string) => {
            changes.push({ change, document, revision });
        },
    };
    const { store, writers } = createStore(initialState());
    writers.model.set({
        publishing: { key: { document: '1', revision: '4' }, graph: { styles } },
    } as unknown as Partial<ModelState>);
    const events: string[] = [];
    const context = {
        services: {
            session,
            input: { continuation: { active: false }, interrupt() {} },
            source: {
                get composing() {
                    return flags.composing;
                },
            },
            publication: {
                frame: {
                    contentWindow: {
                        litrynPreview: { observe: () => ({ input: { hasIntent: flags.preedit } }) },
                    },
                },
                upToDate: () => true,
            },
            onPage: () => false,
        },
        workspace: writers.workspace,
        state: () => store.get(),
        events: { emit: (name: string, value: string) => events.push(`${name}:${value}`) },
        notify() {},
    } as unknown as CommandContext;
    return {
        context,
        changes,
        store,
        flags,
        session,
        events,
        during: (f: () => void) => (barrier = f),
    };
}

test('Edit Style shows the style asked for, else the first declared one', () => {
    const { context, store } = setup();
    run('style.edit', context, 'Heading');
    assert.equal(store.get().workspace.editingStyle, 'Heading');
    run('style.close-editor', context);
    assert.equal(store.get().workspace.editingStyle, '');
    run('style.edit', context);
    assert.equal(store.get().workspace.editingStyle, 'Body');
});

test('Edit Style shows the document’s style while no style is declared', () => {
    const { context, store } = setup([]);
    const spec = styleSpecs.find((s) => s.id === 'style.edit')!;
    assert.equal(spec.enabled!(store.get()), true);
    run('style.edit', context);
    assert.equal(store.get().workspace.editingStyle, '#document');
});

test('a field is checked, then sent at the live revision', async () => {
    const { context, changes, session, during } = setup();
    const bad = await run('style.set', context, {
        style: 'Body',
        field: 'leading',
        value: '12',
        document: '1',
    });
    assert.equal((bad as { kind: string }).kind, 'refused');
    assert.equal(changes.length, 0);
    during(() => (session.current = { document: '1', revision: '5' }));
    const done = await run('style.set', context, {
        style: 'Body',
        field: 'leading',
        value: '12pt',
        document: '1',
    });
    assert.deepEqual(done, { kind: 'ok' });
    assert.deepEqual(changes, [
        {
            change: {
                kind: 'style-paragraph',
                style: 'Body',
                field: 'leading',
                inherit: false,
                value: { numerator: '1', denominator: '6' },
                unit: 'pt',
            },
            document: '1',
            revision: '5',
        },
    ]);
});

test('a field shown for another document, a library style or during composition is refused', async () => {
    const { context, changes, flags } = setup();
    const set = (style: string, document = '1') =>
        run('style.set', context, { style, field: 'leading', value: '12pt', document });
    assert.equal(((await set('Body', '2')) as { kind: string }).kind, 'refused');
    assert.equal(((await set('house.body')) as { kind: string }).kind, 'refused');
    flags.composing = true;
    assert.equal(((await set('Body')) as { kind: string }).kind, 'refused');
    assert.equal(changes.length, 0);
});

test('Reset sends the option’s removal', async () => {
    const { context, changes } = setup();
    await run('style.reset', context, { style: 'Body', field: 'hyphenate', document: '1' });
    assert.deepEqual(changes[0]!.change, {
        kind: 'style-composition',
        style: 'Body',
        field: 'hyphenate',
        inherit: true,
    });
});

test('New Style from Preset declares a new name with its starting set', async () => {
    const { context, changes, events } = setup();
    run('style.new-from-preset', context);
    assert.deepEqual(events, ['open-dialog:new-style']);
    const taken = await run('style.create', context, { name: 'Body', preset: 0, document: '1' });
    assert.equal((taken as { kind: string }).kind, 'refused');
    const bad = await run('style.create', context, { name: '1x', preset: 0, document: '1' });
    assert.equal((bad as { kind: string }).kind, 'refused');
    const done = await run('style.create', context, {
        name: 'BookBody',
        preset: 0,
        document: '1',
    });
    assert.deepEqual(done, { kind: 'ok' });
    const change = changes[0]!.change as { kind: string; style: string };
    assert.equal(change.kind, 'style-create');
    assert.equal(change.style, 'BookBody');
});
