import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createEvents } from '../state/events';
import { initialState } from '../state/slices';
import { createStore } from '../state/store';
import { createRegistry, type CommandContext, type CommandSpec, type ZoomChoice } from './registry';
import type { CommandServices } from './services';
import { menuBar } from './menus';
import { commandSpecs } from './specs';

/** Services that record the session commands they are asked for; nothing is unfinished. */
const fakeServices = (dispatched: string[], asked: boolean[]) =>
    ({
        session: {
            command: async (kind: string) => {
                dispatched.push(kind);
                return null;
            },
            waitSlot: async () => {},
            current: { document: '1', revision: '1' },
            busy: false,
            pending: [],
        },
        input: {
            continuation: { active: false },
            interrupt() {},
            inTurn: (run: () => unknown) => run(),
            asksCaret: (always: boolean) => void asked.push(always),
        },
        source: { composing: false },
        publication: { frame: {} },
    }) as unknown as CommandServices;

const setup = (specs: readonly CommandSpec[] = commandSpecs) => {
    const { store, writers } = createStore(initialState());
    const dispatched: string[] = [],
        asked: boolean[] = [],
        notices: string[] = [],
        events = createEvents();
    const context = {
        services: fakeServices(dispatched, asked),
        switchPane: () => dispatched.push('switch-pane'),
        sourcePane: (open: boolean) => dispatched.push(`source pane ${open}`),
        zoom: (value: ZoomChoice) => dispatched.push(`zoom ${value}`),
        stepPage: (by: number) => dispatched.push(`page ${by}`),
        workspace: writers.workspace,
        state: () => store.get(),
        events,
        notify: (text: string) => notices.push(text),
    };
    return {
        registry: createRegistry(specs, context, store, writers.feedback),
        store,
        writers,
        dispatched,
        asked,
        notices,
        events,
    };
};

test('a command acts through the services and records its outcome under its id', async () => {
    const { registry, store, dispatched } = setup();
    assert.deepEqual(await registry.run('edit.undo'), { kind: 'ok' });
    assert.deepEqual(dispatched, ['undo']);
    assert.deepEqual(store.get().feedback.outcomes['edit.undo'], { kind: 'ok' });
});

test('a Page command says its refusal once, even when the owner cannot take it', async () => {
    const { registry, events, writers, notices } = setup();
    writers.selection.set({ page: 'p' });
    const run = (action: string) => registry.run('page-menu.' + action, undefined, true);
    assert.deepEqual(await run('add'), {
        kind: 'refused',
        reason: 'Open a document first.',
    });
    const heard: string[] = [];
    events.on('page-action', ({ action, done }) => {
        heard.push(action);
        done(action === 'earlier' ? 'Page has no neighbor there.' : '');
    });
    assert.deepEqual(await run('later'), { kind: 'ok' });
    assert.deepEqual(await run('earlier'), {
        kind: 'refused',
        reason: 'Page has no neighbor there.',
    });
    assert.deepEqual(heard, ['later', 'earlier']);
    assert.deepEqual(notices, ['Open a document first.', 'Page has no neighbor there.']);
});

test('a disabled command is refused with its reason and runs nothing', async () => {
    const { registry, dispatched, notices, store } = setup();
    const outcome = await registry.run('format.underline');
    assert.equal(outcome.kind, 'refused');
    assert.deepEqual(dispatched, []);
    assert.equal(notices.length, 1);
    assert.equal(store.get().feedback.outcomes['format.underline']?.kind, 'refused');
});

test('a session refusal stays under its command until that command runs again', async () => {
    const specs: CommandSpec[] = [
        {
            id: 'a.fail',
            label: 'Fail',
            scope: 'application',
            shows: false,
            run: () => {
                throw Error('refused by the session');
            },
        },
        { id: 'a.ok', label: 'Ok', scope: 'application', shows: false, run: () => {} },
    ];
    const { registry, store } = setup(specs);
    await registry.run('a.fail');
    await registry.run('a.ok');
    assert.equal(
        store.get().feedback.outcomes['a.fail']?.kind,
        'refused',
        'another command keeps it',
    );
    assert.equal(store.get().feedback.outcomes['a.ok']?.kind, 'ok');
});

