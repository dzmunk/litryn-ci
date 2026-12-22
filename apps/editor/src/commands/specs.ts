// The commands as registry specs, with the workspace design's keyboard map (Word and Google
// Docs keys first; docs/EDITOR_GUIDE.md lists them). Ids follow the hook grammar. The
// document's commands act through the core services; the workspace's own commands write the
// workspace slice.
import { keepLanguages } from '../edits/languages';
import { say } from '../messages/say';
import { TOGGLED_KEPT } from '../state/preferences';
import type { EditorState, LeftTab, ThemeChoice, WorkspaceName } from '../state/slices';
import {
    documentCommand as command,
    find,
    newDocument,
    reconnect,
    render,
    savingCommand,
} from './document_commands';
import type { Availability, CommandContext, CommandSpec } from './registry';
import { canvasViewSpecs } from './canvas_view_specs';
import { compositionSpecs } from './composition_commands';
import { pagePropertySpecs } from './page_commands';
import { layerSpecs } from './layer_commands';
import { textObjectSpecs } from './text_object_commands';
import { objectPropertySpecs } from './object_property_commands';
import { objectSpecs, pageMenuSpecs } from './object_commands';
import { outlineSpecs } from './outline_commands';
import { pageFindSpecs } from './page_find_specs';
import { paginateSpecs } from './paginate_commands';
import { paragraphSpecs } from './paragraph_commands';
import { styleApplySpecs } from './style_apply_commands';
import { storySpecs } from './story_commands';
import { styleSpecs } from './style_commands';
import { propertySpecs } from './property_commands';
import { reveal } from './reveal_command';
import { settle } from './settle';
import { textSpecs } from './text_specs';

const application = 'application' as const;
const dialog =
    (name: 'about' | 'examples' | 'new-publication') =>
    ({ events }: CommandContext) =>
        void events.emit('open-dialog', name);

/** Undo and Redo wait for typed input and the session's work in flight, never refusing because
 * of it: a press while a query, a render or an edit runs is taken and acts once it lands. With
 * nothing in flight and no step to take they are disabled. */
function historyAvailable(state: EditorState, undo: boolean): Availability {
    const s = state.session;
    if (s.disconnected) return say('editor.connection-lost');
    if (s.composing) return say('editor.composing');
    // Work in flight may add the step the press takes, which waits; typing adds Undo steps only.
    if (undo ? s.busy || s.historyWaiting > 0 || s.pending > 0 : s.historyWaiting > 0) return true;
    if (undo ? s.history.cursor === 0 : s.history.cursor === s.history.steps)
        return say(undo ? 'commands.nothing-to-undo' : 'commands.nothing-to-redo');
    return true;
}

/** Undo or Redo once typed input and the session's queue have landed. */
async function history(context: CommandContext, kind: 'undo' | 'redo') {
    const { services } = context;
    const blocked = await settle(services, 'queue');
    if (blocked) return context.notify(blocked);
    return services.session.command(kind);
}

function showWorkspace(context: CommandContext, name: WorkspaceName) {
    // Write opens Outline on the left; the other workspaces keep the tab.
    context.workspace.set(
        name === 'review'
            ? { workspace: name }
            : name === 'write'
              ? { workspace: name, lastWorkspace: name, leftTab: 'outline' }
              : { workspace: name, lastWorkspace: name },
    );
}
const workspace = (name: WorkspaceName, label: string, digit: number): CommandSpec => ({
    id: `view.workspace-${name}`,
    label,
    scope: application,
    shows: false,
    keys: [`Ctrl+Shift+${digit}`],
    checked: (state) => state.workspace.workspace === name,
    run: (context) => showWorkspace(context, name),
});
const theme = (name: ThemeChoice, label: string): CommandSpec => ({
    id: `view.theme-${name}`,
    label,
    scope: application,
    shows: false,
    checked: (state) => state.workspace.theme === name,
    run: (context) => context.workspace.set({ theme: name }),
});
/** A ticked choice of the workspace. */
const flag = (
    spec: { label: string; menuTest: string },
    name: 'baselineGrid' | 'steadyCaret' | 'animateCaret',
): CommandSpec => ({
    ...spec,
    id: spec.menuTest,
    scope: application,
    shows: false,
    checked: (state) => state.workspace[name],
    run: (context) => context.workspace.set({ [name]: !context.state().workspace[name] }),
});
const toggle = (
    id: string,
    name: 'pages' | 'layers' | 'outline' | 'properties',
    label: string,
    options: Pick<CommandSpec, 'menuTest'>,
): CommandSpec => ({
    id,
    label,
    scope: application,
    shows: false,
    ...options,
    run: ({ events }) => void events.emit('toggle-panel', name),
});

