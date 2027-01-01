// The publication service: the preview frame that shows the current publication, and the one
// serial owner that installs each next publication in it (EDITOR_APP "Visual authority and reader").
// A publication is shown only while it is the session's current one; a superseded installation
// loses its authority at once and is never staged or adopted.
import type { CarriedUpdate } from '../exchange';
import type { Snapshot } from '../protocol';
import type { Looks } from '../transport';
import { nextFrame } from './publication_frame';
import { prepareFrame } from './publication_install';
import {
    cancelInstallation,
    discardFrame,
    installing,
    looks,
    pendingNear,
    type Publication,
    type PublicationDeps,
    type PublicationState,
} from './publication_state';

export type { PublicationDeps };

export interface PublicationService {
    readonly frame: HTMLIFrameElement;
    /** The frame a publication is on its way to beside the shown one, whose place it takes. */
    readonly preparedFrame: HTMLIFrameElement | null;
    readonly installation: AbortController | null;
    readonly installationUrl: string;
    readonly installedUrl: string;
    /** The publication whose complete sections an update for `document` may be a delta against. */
    base(document: string): string | null;
    /** An obsolete transfer is still settling. */
    readonly draining: boolean;
    /** The frame is being replaced: focus moves it makes are not the person's. */
    readonly adoptingFrame: boolean;
    discardFrame(target: HTMLIFrameElement): void;
    cancelInstallation(): void;
    /** Retires the shown publication's authority, keeping its paint if asked. */
    retire(keepPaint?: boolean): void;
    /** Whether the frame shows the session's current publication, with nothing pending. */
    upToDate(): boolean;
    /** Resolves once no publication is on its way to a frame, whether it was shown or not: the
     * event an action that waits for the publication it asked for awaits. */
    installed(): Promise<void>;
    /** The shown current publication's pages left pending (PUBLISHING "Pending pages"): the exact
     * ones before the first pending page, of how many; null when it has none or is not shown. */
    pendingPages(): { exact: number; pages: number } | null;
    /** Whether a page near the view, or one the Pages list shows, is left pending. */
    pendingNear(): boolean;
    /** Whether a held button goes on extending the selection on the page shown. */
    selecting(): boolean;
    /** Where the page looks, which every request states. */
    looks(): Looks;
    /** The Pages list shows the pages from `first` to before `end`; [0, 0] none. */
    lists(pages: readonly [first: number, end: number]): void;
    /** Shows the publication at `url`: installed in place when the shown frame can, else in the
     * next one, which takes its place. */
    prepareFrame(url: string): void;
    /** The update a command's exchange carries for `rendered`'s publication, which its
     * installation takes instead of asking for it. */
    carry(rendered: Snapshot, update: Promise<CarriedUpdate | null>): void;
}

function retire(p: Publication, keepPaint = false) {
    cancelInstallation(p);
    const preview = p.state.frame.contentWindow?.litrynPreview;
    if (preview) preview.retire(preview.publication, keepPaint);
}

function upToDate({ state, deps }: Publication) {
    const preview = state.frame.contentWindow?.litrynPreview;
    const current = deps.session.current();
    return (
        !!current &&
        !deps.session.hasPending() &&
        !deps.session.busy() &&
        !deps.session.disconnected() &&
        !deps.session.composing() &&
        current.preview === 'current' &&
        !state.installation &&
        !!preview?.isActive() &&
        preview.identity.revision === current.revision &&
        preview.identity.publication === current.artifact?.publication &&
        preview.identity.generation === current.artifact?.generation
    );
}

function carry({ state }: Publication, rendered: Snapshot, update: Promise<CarriedUpdate | null>) {
    const { document, artifact } = rendered;
    if (!artifact) return void (state.carried = null);
    const { publication, generation } = artifact;
    state.carried = { document, publication, generation, update };
}

/** The service's state over its dependencies, before any publication is shown. */
export function createPublicationState(deps: PublicationDeps): Publication {
    const state: PublicationState = {
        frame: deps.preview,
        nextFrame: null,
        installation: null,
        installationUrl: '',
        installedUrl: '',
        installedBase: null,
        installationTask: Promise.resolve(),
        carried: null,
        adoptingFrame: false,
        draining: null,
        installedWaiters: [],
        frameResize: new ResizeObserver(() => deps.fitPane()),
        listed: [0, 0],
    };
    state.frameResize.observe(state.frame);
    return { state, deps };
}

export function createPublicationService(deps: PublicationDeps): PublicationService {
    const p = createPublicationState(deps);
    const { state } = p;
    // The first publication's frame loads its shell while the session still opens.
    void Promise.resolve(window.litrynFramesAnswered).then(
        () => {
            if (!state.installedUrl) nextFrame(p);
        },
        () => {}, // browser/start.mjs says why nothing can open.
    );
    return {
        get frame() {
            return state.frame;
        },
        get preparedFrame() {
            return state.installation && state.nextFrame;
        },
        get installation() {
            return state.installation;
        },
        get installationUrl() {
            return state.installationUrl;
        },
        get installedUrl() {
            return state.installedUrl;
        },
        base: (document) =>
            state.installedBase?.document === document ? state.installedBase.publication : null,
        get draining() {
            return !!state.draining;
        },
        get adoptingFrame() {
            return state.adoptingFrame;
        },
        discardFrame,
        cancelInstallation: () => cancelInstallation(p),
        retire: (keepPaint) => retire(p, keepPaint),
        upToDate: () => upToDate(p),
        installed: () =>
            installing(p)
                ? new Promise<void>((resolve) => state.installedWaiters.push(resolve))
                : Promise.resolve(),
        pendingPages: () =>
            upToDate(p)
                ? (state.frame.contentWindow?.litrynPreview?.pendingPages?.() ?? null)
                : null,
        pendingNear: () => upToDate(p) && pendingNear(p),
        selecting: () => !!state.frame.contentWindow?.litrynPreview?.dragging?.(),
        looks: () => looks(p),
        lists: (pages) => void (state.listed = pages),
        prepareFrame: (url) => prepareFrame(p, url),
        carry: (rendered, update) => carry(p, rendered, update),
    };
}
