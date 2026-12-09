import type { NativeInputSink } from './native_bridge';
import { StreamLanguage } from '@codemirror/language';
import type { AnnotationType, StateEffectType } from '@codemirror/state';
import { ChangeSet, EditorState, StateField } from '@codemirror/state';
import type { DecorationSet } from '@codemirror/view';
import { EditorView } from '@codemirror/view';
import type { NativePreview } from './native_bridge';
import type {
    CompositionState,
    FormatInfo,
    Problem,
    Snapshot,
    SourceChange,
    PublishingChange,
} from './protocol';
import { type PublicationTransfer } from './publication';
import { RenderSchedule } from './render_schedule';
import { VisualContinuation } from './visual_continuation';
export type Intent = {
    queuedAt: number;
    changes: SourceChange[];
    set: ChangeSet;
    bytes: number;
    group: string;
};
export interface EditorPorts {
    readonly refreshPublishing: () => void;
    readonly queryRecoveryFiles: (document: string, revision: string) => Promise<Snapshot>;
    readonly captureProject: (
        document: string,
        revision: string,
        snapshot: string,
    ) => Promise<Snapshot>;
    readonly queryTypography: (
        request: { style: string } | { target: string[] },
        document: string,
        revision: string,
    ) => Promise<Snapshot>;
    readonly queryPublishing: () => Promise<Snapshot>;
    readonly queryCommandSchema: () => Promise<Snapshot>;
    readonly queryOutline: (document: string, revision: string) => Promise<Snapshot>;
    readonly queryExplanation: (
        target: string[] | null,
        document: string,
        revision: string,
        publication: string,
    ) => Promise<Snapshot>;
    readonly querySourceAt: (
        target: string[],
        component: boolean,
        document: string,
        revision: string,
    ) => Promise<Snapshot>;
    readonly queryLibraries: () => Promise<string>;
    readonly readLibrary: (path: string) => Promise<Uint8Array>;
    readonly supplyLibrary: (path: string, bytes: string) => Promise<void>;
    readonly openDependencies: () => void;
    readonly queryProof: (
        request: import('./protocol').ProofRequest,
        document: string,
        revision: string,
        publication: string,
    ) => Promise<Snapshot>;
    readonly changePublishing: (
        intention: PublishingChange,
        document: string,
        revision: string,
    ) => Promise<void>;
    readonly selectStory: (
        story: string | null,
        document: string,
        revision: string,
    ) => Promise<void>;
    readonly checkpoint: (snapshot: Snapshot) => void;
    readonly problemUpdate: StateEffectType<Problem[]>;
    readonly problemNames: Record<number, string>;
    readonly problemName: (p: Problem) => string;
    readonly sourceProblems: StateField<DecorationSet>;
    readonly remote: AnnotationType<boolean>;
    frame: HTMLIFrameElement;
    preparedFrame: HTMLIFrameElement | null;
    installation: AbortController | null;
    installationUrl: string;
    installedUrl: string;
    installationTask: Promise<void>;
    readonly draining: boolean; // A detached obsolete transfer is still settling.
    readonly page: string;
    readonly writer: string;
    current: Snapshot | null;
    view: EditorView;
    busy: boolean;
    disconnected: boolean;
    activePane: string;
    pending: Intent[];
    pendingBytes: number;
    // A document just made by New takes its initial caret on its first adoption.
    newDocumentCaret?: boolean;
    wantedRender: boolean;
    readonly renderSchedule: RenderSchedule;
    sourceBoundary: number;
    inFlightSource: Intent | null;
    sourceComposition: boolean;
    compositionDraft: ChangeSet | null;
    compositionStart: EditorState | null;
    sourceCompositionDispose: () => void;
    readonly queryWaiters: (() => void)[];
    querying: boolean;
    formatKey: string;
    formats: FormatInfo[];
    zoom: number;
    fitWidth: boolean;
    saving: boolean;
    progressShow: number;
    progressHide: number;
    readonly barrierWaiters: (() => void)[];
    readonly historyWaiting: number;
    readonly continuation: VisualContinuation;
    continuationReason: string;
    adoptingFrame: boolean;
    continuationSink: HTMLElement & { value?: string; editContext?: any };
    readonly reuseStatistics: (p: NativePreview | undefined) => {
        version: number;
        hits: number;
        misses: number;
        keyBytes: number;
        comparisonBytes: number;
        probes: number;
        avoidedSearch: {
            candidates: number;
            states: number;
            edges: number;
            materializations: number;
        };
    } | null;
    readonly stageTiming: {
        publication?: {
            document: string;
            revision: string;
            publication: string;
            generation?: string;
            phase: string;
            error?: string;
        };
        command?: {
            document: string;
            revision: string;
            kind: unknown;
            cpuUs: number;
            roundTripMs: number;
        };
        render?: { document: string; revision: string; roundTripMs: number };
        sourceQueueWaitMs?: number;
        frame?: {
            document: string;
            revision: string;
            publication: string;
            readinessMs: number;
            transfer?: PublicationTransfer;
            planReuse?: ReturnType<EditorPorts['reuseStatistics']>;
            paint?: {
                pages: number;
                reusedPages: number;
                parsedPages: number;
                reusedOutlines: number;
            };
            readerMarks: { name: string; ms: number }[];
        };
    };
    readonly message: (text: string) => void;
    readonly post: (route: string, body: Record<string, unknown>) => Promise<Snapshot>;
    readonly discardFrame: (target: HTMLIFrameElement) => void;
    readonly cancelInstallation: () => void;
    readonly retire: (keepPaint?: boolean) => void;
    readonly upToDate: () => boolean;
    readonly progress: (updating: boolean) => void;
    readonly statusText: (id: string, value: string) => void;
    readonly status: () => void;
    readonly nextPageCount: () => number;
    readonly sourcePosition: () => void;
    readonly adopt: (
        next: Snapshot,
        replaceSource?: boolean,
        sourceAcknowledgement?: boolean,
    ) => void;
    readonly queueSource: (changes: ChangeSet, group?: string) => void;
    readonly sourceChanges: (changes: ChangeSet) => { items: SourceChange[]; bytes: number };
    readonly scheduleRender: (immediate?: boolean) => void;
    readonly pump: () => Promise<void>;
    readonly command: (kind: string, extra?: Record<string, unknown>) => Promise<Snapshot | null>;
    readonly litrynSyntax: StreamLanguage<unknown>;
    readonly makeState: (text: string) => EditorState;
    readonly installSourceComposition: () => void;
    readonly focusEditor: (pane?: string) => void;
    readonly mode: (value: string, focus?: boolean) => void;
    readonly applyZoom: (target?: HTMLIFrameElement, keepCaret?: boolean) => void;
    readonly frameResize: ResizeObserver;
    readonly prepareFrame: (url: string) => void;
    readonly prepareInstallation: (url: string) => void;
    readonly interruptContinuation: (reason: string, uncertain?: string) => void;
    readonly installContinuationSink: () => void;
    readonly continueVisual: () => Promise<void>;
    readonly selectionCommand: () => {
        visual: boolean;
        target: string[];
        from: number;
        to: number;
    } | null;
    readonly selectionKey: () => string;
    readonly refreshFormats: () => Promise<void>;
    // The refusal it showed, or null when the document was replaced or nothing was asked.
    readonly replaceDocument: (
        route: string,
        extra?: Record<string, unknown>,
    ) => Promise<Snapshot | null>;
    readonly bytes: (value: string) => Uint8Array<ArrayBuffer>;
    readonly download: (bytes: Uint8Array, name: string) => void;
    readonly recovery: () => void;
    readonly sourceBarrier: () => Promise<void>;
    renaming: boolean;
    readonly renameDocument: (value: string) => Promise<void>;
    readonly filenameInput: HTMLInputElement;
    readonly save: (downloadOnly?: boolean, project?: boolean) => Promise<void>;
    readonly showLineFacts: () => void;
    typographyKey: string;
    typographyState: CompositionState | null;
    readonly positionTypography: () => void;
    readonly refreshTypography: () => Promise<void>;
    readonly beginTypographyAction: () => (text: string) => void;
    readonly dispatch: (name: string) => Promise<void>;
    pointerZoom: boolean;
    readonly splitter: HTMLElement;
    split: number;
    readonly setSplit: (value: number) => void;
    readonly shortcut: (event: KeyboardEvent) => boolean;
    readonly connect: (takeover?: boolean) => Promise<void>;
}
