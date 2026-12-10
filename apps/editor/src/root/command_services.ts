// The commands' services (commands/services.ts): the core services themselves, and the panes and
// panels that the owners not yet moved to components still hold. The registry is created before
// the services, so each is read when a command runs.
import type { CommandServices } from '../commands/services';
import type { Hosts } from '../editor_ports';
import type { Formats, InTextSubject } from '../state/slices';
import type { Ui } from '../ui';
import type { Parts } from './services';

/** The owners not yet moved to components, created after the registry. */
export interface Owners {
    ui: Ui;
    publishing: { refreshPublishing(): void; revealSubject(): boolean };
    dependencies: { openDependencies(): void };
}

export function commandServices(
    parts: Parts,
    owners: Owners,
    root: {
        readonly hosts: Hosts;
        caretOnNewDocument(): void;
        showFormats(formats: Formats): void;
        selectInText(subject: InTextSubject | null): void;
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
        post: (route, body) => parts.transport.post(route, body),
        onPage: () => ui().activePane === 'document',
        usePane: (pane) => (ui().activePane = pane),
        showSource: (focus) => ui().showSource(true, focus),
        hideSource: () => ui().showSource(false),
        caretOnNewDocument: () => root.caretOnNewDocument(),
        sourceOpen: () => ui().sourceOpen(),
        revealSubject: () => owners.publishing.revealSubject(),
        focusEditor: () => ui().focusEditor(),
        openDependencies: () => owners.dependencies.openDependencies(),
        openFile: () => root.hosts.openFile.click(),
        showFormats: (formats) => root.showFormats(formats),
        selectInText: (subject) => root.selectInText(subject),
    };
}
