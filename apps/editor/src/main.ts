// The composition root (docs/EDITOR_APP.md "Browser app structure"): it creates the store, the
// events and the command registry, hands each slice writer to its one owner, mounts the shell into
// the page's regions, creates the core services with their typed dependencies (root/services.ts)
// and hands the owners not yet moved to components a view over them (editor_ports.ts). Each owner
// owns its state; the view reads it live, never a copy of snapshots, queues or publication
// lifecycle state. The tokens and element rules first, then the legacy stylesheet; the kit's
// stylesheets follow through their modules, and the build emits them all as the one style.css.
import './ui/styles/tokens.css';
import './ui/styles/base.css';
import './style.css';
// Lazily loaded parts' stylesheets load with the shell's, so a part never paints unstyled.
import './ui/gallery/gallery.css';
import './ui/kit/dialog.css';
import './ui/dialogs/recovery_panel.css';
import { createPublishing } from './publishing';
import { editorPorts, type Hosts, type RootPorts } from './editor_ports';
import { createUi } from './ui';
import { createRegistry, type Registry } from './commands/registry';
import { commandSpecs } from './commands/specs';
import { createRecoveryService } from './core/recovery';
import { openRecoveryStore } from './core/recovery_store';
import { createSelection } from './core/selection';
import type { SourceViews } from './core/source';
import type { StageTiming } from './core/stage_timing';
import { languagesKept } from './edits/languages';
import { createStoreMirror } from './core/store_mirror';
import { commandServices, type Owners } from './root/command_services';
import { createServices, type Parts } from './root/services';
import { createEvents, type DialogName, type Events, type ReferencePick } from './state/events';
import { initialState } from './state/slices';
import { browserStorage, loadPreferences, savePreferences } from './state/preferences';
import { createStore } from './state/store';
import { createDock } from './ui/dock/dock';
import { createLeftPanel } from './ui/shell/left_panel';
import { watchReleaseGone } from './ui/release_gone';
import { problemTexts } from './problem_text';
import { createCompositionProperties } from './ui/properties/composition_properties';
import { createDocumentProperties } from './ui/properties/document_properties';
import { createLayerProperties } from './ui/properties/layer_properties';
import { createPageProperties } from './ui/properties/page_properties';
import { prepareInspectionReader } from './inspection_reader';
import { createPropertiesFrame, lazyComponent } from './ui/properties/properties_frame';
import type { UiContext } from './ui/shell/context';
import { createPageFind } from './ui/canvas/page_find';
import { createShell, type Shell } from './ui/shell/shell';
import type { RecoveryPanel } from './ui/dialogs/recovery_panel';
import { createCompletion } from './ui/source/completion';
import { findBar, openReplace } from './ui/source/find_bar';
import { sourceBlink, sourceHighlight, sourceTheme } from './ui/source/highlight';
import { createSourcePane } from './ui/source/source_pane';
import { createSplitter } from './ui/source/splitter';
const diagStack = () => (new Error().stack ?? '').split('\n').slice(1, 9).join(' | ');
document.addEventListener(
    'submit',
    (e) =>
        console.error(
            'SUBMIT-DIAG submit',
            (e.target as HTMLFormElement).id,
            (e as SubmitEvent).submitter?.outerHTML.slice(0, 200),
            diagStack(),
        ),
    true,
);
document.addEventListener(
    'click',
    (e) => {
        if (!e.isTrusted)
            console.error(
                'SUBMIT-DIAG click',
                (e.target as Element).outerHTML?.slice(0, 200),
                diagStack(),
            );
    },
    true,
);
console.error('SUBMIT-DIAG start', document.readyState, performance.now());
document.addEventListener(
    'securitypolicyviolation',
    (e) => {
        const t = e.target as Element | Document;
        console.error(
            'SUBMIT-DIAG violation',
            e.violatedDirective,
            e.blockedURI,
            e.sourceFile,
            e.lineNumber,
            e.columnNumber,
            e.sample,
            'outerHTML' in t ? t.outerHTML.slice(0, 300) : 'document',
            'closest' in t ? (t.closest('[id]')?.id ?? '') : '',
            document.activeElement?.outerHTML.slice(0, 200),
            performance.now(),
            diagStack(),
        );
    },
    true,
);
const diagSubmit = HTMLFormElement.prototype.submit;
HTMLFormElement.prototype.submit = function (this: HTMLFormElement) {
    console.error('SUBMIT-DIAG form.submit', this.id, diagStack());
    diagSubmit.call(this);
};


