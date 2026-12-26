// A publication installed in a frame, the shown one or the next (core/publication_frame.ts), which
// then takes its place: one serial owner transfers it (as sections against the installed base where
// it can), stages it in the frame's reader and commits it only while it is still the session's
// current publication, so retired paint stays visible until its replacement has geometry.
import {
    loadPublication,
    type PublicationIdentity,
    type PublicationSections,
    type PublicationTransfer,
    type SectionBytes,
    type SectionUnits,
} from '../publication';
import { ConnectionLost, fault, say } from '../messages/say';
import { observeInstallation, type InstallationObservation } from '../publication_observation';
import { nextFrame, shellOf, showNext } from './publication_frame';
import {
    cancelInstallation,
    documentFocused,
    installationEnded,
    frameTiming,
    markEditable,
    opensAnother,
    type Publication,
} from './publication_state';
import { revealShell } from './shell_reveal';

type Staged = NonNullable<
    Awaited<ReturnType<NonNullable<Window['litrynPreviewInstallation']>['stage']>>
>;

/** One installation: its authority, its publication, its frame and its test observation. */
interface Attempt {
    readonly controller: AbortController;
    readonly url: string;
    readonly frame: HTMLIFrameElement;
    readonly association: PublicationIdentity & { generation: string };
    readonly sectioned: boolean;
    readonly started: number;
    readonly observation: InstallationObservation | undefined;
    transfer?: PublicationTransfer;
}

/** Shows the publication at `url`: in place when the shown frame has an installer, else in the
 * next frame. */
export function prepareFrame(p: Publication, url: string) {
    const { state, deps } = p;
    cancelInstallation(p);
    const current = deps.session.current();
    const expected = current?.artifact;
    if (!current || !expected) return;
    const inPlace =
        state.frame.contentWindow?.litrynPreviewInstallation?.version === 1 &&
        window.litrynFullPublication !== true;
    const controller = new AbortController();
    state.installation = controller;
    state.installationUrl = url;
    const association = {
        document: current.document,
        revision: current.revision,
        publication: expected.publication,
        generation: expected.generation,
    };
    const started = performance.now();
    const attempt: Attempt = {
        controller,
        url,
        frame: inPlace ? state.frame : nextFrame(p),
        association,
        sectioned: expected.sections === true,
        started,
        observation: observeInstallation(association, started),
    };
    state.installationTask = state.installationTask.catch(() => {}).then(() => install(p, attempt));
}

async function install(p: Publication, attempt: Attempt) {
    const { controller, observation } = attempt;
    if (controller.signal.aborted) {
        if (observation) {
            observation.outcome = 'cancelled';
            observation.finished = performance.now();
        }
        return;
    }
    if (observation) observation.entered = performance.now();
    let staged: Staged | null = null;
    try {
        staged = await transferAndStage(p, attempt, (next) => (staged = next));
        if (!staged) return;
        await shown(p, attempt, staged);
    } catch (error) {
        failed(p, attempt, error);
        staged?.cancel();
    } finally {
        if (observation) observation.finished = performance.now();
        if (p.state.installation === controller) {
            p.state.installation = null;
            p.state.installationUrl = '';
            p.deps.status();
        }
        installationEnded(p);
    }
}

/** Transfers and stages the publication; null when it is no longer current to show. */
async function transferAndStage(p: Publication, attempt: Attempt, stagedNow: (s: Staged) => void) {
    const { state, deps } = p;
    const { controller, url, frame, association, observation } = attempt;
    const { signal } = controller;
    deps.stageTiming.publication = { ...association, phase: 'transfer' };
    const html = await admitTransfer(p, transferred(p, attempt), signal, observation);
    if (observation) observation.transferred = performance.now();
    deps.stageTiming.publication = { ...association, phase: 'staging' };
    // The next frame loads its shell beside the transfer.
    const installer =
        frame === state.frame
            ? frame.contentWindow?.litrynPreviewInstallation
            : await shellOf(frame, signal);
    if (!installer) throw Error('The page installer disappeared');
    const staged = await installer.stage(html, url, association);
    if (staged) stagedNow(staged);
    if (observation) observation.staged = performance.now();
    if (!staged && !controller.signal.aborted && state.installation === controller)
        throw Error('Staging was cancelled without a replacement');
    if (!staged || !stillCurrent(p, attempt)) {
        staged?.cancel();
        if (observation) observation.outcome = controller.signal.aborted ? 'cancelled' : 'stale';
        return null;
    }
    commit(p, attempt, staged, html);
    return staged;
}

/** `fetch`, its failure to get any answer a lost connection rather than the editor's fault. */
async function reach(...args: Parameters<typeof fetch>) {
    try {
        return await fetch(...args);
    } catch (error) {
        if (args[1]?.signal?.aborted) throw error;
        throw new ConnectionLost(error);
    }
}

/** The publication's bytes: its sections against the installed base, or its page; the update a
 * typed command's exchange carried for it when there is one. */
function transferred(p: Publication, attempt: Attempt) {
    const { state } = p;
    const { url, association, sectioned, controller } = attempt;
    const carried = state.carried;
    state.carried = null;
    return loadPublication(
        sectioned ? url.replace(/index\.html$/, 'update.bin') : url,
        association,
        controller.signal,
        reach,
        (work) => {
            attempt.transfer = work;
        },
        sectioned,
        state.installedBase?.document === association.document ? state.installedBase : undefined,
        (complete) => offerBase(p, complete, association),
        carried &&
            carried.document === association.document &&
            carried.publication === association.publication &&
            carried.generation === association.generation
            ? carried.update
            : undefined,
    );
}

