// What the owners not yet moved to components read (ui.ts, publishing.ts, dependencies.ts and the
// panels they create): a view over the core services and the root that `main.ts` composes. A
// member reads its owner's state at the moment it is read; only the active pane and the next
// document's caret are written through it.
import type { EditorView } from '@codemirror/view';
import type { Registry } from './commands/registry';
import type { FilesService } from './core/files';
import type { PublicationService } from './core/publication';
import type { QueriesService } from './core/queries';
import type { SessionService } from './core/session';
import type { SourceService } from './core/source';
import type { StageTiming } from './core/stage_timing';
import type { VisualInputService } from './core/visual_input';
import type { Events } from './state/events';
import type { EditorState, ObjectSubject, WorkspaceState } from './state/slices';
import type { Store } from './state/store';

export type { Intent } from './core/session_state';

/** The elements the root hands over. */
export interface Hosts {
    /** The editor's root element. */
    readonly root: HTMLElement;
    readonly source: HTMLElement;
    readonly preview: HTMLIFrameElement;
    /** The offer a problem's mark makes on the page (ui/canvas/problem_popover.ts). */
    readonly problemOffer: HTMLElement;
    readonly name: HTMLInputElement;
    readonly openFile: HTMLInputElement;
    readonly extractSource: HTMLElement;
    /** Local recovery's panel slot, in a tab whose page the browser owns. */
    readonly recovery: HTMLElement | null;
}

/** The root's own parts the owners read. */
export interface RootPorts {
    readonly store: Store<EditorState>;
    readonly events: Events;
    readonly commands: Registry;
    readonly hosts: Hosts;
    readonly stageTiming: StageTiming;
    readonly menus: { readonly isOpen: boolean; close(): void };
    /** Copies the session's facts into the store. */
    mirror(): void;
    /** Copies at once what commitment decides (the history, the work in flight) into the store. */
    mirrorCommit(): void;
    showObject(object: ObjectSubject | null, chosen?: boolean): void;
    /** Whether the page's text holds a caret or a range. */
    showCaret(present: boolean): void;
    /** The page Properties shows, by its id; `chosen` makes it the subject. */
    showPage(id: string, chosen?: boolean): void;
    showView(view: Partial<Pick<WorkspaceState, 'sourcePane' | 'zoom' | 'fitWidth'>>): void;
    /** A document New made takes its caret on its first adoption. */
    newDocumentCaret: boolean;
}

const SESSION = [
    'current',
    'busy',
    'disconnected',
    'pending',
    'pendingBytes',
    'wantedRender',
    'renderSchedule',
    'querying',
    'trustWaiting',
    'command',
    'sourceBarrier',
    'changePublishing',
    'selectStory',
    'supplyLibrary',
    'readLibrary',
    'queryLibraries',
    'licenseEmbedding',
    'queryCommandSchema',
    'queryComposition',
    'queryExplanation',
    'queryOutline',
    'queryTextObjects',
    'queryProof',
    'completePages',
    'settled',
    'holdCompletion',
    'querySourceAt',
    'queryTypography',
] as const;
const PUBLICATION = [
    'frame',
    'preparedFrame',
    'installation',
    'installationUrl',
    'installedUrl',
    'draining',
    'upToDate',
] as const;
const ROOT = [
    'store',
    'events',
    'commands',
    'hosts',
    'stageTiming',
    'menus',
    'mirror',
    'mirrorCommit',
    'showObject',
    'showCaret',
    'showPage',
    'showView',
] as const;

/** The owners' own members another owner reads. */
interface OwnerPorts {
    /** The pane that has the keyboard: 'source' or 'document'. */
    activePane: string;
    /** Opens or closes the source pane. The keyboard goes to the pane in use, or to the source
     * (`'source'`), or stays (`false`). */
    showSource(open: boolean, focus?: boolean | 'source'): void;
    refreshPublishing(): void;
}

export interface EditorPorts
    extends Pick<SessionService, (typeof SESSION)[number]>,
        Pick<PublicationService, (typeof PUBLICATION)[number]>,
        Pick<FilesService, 'bytes' | 'download' | 'replaceDocument'>,
        Pick<RootPorts, (typeof ROOT)[number] | 'newDocumentCaret'>,
        OwnerPorts {
    readonly view: EditorView;
    readonly sourceComposition: boolean;
    readonly continuation: VisualInputService['continuation'];
    readonly continuationReason: string;
    /** Reads the publishing graph into the `model` slice and returns the reading. */
    readPublishing: QueriesService['publishing'];
    readComposition: QueriesService['composition'];
    interruptContinuation(reason: string, uncertain?: string): void;
    selectionKey(): string;
    /** Gives Source the keyboard as the editor's own focus: its caret does not become the
     * subject, as a caret the person places does. */
    focusSource(): void;
}

/** The root, the services (each read when used, so they may be created after the view) and the
 * owners' members another owner reads. */
interface PortParts {
    readonly root: RootPorts;
    readonly services: {
        readonly session: SessionService;
        readonly source: SourceService;
        readonly publication: PublicationService;
        readonly input: VisualInputService;
        readonly files: FilesService;
        readonly queries: QueriesService;
    };
    readonly owners: OwnerPorts;
}

/** Reads (and for `writable`, writes) each named member on its owner when it is used. */
function forward(
    target: object,
    from: () => object,
    names: readonly string[],
    writable = false,
): void {
    const owner = () => from() as Record<string, unknown>;
    for (const name of names)
        Object.defineProperty(target, name, {
            get: () => owner()[name],
            ...(writable ? { set: (value: unknown) => (owner()[name] = value) } : {}),
            enumerable: true,
        });
}

export function editorPorts({ root, services: parts, owners }: PortParts): EditorPorts {
    const ports = {
        selectionKey: () => parts.input.selectionKey(),
        interruptContinuation: (reason: string, uncertain?: string) =>
            parts.input.interrupt(reason, uncertain),
        readPublishing: () => parts.queries.publishing(),
        readComposition: () => parts.queries.composition(),
        focusSource: () => parts.source.focus(),
        bytes: (value: string) => parts.files.bytes(value),
        download: (bytes: Uint8Array, name: string) => parts.files.download(bytes, name),
        replaceDocument: (route: string, extra?: Record<string, unknown>) =>
            parts.files.replaceDocument(route, extra),
        showSource: (open: boolean, focus?: boolean | 'source') => owners.showSource(open, focus),
        refreshPublishing: () => owners.refreshPublishing(),
    };
    forward(ports, () => parts.session, SESSION);
    forward(ports, () => parts.publication, PUBLICATION);
    forward(ports, () => root, ROOT);
    forward(ports, () => root, ['newDocumentCaret'], true);
    forward(ports, () => owners, ['activePane'], true);
    forward(ports, () => parts.source, ['view']);
    Object.defineProperties(ports, {
        sourceComposition: { get: () => parts.source.composing, enumerable: true },
        continuation: { get: () => parts.input.continuation, enumerable: true },
        continuationReason: { get: () => parts.input.reason, enumerable: true },
    });
    return ports as unknown as EditorPorts;
}