const { store, writers } = createStore(initialState());
const storage = browserStorage();
writers.workspace.set(loadPreferences(storage));
// File › Keep All Languages Offline shows where the browser app's service worker holds packs.
void languagesKept().then((keepLanguages) => writers.workspace.set({ keepLanguages }));
store.watch(
    (s) => s.workspace,
    (workspace) => savePreferences(storage, workspace),
);
const events = createEvents();
const selection = createSelection(writers.selection);
let shell: Shell | null = null;
let sourcePane: ReturnType<typeof createSourcePane> | null = null;
// The services, filled in creation order, and the owners not yet moved to components.
const parts = {} as Parts;
const owners = {} as Owners;
const stageTiming: StageTiming = {};
// A document New made takes its caret on its first adoption.
let newDocumentCaret = false;

// The elements the services and owners render into, looked up here only (when first asked for).
const element = <T extends HTMLElement>(id: string) => document.getElementById(id) as T;
const hosts: Hosts = {
    get root() {
        return document.documentElement;
    },
    get source() {
        return sourcePane!.host;
    },
    get preview() {
        return element<HTMLIFrameElement>('native-frame');
    },
    get problemOffer() {
        return element('problem-popover');
    },
    get name() {
        return shell!.menuBar.name;
    },
    get openFile() {
        return element<HTMLInputElement>('open-file');
    },
    get extractSource() {
        return element('project-extract-source');
    },
    // Local recovery's panel, in a tab whose page the browser owns.
    get recovery() {
        return globalThis.document?.documentElement.dataset.litrynBrowserOwned === 'true'
            ? element('recovery-panel-slot')
            : null;
    },
};

// The shell's elements, the source pane and its splitter take the places of the page's slots.
function mountShell(mounted: Shell, source: ReturnType<typeof createSourcePane>) {
    element('shell-menu-bar').replaceWith(mounted.menuBar.root);
    element('shell-action-bar').replaceWith(mounted.actionBar.root);
    element('shell-status-bar').replaceWith(mounted.statusBar.root);
    element('source-pane-slot').replaceWith(source.root);
    const splitter = createSplitter();
    element('source-splitter').replaceWith(splitter.root);
    splitter.show();
}

// Properties' frame: its header and sections take the places of the panel's slots, and the dock
// its own.
function mountProperties(ui: UiContext) {
    const frame = createPropertiesFrame(ui, [
        { scopes: ['page'], component: createPageProperties(ui) },
        { scopes: ['page'], component: createDocumentProperties(ui) },
        { scopes: ['page'], component: createCompositionProperties(ui) },
        { scopes: ['page'], component: createLayerProperties(ui) },
        {
            scopes: ['text'],
            component: lazyComponent(() =>
                import('./ui/properties/text_properties').then((m) => m.createTextProperties(ui)),
            ),
        },
    ]);
    element('properties-header-slot').replaceWith(frame.header);
    element('properties-slot').replaceWith(frame.root);
    // The dock stands at the foot of the Properties column.
    element('dock-slot').replaceWith(createDock(ui).root);
}

// The left panel's Pages, Layers and Outline stand in its tabs.
function mountLeftPanel(ui: UiContext) {
    const [pages, layers, outline] = ['left-pages', 'layers', 'outline-panel'].map(element);
    createLeftPanel(ui, element('pages-panel'), { pages, layers, outline });
}

