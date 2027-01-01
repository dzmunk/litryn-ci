// The commands' services (commands/services.ts): the core services themselves, and the panes and
// panels that the owners not yet moved to components still hold. The registry is created before
// the services, so each is read when a command runs.
import type { CommandServices } from '../commands/services';
import type { Hosts } from '../editor_ports';
import type { EditorState, Formats, InTextSubject, MadeSubject } from '../state/slices';
import { steadyFormats } from '../state/steady_formats';
import type { Store } from '../state/store';
import type { Ui } from '../ui';
import type { Parts } from './services';
import type { createPublishing } from '../publishing';

/** The owners not yet moved to components, created after the registry. */
export interface Owners {
    ui: Ui;
    publishing: ReturnType<typeof createPublishing>;
    dependencies: { openDependencies(): void };
}

/** Keep the states from the key press through publication. A submitted key waiting for a query
 * already counts as landing, even while the old page is current and the session queue empty. */
export function steadyShow(
    parts: Parts,
    show: (formats: Formats, chosen?: boolean) => void,
    store: Store<EditorState>,
) {
    return steadyFormats(
        show,
        store,
        () => !!parts.session && (parts.session.landing || !parts.publication.upToDate()),
        () => void parts.input?.refreshFormats(),
    );
}

export function commandServices(
    parts: Parts,
    owners: Owners,
    root: {
        readonly hosts: Hosts;
        showFormats(formats: Formats): void;
        selectInText(subject: InTextSubject | MadeSubject | null): void;
    },
): CommandServices {
    const ui = () => owners.ui;
    return {
        get session() {
            return parts.session;
        },
        get input() {
            return parts.input;
        },
        get publication() {
            return parts.publication;
        },
        get files() {
            return parts.files;
        },
        get queries() {
            return parts.queries;
        },
        get source() {
            return parts.source;
        },
        ask: (route, body) => parts.transport.ask(route, body),
        onPage: () => parts.session.turnOnPage ?? ui().activePane === 'document',
        usePane: (pane) => (ui().activePane = pane),
        showSource: (focus) => ui().showSource(true, focus),
        hideSource: () => ui().showSource(false),
        showPage: () => ui().showPage(true),
        sourceOpen: () => ui().sourceOpen(),
        revealSubject: () => owners.publishing.revealSubject(),
        outlined: () => (ui().activePane === 'document' ? owners.publishing.outlined() : null),
        focusEditor: () => ui().focusEditor(),
        openDependencies: () => owners.dependencies.openDependencies(),
        openFile: () => root.hosts.openFile.click(),
        showFormats: (formats) => root.showFormats(formats),
        selectInText: (subject) => root.selectInText(subject),
    };
}
