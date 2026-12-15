// A publication loaded into a new frame (the first publication, or one the frame cannot install
// in place): the candidate loads hidden beside the shown frame and replaces it only when it is
// still the session's current publication, so retired paint stays visible until its
// replacement has geometry and the viewport's scale.
import { fault, say } from '../messages/say';
import { prepareInstallation } from './publication_install';
import {
    discardFrame,
    documentFocused,
    frameTiming,
    installationEnded,
    markEditable,
    type Publication,
} from './publication_state';
import { revealShell } from './shell_reveal';

export function prepareFrame(p: Publication, url: string) {
    const { state } = p;
    if (
        state.frame.contentWindow?.litrynPreviewInstallation?.version === 1 &&
        window.litrynFullPublication !== true
    ) {
        prepareInstallation(p, url);
        return;
    }
    const started = performance.now();
    if (state.preparedFrame) discardFrame(state.preparedFrame);
    const candidate = state.frame.cloneNode(false) as HTMLIFrameElement;
    candidate.removeAttribute('id');
    candidate.title = 'Document pages';
    candidate.style.cssText = 'position:absolute;visibility:hidden;pointer-events:none;border:0';
    candidate.style.width = `${state.frame.clientWidth}px`;
    candidate.style.height = `${state.frame.clientHeight}px`;
    state.preparedFrame = candidate;
    candidate.addEventListener('load', () => void loaded(p, candidate, url, started));
    candidate.src = url;
    state.frame.parentElement!.append(candidate);
}

/** Whether the loaded candidate's reader is the one this app installs. */
async function readerReady(p: Publication, candidate: HTMLIFrameElement, win: Window) {
    try {
        await win.litrynPreviewReady;
        if (
            win.litrynPreviewInstallation?.version !== 1 ||
            win.litrynPreviewInstallation?.visualMetadata !== 1 ||
            win.litrynPreviewInstallation?.sections !== 1 ||
            typeof win.litrynPreview?.planReuse !== 'function'
        )
            throw Error('The page reader is not the one this editor installs');
        return true;
    } catch (error) {
        // Discarding an obsolete candidate may abort its module fetch. A failure of the
        // current candidate is visible and never enables its interaction.
        if (candidate === p.state.preparedFrame) {
            discardFrame(candidate);
            p.state.preparedFrame = null;
            installationEnded(p);
            fault(error);
            p.deps.message(say('editor.pages-unloaded'));
            revealShell();
            p.deps.status();
        }
        return false;
    }
}

/** Whether the candidate still shows the session's current publication. */
function stillCurrent(p: Publication, candidate: HTMLIFrameElement, win: Window) {
    const current = p.deps.session.current();
    return (
        !!current &&
        !p.deps.session.hasPending() &&
        current.preview === 'current' &&
        !!current.artifact &&
        candidate.src === new URL(current.artifact.url, location.href).href &&
        win.litrynPreview?.identity.revision === current.revision &&
        win.litrynPreview?.identity.publication === current.artifact.publication
    );
}

async function loaded(p: Publication, candidate: HTMLIFrameElement, url: string, started: number) {
    const { state, deps } = p;
    const win = candidate.contentWindow;
    if (!win || !(await readerReady(p, candidate, win))) return;
    if (candidate !== state.preparedFrame) return;
    if (!stillCurrent(p, candidate, win)) {
        discardFrame(candidate);
        state.preparedFrame = null;
        installationEnded(p);
        deps.status();
        return;
    }
    deps.applyZoom(candidate);
    const focused = documentFocused(p);
    replaceFrame(p, candidate, win, url, focused);
    markEditable();
    const current = deps.session.current()!;
    deps.stageTiming.frame = frameTiming(
        p,
        win,
        {
            document: current.document,
            revision: current.revision,
            publication: current.artifact!.publication,
        },
        started,
    );
    deps.applyZoom(state.frame, focused);
    deps.status();
    queueMicrotask(() => void deps.refreshFormats());
    await deps.continueVisual();
}

/** The candidate becomes the shown frame at the old one's scroll position. */
function replaceFrame(
    p: Publication,
    candidate: HTMLIFrameElement,
    win: Window,
    url: string,
    focused: boolean,
) {
    const { state, deps } = p;
    const scroll = state.frame.contentWindow;
    const x = scroll?.scrollX || 0,
        y = scroll?.scrollY || 0;
    const view = scroll?.litrynView?.state();
    state.adoptingFrame = true;
    try {
        state.frameResize.unobserve(state.frame);
        discardFrame(state.frame);
        state.frame = candidate;
        state.preparedFrame = null;
        installationEnded(p);
        state.installedUrl = url;
        state.installedBase = null;
        candidate.id = 'native-frame';
        candidate.title = 'Document pages';
        candidate.removeAttribute('style');
        state.frameResize.observe(candidate);
        win.scrollTo(x, y);
        if (view) win.litrynView?.follow(view);
        // The view stands where it stood: the editor put it there, not the person.
        win.litrynView?.placed();
        // The replaced frame took its input field with it: the new page's takes the keyboard in
        // this same task, typing meanwhile going on to the continuation through it.
        win.litrynPreview?.adopted(win.litrynPreview.publication, focused, true);
        p.deps.loadCaret.place(win);
    } finally {
        state.adoptingFrame = false;
    }
}