function stillCurrent(p: Publication, { controller, association, url }: Attempt) {
    const current = p.deps.session.current();
    return (
        !controller.signal.aborted &&
        p.state.installation === controller &&
        !!current &&
        current.document === association.document &&
        current.revision === association.revision &&
        current.artifact?.publication === association.publication &&
        new URL(current.artifact.url, location.href).href === url &&
        current.preview === 'current' &&
        !p.deps.session.hasPending()
    );
}

/** Commits the staged publication, in place or with its frame taking the shown one's place. The
 * shown document's pages, replaced in place, keep the view where it stands, which nothing reads or
 * sets after they are written; another document's open at their top. */
function commit(
    p: Publication,
    { url, frame, association, observation }: Attempt,
    staged: Staged,
    html: string | PublicationSections,
) {
    const { state, deps } = p;
    const win = frame.contentWindow!,
        opening = opensAnother(p, url),
        focused = documentFocused(p),
        inPlace = frame === state.frame;
    const paint = () => {
        if (observation) observation.commitStarted = performance.now();
        staged.commit();
        if (observation) observation.committed = performance.now();
    };
    state.adoptingFrame = true;
    try {
        if (inPlace) paint();
        else showNext(p, url, paint);
        state.installedUrl = url;
        state.installedBase =
            typeof html === 'string'
                ? null
                : {
                      document: association.document,
                      publication: association.publication,
                      sections: html.sections,
                      units: html.units,
                  };
        state.installation = null;
        state.installationUrl = '';
        installationEnded(p);
        if (inPlace) {
            deps.applyZoom();
            if (opening) win.scrollTo(0, 0);
        }
        // A frame replaced took its input field with it: the new page's takes the keyboard in this
        // same task, typing meanwhile going on to the continuation through it. With no caret the
        // new frame takes it itself, for the handle of the object that had it, drawn on its page
        // anew (ui/canvas/keyboard_note.ts).
        const typing = inPlace && deps.continuation.active && deps.continuation.pending;
        win.litrynPreview?.adopted(
            win.litrynPreview.publication,
            focused && !typing,
            true,
            focused,
        );
        p.deps.loadCaret.place(win);
        if (!inPlace && focused && document.activeElement !== frame)
            frame.focus({ preventScroll: true });
        markEditable();
    } finally {
        state.adoptingFrame = false;
    }
}

/** After the commit: its timing is recorded and typing continues. */
async function shown(p: Publication, attempt: Attempt, staged: Staged) {
    const { state, deps } = p;
    const { association, observation } = attempt;
    const win = state.frame.contentWindow!;
    if (observation) {
        observation.adopted = performance.now();
        observation.outcome = 'current';
    }
    deps.stageTiming.publication = { ...association, phase: 'current' };
    deps.stageTiming.frame = {
        ...frameTiming(p, win, association, attempt.started),
        transfer: attempt.transfer,
        paint: staged.stats,
    };
    deps.status();
    queueMicrotask(() => void deps.refreshFormats());
    await deps.continueVisual();
    if (observation) observation.selectionFinished = performance.now();
}

function failed(p: Publication, { controller, association, observation }: Attempt, error: unknown) {
    if (observation) observation.outcome = controller.signal.aborted ? 'cancelled' : 'failed';
    if (controller.signal.aborted || p.state.installation !== controller) return;
    p.deps.stageTiming.publication = {
        ...association,
        phase: 'failed',
        // A diagnostic (Problems › Developer diagnostics), never a message.
        error: `${error}`.slice(0, 512),
    };
    fault(error);
    p.deps.message(say('editor.pages-unloaded'));
    revealShell();
}

// Superseding retires authority at once but never aborts the finite transfer: aborting a
// service-worker fetch produces browser interception errors. The first obsolete transfer is
// detached so the newest installation need not wait for it; a further one keeps the owner
// until it settles, bounding transfers to two. A detached transfer is never staged or
// adopted; its result is discarded.
function admitTransfer<T>(
    { state, deps }: Publication,
    transfer: Promise<T>,
    signal: AbortSignal,
    observation?: InstallationObservation,
): Promise<T> {
    return new Promise<T>((resolve, reject) => {
        const detach = () => {
            if (state.draining) return;
            const settled = transfer.then(
                () => {},
                () => {},
            );
            state.draining = settled.finally(() => {
                if (observation) observation.drained = performance.now();
                state.draining = null;
                deps.status();
            });
            reject(signal.reason);
        };
        signal.addEventListener('abort', detach, { once: true });
        transfer.then(resolve, reject).finally(() => signal.removeEventListener('abort', detach));
        if (signal.aborted) detach();
    });
}

function offerBase(
    { state }: Publication,
    complete: { sections: SectionBytes; units: SectionUnits },
    association: { document: string; publication: string },
) {
    if (
        state.installedBase?.document === association.document &&
        BigInt(state.installedBase.publication) >= BigInt(association.publication)
    )
        return;
    state.installedBase = {
        document: association.document,
        publication: association.publication,
        sections: complete.sections,
        units: complete.units,
    };
}