test('Export opens its dialog through an event', async () => {
    const { registry, events } = setup();
    const opened: string[] = [];
    events.on('open-dialog', (name) => opened.push(name));
    await registry.run('file.export');
    assert.deepEqual(opened, ['export']);
});

test('a tooltip names the command and its keys', () => {
    const { registry } = setup();
    assert.equal(registry.title('edit.redo'), 'Redo (Ctrl+Y, Ctrl+Shift+Z)');
    assert.equal(registry.title('format.strike'), 'Strike (Alt+Shift+5, Ctrl+Shift+X)');
    assert.throws(() => setup([...commandSpecs, commandSpecs[0]!]));
});

test('every menu entry is a command, listed once, and each menu item hook is unique', () => {
    const ids = new Set(commandSpecs.map((spec) => spec.id));
    const listed = menuBar
        .flatMap((menu) => menu.items)
        .flatMap((item) => (typeof item === 'string' ? [item] : [item.id, ...item.items]))
        .filter((id) => id !== '-');
    for (const id of listed) assert(ids.has(id), `${id} is a command`);
    assert.equal(new Set(listed).size, listed.length, 'each command in one menu');
    const hooks = commandSpecs.flatMap((spec) => (spec.menuTest ? [spec.menuTest] : []));
    assert.equal(new Set(hooks).size, hooks.length);
});

test('Undo and Redo wait for work in flight, and are disabled with no step to take', () => {
    const { registry, store } = setup();
    const state = () => store.get();
    assert.equal(registry.present('edit.undo', state()).disabled, 'Nothing to undo');
    const s = {
        ...state(),
        session: { ...state().session, history: { cursor: 1, steps: 1, truncated: 0 } },
    };
    assert.equal(registry.present('edit.undo', s).disabled, '');
    assert.equal(registry.present('edit.redo', s).disabled, 'Nothing to redo');
    const at = (session: object) => ({ ...state(), session: { ...state().session, ...session } });
    // Work in flight may add the step: the press is taken and waits for it.
    for (const busy of [{ pending: 1 }, { historyWaiting: 1 }, { busy: true }])
        assert.equal(registry.present('edit.undo', at(busy)).disabled, '', JSON.stringify(busy));
    assert.notEqual(registry.present('edit.undo', at({ composing: true })).disabled, '');
    // An Undo not yet answered leaves a step to redo.
    assert.equal(registry.present('edit.redo', at({ historyWaiting: 1 })).disabled, '');
});

test('workspace commands write the workspace; Problems toggles Review and back', async () => {
    const { registry, store } = setup();
    await registry.run('view.workspace-write');
    assert.equal(store.get().workspace.workspace, 'write');
    await registry.run('window.problems');
    assert.equal(store.get().workspace.workspace, 'review');
    assert.equal(registry.present('window.problems', store.get()).checked, true);
    await registry.run('window.problems');
    assert.equal(store.get().workspace.workspace, 'write');
    await registry.run('view.theme');
    assert.equal(store.get().workspace.theme, 'light');
    await registry.run('view.baseline-grid');
    assert.equal(store.get().workspace.baselineGrid, true);
});

test('Design alone shows the rulers to begin with; each workspace keeps its own choice', async () => {
    const { registry, store } = setup();
    const shown = () => registry.present('view.rulers', store.get()).checked;
    assert.equal(shown(), true, 'Design');
    await registry.run('view.workspace-write');
    assert.equal(shown(), false, 'Write');
    await registry.run('view.rulers');
    assert.equal(shown(), true, 'turned on in Write');
    await registry.run('view.workspace-review');
    assert.equal(shown(), false, 'Review');
    await registry.run('view.workspace-design');
    await registry.run('view.rulers');
    assert.equal(shown(), false, 'turned off in Design');
    await registry.run('view.workspace-write');
    assert.equal(shown(), true, 'Write as it was left');
});

test('Save names what it does: Save As where the browser saves in place', () => {
    const { registry, store } = setup();
    assert.equal(registry.present('file.save', store.get()).label, 'Download Source');
    assert.equal(registry.present('file.download-source', store.get()).hidden, true);
    const s = { ...store.get(), session: { ...store.get().session, saveAs: true } };
    assert.equal(registry.present('file.save', s).label, 'Save As…');
    assert.equal(registry.present('file.download-source', s).hidden, false);
});