const fileSpecs: readonly CommandSpec[] = [
    // New has no key: the browsers keep Ctrl+N, and Ctrl+Alt is only Word's own (AltGr safety).
    command('file.new', 'New…', dialog('new-publication'), { shows: false, menuTest: 'file.new' }),
    command('file.open', 'Open…', ({ services }) => services.openFile(), {
        shows: false,
        keys: ['Ctrl+O'],
        menuTest: 'file.open',
    }),
    command('file.examples', 'Examples…', dialog('examples'), {
        shows: false,
        menuTest: 'file.examples',
    }),
    savingCommand('file.save', 'Save', ({ services }) => services.files.save(false, false), {
        shows: false,
        keys: ['Ctrl+S'],
        menuTest: 'file.save-source',
        title: (state) => (state.session.saveAs ? 'Save As…' : 'Download Source'),
    }),
    savingCommand(
        'file.download-source',
        'Download Source',
        ({ services }) => services.files.save(true, false),
        {
            shows: false,
            menuTest: 'file.download-source',
            hidden: (state) => !state.session.saveAs,
        },
    ),
    savingCommand(
        'file.save-project',
        'Download Project',
        ({ services }) => services.files.save(true, true),
        { shows: false, menuTest: 'file.save-project' },
    ),
    {
        id: 'file.export',
        label: 'Export…',
        scope: application,
        shows: false,
        keys: ['Ctrl+P'],
        menuTest: 'export.open',
        run: ({ events }) => void events.emit('open-dialog', 'export'),
    },
    {
        id: 'file.document-settings',
        label: 'Document Settings',
        scope: application,
        shows: false,
        menuTest: 'file.document-settings',
        run: ({ events }) => void events.emit('show-document'),
    },
    {
        id: 'file.document-info',
        label: 'Document Info…',
        scope: application,
        shows: false,
        menuTest: 'file.document-info',
        run: ({ events }) => void events.emit('open-dialog', 'document-info'),
    },
    command('file.project-files', 'Dependencies…', ({ services }) => services.openDependencies(), {
        shows: false,
        menuTest: 'file.dependencies',
    }),
    {
        // The browser app fetches each language's hyphenation patterns when text first needs
        // them; this holds every language's now, for use offline (core/languages.ts).
        id: 'file.keep-languages-offline',
        label: 'Keep All Languages Offline',
        scope: application,
        shows: false,
        menuTest: 'file.keep-languages-offline',
        hidden: (state) => state.workspace.keepLanguages === null,
        checked: (state) => state.workspace.keepLanguages === true,
        run: async (context) => {
            const on = context.state().workspace.keepLanguages !== true;
            if (!(await keepLanguages(on)))
                return {
                    kind: 'refused',
                    reason: say('commands.languages-offline-failed'),
                };
            context.workspace.set({ keepLanguages: on });
        },
    },
];

const editSpecs: readonly CommandSpec[] = [
    command('edit.undo', 'Undo', (context) => history(context, 'undo'), {
        turn: 'joins',
        shows: true,
        keys: ['Ctrl+Z'],
        menuTest: 'edit.undo',
        available: (state) => historyAvailable(state, true),
    }),
    // Ctrl+Y is Word's Redo; on macOS ⌘Y is the browser's history, so only Control+Y.
    command('edit.redo', 'Redo', (context) => history(context, 'redo'), {
        turn: 'joins',
        shows: true,
        keys: ['Control+Y', 'Ctrl+Shift+Z'],
        menuTest: 'edit.redo',
        available: (state) => historyAvailable(state, false),
    }),
    command('edit.find', 'Find…', (context) => find(context, false), {
        shows: false,
        keys: ['Ctrl+F'],
        menuTest: 'menu.find',
    }),
    command('edit.replace', 'Replace…', (context) => find(context, true), {
        shows: false,
        keys: ['Ctrl+H'],
    }),
    // The selection's declaration in the source pane; the pane toggle (Ctrl+`) opens it too.
    command('selection.show-in-source', 'Show in Source', (context) => reveal(context, true), {
        shows: false,
    }),
    // The source selection on the page: the source pane's header, and F6's way back.
    command('selection.show-on-page', 'Show on Page', (context) => reveal(context, false), {
        shows: true,
    }),
];

