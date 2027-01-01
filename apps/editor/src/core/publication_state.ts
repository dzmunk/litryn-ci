// The publication service's state, dependencies and the steps its frames and its installation
// share (core/publication.ts).
import type { Snapshot } from '../protocol';
import type { CarriedUpdate } from '../exchange';
import type { SectionBytes, SectionUnits } from '../publication';
import { LIMIT } from '../../host/protocol_constants.mjs';
import type { Looks } from '../transport';
import { type StageTiming, reuseStatistics } from './stage_timing';
import type { MessageKind } from '../messages/say';
import { revealShell } from './shell_reveal';

/** What the service reads from the session and asks of the views. */
export interface PublicationDeps {
    /** The preview frame the canvas hands over, blank; the service replaces it with the first
     * publication's. */
    readonly preview: HTMLIFrameElement;
    readonly session: {
        current(): Snapshot | null;
        hasPending(): boolean;
        /** Work that replaces the publication shown: a command or render in flight, or a change
         * waiting its turn to be sent. */
        busy(): boolean;
        disconnected(): boolean;
        composing(): boolean;
    };
    /** Typing on the page that waits for its caret (VisualContinuation). */
    readonly continuation: { readonly active: boolean; readonly pending: number };
    /** Each document takes its caret with its first publication (core/load_caret.ts). */
    readonly loadCaret: { place(win: Window): void };
    readonly stageTiming: StageTiming;
    /** Scales the pages to the page view where it has another width, with Fit Width. */
    fitPane(): void;
    applyZoom(target?: HTMLIFrameElement, keepCaret?: boolean): void;
    /** Shows a message (messages/say.ts): a refusal unless `kind` says otherwise. */
    message(text: string, kind?: MessageKind): void;
    status(): void;
    refreshFormats(): Promise<void>;
    continueVisual(): Promise<void>;
}

/** The newest complete verified sections: the base a sectioned update may reference. */
interface InstalledBase {
    document: string;
    publication: string;
    sections: SectionBytes;
    units?: SectionUnits;
}

export interface PublicationState {
    frame: HTMLIFrameElement;
    /** The hidden frame that takes the next publication the shown one cannot, its shell loading
     * or loaded (core/publication_frame.ts). */
    nextFrame: HTMLIFrameElement | null;
    installation: AbortController | null;
    installationUrl: string;
    installedUrl: string;
    // A transfer verifies its sections before staging, so one whose installation a later edit
    // superseded still serves as a base; otherwise, while a large document's installations are
    // each superseded, every update would be the complete sections (234 MB a keystroke at 550
    // pages).
    installedBase: InstalledBase | null;
    installationTask: Promise<void>;
    // The update a typed command's exchange carries for the publication it names, installed
    // without asking `update.bin` (core/publication_install.ts).
    carried: {
        document: string;
        publication: string;
        generation: string;
        update: Promise<CarriedUpdate | null>;
    } | null;
    adoptingFrame: boolean;
    // At most one obsolete transfer drains outside the serial installation owner.
    draining: Promise<void> | null;
    // What waits for the installation in progress to end (PublicationService.installed).
    readonly installedWaiters: (() => void)[];
    readonly frameResize: ResizeObserver;
    // The pages the Pages list shows, the first and the last plus one; [0, 0] none.
    listed: readonly [number, number];
}

/** The service's state and dependencies, as its functions take them. */
export interface Publication {
    readonly state: PublicationState;
    readonly deps: PublicationDeps;
}

// The first publication shown makes the page editable: the load budget measures to this mark
// (tests/editor_load_browser.mjs).
export function markEditable() {
    if (!performance.getEntriesByName('litryn-editable').length)
        performance.mark('litryn-editable');
    revealShell();
}

export function discardFrame(target: HTMLIFrameElement) {
    target.contentWindow?.litrynPreviewLifecycle?.retire();
    target.remove();
}