// The Edit Style and New Style dialogs load when first wanted; the style Edit Style shows is read
// at each revision while it is open.
function mountStyleDialogs(ui: UiContext) {
    let editor: Promise<unknown> | null = null;
    store.watch(
        (s) => s.workspace.editingStyle,
        (style) => {
            if (style)
                editor ??= import('./ui/dialogs/edit_style').then((m) => m.createEditStyle(ui));
        },
    );
    store.watch(
        (s) =>
            [
                s.workspace.editingStyle,
                s.session.revision,
                s.session.pending,
                s.model.publishing?.key.revision,
            ].join('\n'),
        () => {
            const style = store.get().workspace.editingStyle;
            if (style) void parts.queries.style(style);
        },
    );
    // Insert › Reference… and Page Reference… load their dialog when first wanted.
    let references: Promise<{ open(pick: ReferencePick): void }> | null = null;
    events.on('pick-reference', (pick) => {
        references ??= import('./ui/dialogs/reference_picker').then((m) =>
            m.createReferencePicker(),
        );
        void references.then((d) => d.open(pick));
    });
    let info: Promise<{ open(): void }> | null = null;
    events.on('open-dialog', (name) => {
        if (name !== 'document-info') return;
        info ??= import('./ui/dialogs/document_info').then((m) => m.createDocumentInfo(ui));
        void info.then((d) => d.open());
    });
    let creator: Promise<{ open(fromSelection: boolean): void }> | null = null;
    events.on('open-dialog', (name) => {
        if (name !== 'new-style' && name !== 'new-style-from-selection') return;
        creator ??= import('./ui/dialogs/new_style').then((m) => m.createNewStyle(ui));
        void creator.then((d) => d.open(name === 'new-style-from-selection'));
    });
}

// The page's own buttons run their commands; a dialog's Close or Cancel closes it.
function wirePageButtons(commands: Registry, events: Events) {
    for (const button of document.querySelectorAll<HTMLButtonElement>('[data-run]'))
        button.addEventListener('click', () => void commands.run(button.dataset.run!));
    for (const button of document.querySelectorAll<HTMLButtonElement>('[data-close-dialog]')) {
        const name = button.dataset.closeDialog as DialogName;
        button.addEventListener('click', () => events.emit('close-dialog', name));
    }
}

function createCommands(): Registry {
    const services = commandServices(parts, owners, {
        hosts,
        caretOnNewDocument: () => (newDocumentCaret = true),
        showFormats: selection.formats,
    });
    return createRegistry(
        commandSpecs,
        {
            services,
            switchPane: () => owners.ui.switchPane(),
            sourcePane: (open) => owners.ui.showSource(open),
            zoom: (value) => owners.ui.setZoom(value),
            stepPage: (by) => owners.ui.stepPage(by),
            workspace: writers.workspace,
            state: () => store.get(),
            events,
            notify: (text, kind) => owners.ui.message(text, kind),
        },
        store,
        writers.feedback,
        /Mac|iPhone|iPad/.test(navigator.platform),
    );
}

function createRoot(): RootPorts {
    const commands = createCommands();
    // The composition test composes the root without a page (tests/editor_assembly.mjs).
    if (globalThis.document) {
        const ui = { store, commands, events };
        shell = createShell(ui, document.body, document.documentElement);
        sourcePane = createSourcePane(ui);
        mountShell(shell, sourcePane);
        // The page's find bar stands over the pages.
        element('document-pane').append(createPageFind(ui).root);
        mountProperties(ui);
        mountLeftPanel(ui);
        mountStyleDialogs(ui);
        wirePageButtons(commands, events);
    }
    const mirror = createStoreMirror(writers.session, writers.publication);
    return {
        store,
        events,
        commands,
        hosts,
        stageTiming,
        menus: {
            get isOpen() {
                return shell?.menuBar.menus.isOpen ?? false;
            },
            close: () => shell?.menuBar.menus.close(),
        },
        mirror: () => mirror(parts.session, parts.publication, parts.source.composing),
        showObject: selection.object,
        // The page's text holds a caret or a range: text is the subject, and the typography
        // Properties for text shows is read for it. The page's caret takes the text from Source
        // only while the page holds the keyboard: the page shown again after an edit, while the
        // person has gone on to Source, leaves Source's caret the subject.
        showCaret(present) {
            const { subject } = store.get().selection;
            const inSource = subject.kind === 'text' && !subject.page;
            if (present && inSource && owners.ui?.activePane === 'source') return;
            selection.caret(present);
            if (present) parts.queries.followParagraph();
        },
        showPage: selection.page,
        showView: (view) => writers.workspace.set(view),
        get newDocumentCaret() {
            return newDocumentCaret;
        },
        set newDocumentCaret(wanted) {
            newDocumentCaret = wanted;
        },
    };
}