const viewSpecs: readonly CommandSpec[] = [
    workspace('write', 'Write', 1),
    workspace('design', 'Design', 2),
    workspace('review', 'Review', 3),
    {
        // ⌘` switches windows on macOS, so only Control+`.
        id: 'view.source-pane',
        label: 'Source Pane',
        scope: application,
        shows: false,
        keys: ['Control+`'],
        checked: (state) => state.workspace.sourcePane,
        run: (context) => context.sourcePane(!context.state().workspace.sourcePane),
    },
    flag({ label: 'Baseline Grid', menuTest: 'view.baseline-grid' }, 'baselineGrid'),
    flag({ label: 'Steady Caret', menuTest: 'view.steady-caret' }, 'steadyCaret'),
    flag({ label: 'Animate Caret', menuTest: 'view.animate-caret' }, 'animateCaret'),
    theme('system', 'System Theme'),
    theme('light', 'Light Theme'),
    theme('dark', 'Dark Theme'),
    {
        // The menu bar's theme button: Light, Dark, then System.
        id: 'view.theme',
        label: 'Theme',
        scope: application,
        shows: false,
        run: (context) => {
            const now = context.state().workspace.theme;
            const order: ThemeChoice[] = ['light', 'dark', 'system'];
            context.workspace.set({ theme: order[(order.indexOf(now) + 1) % 3]! });
        },
    },
    {
        id: 'view.declarations-readable',
        label: 'Readable Declarations',
        scope: application,
        shows: false,
        menuTest: 'view.declarations-readable',
        checked: (state) => state.workspace.declarations === 'readable',
        run: (context) => context.workspace.set({ declarations: 'readable' }),
    },
    {
        id: 'view.declarations-compact',
        label: 'Compact Declarations',
        scope: application,
        shows: false,
        menuTest: 'view.declarations-compact',
        checked: (state) => state.workspace.declarations === 'compact',
        run: (context) => context.workspace.set({ declarations: 'compact' }),
    },
    {
        id: 'view.switch-pane',
        label: 'Switch Source and Page',
        scope: application,
        shows: false,
        keys: ['F6'],
        run: (context) => context.switchPane(),
    },
];

const windowSpecs: readonly CommandSpec[] = [
    toggle('window.pages', 'pages', 'Pages', { menuTest: 'pages.toggle' }),
    toggle('window.layers', 'layers', 'Layers', { menuTest: 'layers.toggle' }),
    toggle('window.outline', 'outline', 'Outline', { menuTest: 'outline.toggle' }),
    toggle('window.properties', 'properties', 'Properties', { menuTest: 'properties.toggle' }),
    {
        id: 'window.styles',
        label: 'Styles',
        scope: application,
        shows: false,
        menuTest: 'menu.styles',
        run: ({ events }) => void events.emit('show-dock', 'styles'),
    },
    {
        // Problems are the Review workspace's; leaving it returns to Write or Design.
        id: 'window.problems',
        label: 'Problems',
        scope: application,
        shows: false,
        menuTest: 'menu.problems',
        checked: (state) => state.workspace.workspace === 'review',
        run: (context) => {
            const now = context.state().workspace;
            showWorkspace(context, now.workspace === 'review' ? now.lastWorkspace : 'review');
        },
    },
    {
        // A Properties section opened or closed, remembered for its kind of subject.
        id: 'properties.section',
        label: 'Open or Close a Properties Section',
        scope: application,
        shows: false,
        run: (context, arg) => {
            const { key, open, opens } = arg as { key: string; open: boolean; opens: boolean };
            const others = context.state().workspace.toggled.filter((k) => k !== key);
            context.workspace.set({
                toggled: open === opens ? others : [...others, key].slice(-TOGGLED_KEPT),
            });
        },
    },
    {
        // The left panel's tab, remembered per browser.
        id: 'left-panel.tab',
        label: 'Show a Left Panel Tab',
        scope: application,
        shows: false,
        run: (context, arg) => context.workspace.set({ leftTab: arg as LeftTab }),
    },
    command('help.about', 'About Litryn', dialog('about'), {
        shows: false,
        menuTest: 'about.open',
    }),
    command('session.reconnect', 'Retry Connection', (context) => reconnect(context, false), {
        shows: false,
    }),
    command('session.takeover', 'Take Over This Session', (context) => reconnect(context, true), {
        shows: false,
    }),
];

// The commands of the page's own buttons: the New dialog, the Problems list, the preview's
// Retry and Trust and its empty state.
const pageSpecs: readonly CommandSpec[] = [
    command('file.new-document', 'Create Document', newDocument, { shows: false }),
    command(
        'file.recovery-bundle',
        'Download Recovery Bundle',
        ({ services }) => services.files.recovery(),
        { shows: false },
    ),
    command('session.render', 'Retry', render, { shows: false }),
    command('session.trust', 'Trust', ({ services }) => services.session.command('trust'), {
        shows: false,
    }),
    command('view.show-source', 'Show Source', ({ services }) => services.showSource('source'), {
        shows: false,
    }),
];

export const commandSpecs: readonly CommandSpec[] = [
    ...fileSpecs,
    ...editSpecs,
    ...textSpecs,
    ...viewSpecs,
    ...canvasViewSpecs,
    ...windowSpecs,
    ...pageSpecs,
    ...propertySpecs,
    ...layerSpecs,
    ...textObjectSpecs,
    ...objectPropertySpecs,
    ...pagePropertySpecs,
    ...compositionSpecs,
    ...paragraphSpecs,
    ...styleSpecs,
    ...styleApplySpecs,
    ...storySpecs,
    ...objectSpecs,
    ...pageMenuSpecs,
    ...paginateSpecs,
    ...outlineSpecs,
    ...pageFindSpecs,
];