/** Ends the installation under way, and lets go of what either frame has staged and not shown. */
export function cancelInstallation(p: Publication) {
    const { state } = p;
    state.installation?.abort();
    for (const frame of [state.frame, state.nextFrame])
        frame?.contentWindow?.litrynPreviewInstallation?.cancel();
    state.installation = null;
    state.installationUrl = '';
    installationEnded(p);
}

/** The document an artifact's URL names (`/<token>/artifact/<document>/…`). */
const documentOf = (url: string) => new URL(url, location.href).pathname.split('/')[3];

/** Whether the frame shows `document`, by the URL of what it shows. */
const showsDocument = ({ state }: Publication, document: string) =>
    !!state.installedUrl && documentOf(state.installedUrl) === document;

/** Whether the page at `url` is another document's than the one shown: it opens at its top. */
export const opensAnother = (p: Publication, url: string) => !showsDocument(p, documentOf(url));

/** Where the page at `url` opens in a new frame: scrolled as the shown one is, or at its top when
 * it is another document's. */
export function openingScroll(p: Publication, url: string): [number, number] {
    const win = p.state.frame.contentWindow;
    return win && !opensAnother(p, url) ? [win.scrollX, win.scrollY] : [0, 0];
}

/** The pages the view holds, its first and its last plus one: a document not shown yet, a tab's
 * first too, opens at its first. */
function viewport(p: Publication): readonly [number, number] {
    const current = p.deps.session.current();
    const shown =
        current && showsDocument(p, current.document)
            ? p.state.frame.contentWindow?.litrynViewport?.()
            : undefined;
    return shown?.[1] ? shown : [0, 1];
}

/** Where the page looks, as every request states it (EDITOR_APP "Protocol"). */
export const looks = (p: Publication): Looks => ({
    viewport: viewport(p),
    list: p.state.listed,
    ends: p.state.frame.contentWindow?.litrynPreview?.selectionPages?.() ?? [0, 0],
});

/** Whether the shown publication left a page pending that the person is about to see: one within
 * half the pages the engine keeps on either side of the view (PUBLISHING "Pending pages"), so
 * that a scroll does not ask at every page it passes, or one the Pages list shows. */
export const pendingNear = ({ state }: Publication) =>
    !!state.frame.contentWindow?.litrynPreview?.pendingNear?.(
        LIMIT.near_pages / 2,
        ...state.listed,
    );

/** Whether a publication is on its way to a frame, the shown one or the next. */
export const installing = ({ state }: Publication) => !!state.installation;

/** An installation ended (shown, stale, cancelled or failed): what waits for it goes on once none
 * is in progress. */
export function installationEnded(p: Publication) {
    if (!installing(p)) p.state.installedWaiters.splice(0).forEach((resolve) => resolve());
}

/** Whether the keyboard is on the page shown in `frame`: in it, or nowhere while what is typed on
 * the page goes on (a frame being replaced). Letters still landing after the person went elsewhere
 * (Source, a field) leave the keyboard there. The one rule for where an adopted publication keeps
 * the keyboard and whether a command was pressed on the page. */
export function keyboardOnFrame(frame: unknown, continuation: { readonly active: boolean }) {
    const active = document.activeElement;
    return active === frame || (continuation.active && (!active || active === document.body));
}

/** Whether the keyboard is on the page, where an adopted publication keeps it. */
export const documentFocused = ({ state, deps }: Publication) =>
    keyboardOnFrame(state.frame, deps.continuation);

/** The timing of a publication just shown, from its reader's own marks. */
export function frameTiming(
    win: Window,
    association: { document: string; revision: string; publication: string },
    started: number,
): NonNullable<StageTiming['frame']> {
    return {
        ...association,
        readinessMs: performance.now() - started,
        planReuse: reuseStatistics(win.litrynPreview),
        readerMarks: win.performance
            .getEntriesByType('mark')
            .filter((mark) => mark.name.startsWith('litryn-'))
            .slice(0, 32)
            .map((mark) => ({ name: mark.name, ms: mark.startTime })),
    };
}