// The source pane's views the projection renders with: the completion list, the find bar and
// the highlighting.
function sourceViews(): SourceViews {
    const completion = createCompletion({
        view: () => (parts.source.ready ? parts.source.view : null),
        composing: () => parts.source.composing,
        identity: () => {
            const current = parts.session.current;
            return current
                ? `${current.document}:${current.revision}:${current.libraryGeneration}`
                : null;
        },
        query: () => parts.session.queryCommandSchema(),
    });
    return {
        extensions: [...completion.extensions, sourceTheme, sourceBlink],
        findBar,
        openReplace,
        highlight: sourceHighlight,
        typed: (state) => completion.typed(state),
    };
}

// Local recovery, its status bar item and its panel, in a tab whose page the browser owns. The
// panel loads after the first view: copies are kept only once it has turned them on.
function createLocalRecovery(): Parts['recovery'] {
    const slot = hosts.recovery;
    if (!slot) return { checkpoint: () => {} };
    let panel: RecoveryPanel | null = null;
    const recovery = createRecoveryService({
        session: {
            current: () => parts.session.current,
            queryRecoveryFiles: (document, revision) =>
                parts.session.queryRecoveryFiles(document, revision),
        },
        replaceDocument: (route, extra) => parts.files.replaceDocument(route, extra),
        download: (bytes, name) => parts.files.download(bytes, name),
        storage: openRecoveryStore,
        report: (text) => panel?.report(text),
        changed: () => void panel?.refresh(),
        confirm: (question) => confirm(question),
    });
    void import('./ui/dialogs/recovery_panel').then(({ createRecoveryPanel }) => {
        panel = createRecoveryPanel(recovery);
        slot.replaceWith(panel.root);
        shell?.statusBar.recovery.append(panel.item);
    });
    return recovery;
}

/** Creates the root, the owners and the services in order, then connects the session. */
function compose(): Promise<void> {
    // The page's geometry reader compiles while the session starts; a failure here is retried
    // when the first page asks for it.
    if (globalThis.document) prepareInspectionReader().catch(() => {});
    const root = createRoot();
    const ports = editorPorts({
        root,
        services: parts,
        owners: {
            get activePane() {
                return owners.ui.activePane;
            },
            set activePane(pane) {
                owners.ui.activePane = pane;
            },
            showSource: (open, focus) => owners.ui.showSource(open, focus),
            refreshPublishing: () => owners.publishing.refreshPublishing(),
        },
    });
    owners.ui = createUi(ports);
    createServices(
        {
            hosts,
            events,
            stageTiming,
            model: writers.model,
            sourceViews: sourceViews(),
            caret: { wanted: () => newDocumentCaret, placed: () => (newDocumentCaret = false) },
            ui: () => owners.ui,
            commands: () => root.commands,
            declarations: () => store.get().workspace.declarations,
            showFormats: selection.formats,
            showSourceCaret() {
                selection.source();
                parts.queries.followParagraph();
            },
            sourceSubject: () => {
                const { subject } = store.get().selection;
                return subject.kind === 'text' && !subject.page;
            },
        },
        parts,
    );
    // File › Dependencies… loads its dialog when first opened.
    let dependencies: Promise<{ openDependencies(): void }> | null = null;
    owners.dependencies = {
        openDependencies() {
            dependencies ??= import('./dependencies').then((m) => m.createDependencies(ports));
            void dependencies.then((d) => d.openDependencies());
        },
    };
    parts.recovery = createLocalRecovery();
    watchRelease(
        () => void root.commands.run('file.save'),
        () => parts.session.current && parts.recovery.checkpoint(parts.session.current),
    );
    owners.publishing = createPublishing(ports);
    return parts.session.connect();
}

/** The release gone from its host: one message offering Save and Reload. */
function watchRelease(save: () => void, checkpoint: () => void) {
    watchReleaseGone({
        text: problemTexts[4068]!,
        save,
        checkpoint,
        mount: (bar) => document.getElementById('notice')?.after(bar),
    });
}

// The component kit's gallery is a development page at #kit; it opens no session.
if (globalThis.location?.hash === '#kit') (await import('./ui/gallery/gallery')).showKitGallery();
else await compose();