test('the source pane toggle opens and closes the pane; zoom steps through the menu’s scales', async () => {
    const { registry, dispatched } = setup();
    await registry.run('view.source-pane');
    assert.deepEqual(dispatched, ['source pane true']);
    await registry.run('view.zoom-in');
    await registry.run('view.zoom-out');
    await registry.run('view.fit-page');
    assert.deepEqual(dispatched.slice(1), ['zoom 1.25', 'zoom 0.75', 'zoom page']);
});

test('Ctrl+= makes text subscript at a caret and zooms in where none is; the View menu shows Ctrl++', () => {
    const { registry, store, writers } = setup();
    const ctrl = (key: string, code: string) => ({
        key,
        code,
        ctrlKey: true,
        metaKey: false,
        altKey: false,
        shiftKey: false,
    });
    writers.session.set({ document: '1' });
    assert.equal(registry.match(ctrl('=', 'Equal'), 'text'), 'view.zoom-in');
    // Words just selected, their formats not read yet, or a caret in Source, which has none.
    for (const state of ['none', 'busy'] as const) {
        writers.selection.set({ subject: { kind: 'text', page: false }, formats: { state } });
        assert.equal(registry.match(ctrl('=', 'Equal'), 'text'), 'format.subscript', state);
    }
    const off = { pressed: false, disabled: false, reason: '' };
    writers.selection.set({
        formats: {
            state: 'ready',
            caret: true,
            strong: off,
            emphasis: off,
            underline: off,
            strike: off,
            superscript: off,
            subscript: { ...off, disabled: true, reason: 'No script here' },
        },
    });
    assert.equal(registry.match(ctrl('=', 'Equal'), 'text'), 'format.subscript', 'and says why');
    assert.equal(registry.match(ctrl('=', 'Equal'), 'object'), 'view.zoom-in');
    assert.equal(registry.match(ctrl('+', 'NumpadAdd'), 'text'), 'view.zoom-in');
    assert.equal(registry.present('view.zoom-in', store.get()).shortcut, 'Ctrl++');
    assert.equal(registry.present('view.zoom-out', store.get()).shortcut, 'Ctrl+-');
});

test('a command asks for the caret in sight as it is pressed, by its own answer', async () => {
    const run = () => {};
    const base = { label: '', scope: 'application' as const, run };
    const { registry, asked } = setup([
        { ...base, id: 'content', shows: true },
        { ...base, id: 'look', shows: false, turn: 'waits' },
        { ...base, id: 'setting', shows: false },
        { ...base, id: 'find', shows: (arg) => arg === 'next' },
    ]);
    await registry.run('content');
    // At the caret, so a key pressed on the page shows it (core/visual_input.ts).
    await registry.run('look');
    await registry.run('setting');
    await registry.run('find', 'typed');
    await registry.run('find', 'next');
    assert.deepEqual(asked, [true, false, true]);
});

test('Save and Download write at once while what was typed still waits, never queued behind it', async () => {
    for (const id of ['file.save', 'file.download-source', 'file.save-project']) {
        const { store, writers } = createStore(initialState());
        const saved: string[] = [];
        const services = {
            // Typing on the page waits to be sent, and source typed behind it: an engine that does
            // not answer would hold them for ever.
            session: { current: { document: '1', revision: '1' }, busy: true, pending: [1] },
            input: { continuation: { active: true, pending: 1 }, asksCaret() {} },
            source: { composing: false },
            publication: { frame: {} },
            files: { save: async () => void saved.push(id) },
        } as unknown as CommandServices;
        const context = {
            services,
            workspace: writers.workspace,
            state: () => store.get(),
            events: createEvents(),
            notify() {},
        } as unknown as CommandContext;
        const registry = createRegistry(commandSpecs, context, store, writers.feedback);
        const ran = registry.run(id);
        await new Promise((resolve) => setTimeout(resolve, 100));
        assert.deepEqual(saved, [id], `${id} is not held by what waits`);
        assert.equal((await ran).kind, 'ok');
    }
});
