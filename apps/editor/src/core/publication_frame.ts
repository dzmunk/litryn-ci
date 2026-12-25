// A publication shown in a new frame (the first publication, or one the frame cannot install in
// place): the candidate loads the frame's shell hidden beside the shown frame, its installer
// paints the publication there as it paints one in place (one way to paint a page, one
// transfer), and it replaces the shown frame only when it is still the session's current
// publication, so retired paint stays visible until its replacement has geometry and the
// viewport's scale.
import { fault, say } from '../messages/say';
import { paintFrame, prepareInstallation } from './publication_install';
import {
    discardFrame,
    documentFocused,
    frameTiming,
    installationEnded,
    markEditable,
    openingScroll,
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
    // The publication it is for: its shell's address is any publication's.
    candidate.dataset.publication = url;
    candidate.src = url.replace(/index\.html$/, 'shell.html');
    state.frame.parentElement!.append(candidate);
}

/** Whether the publication is painted in the loaded candidate by its installer, the one this app
 * installs; its base for the next update (null for a page read whole) when it is. */
async function painted(p: Publication, candidate: HTMLIFrameElement, win: Window, url: string) {
    try {
        await win.litrynPreviewReady;
        const installer = win.litrynPreviewInstallation;
        if (installer?.version !== 1 || installer.visualMetadata !== 1 || installer.sections !== 1)
            throw Error('The page reader is not the one this editor installs');
        const base = await paintFrame(p, win, url);
        if (base === undefined) return undefined;
        if (typeof win.litrynPreview?.planReuse !== 'function')
            throw Error('The page reader is not the one this editor installs');
        return base;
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
        return undefined;
    }
}

/** Whether the candidate is still for the session's current publication, and once it is painted
 * (`shown`) shows it. */
function stillCurrent(p: Publication, url: string, win: Window, shown = true) {
    const current = p.deps.session.current();
    return (
        !!current &&
        !p.deps.session.hasPending() &&
        current.preview === 'current' &&
        !!current.artifact &&
        url === new URL(current.artifact.url, location.href).href &&
        (!shown ||
            (win.litrynPreview?.identity.revision === current.revision &&
                win.litrynPreview?.identity.publication === current.artifact.publication))
    );
}

async function loaded(p: Publication, candidate: HTMLIFrameElement, url: string, started: number) {
    const { state, deps } = p;
    const win = candidate.contentWindow;
    if (!win || candidate !== state.preparedFrame) return;
    const base = stillCurrent(p, url, win, false)
        ? await painted(p, candidate, win, url)
        : undefined;
    if (candidate !== state.preparedFrame) return;
    if (base === undefined || !stillCurrent(p, url, win)) {
        discardFrame(candidate);
        state.preparedFrame = null;
        installationEnded(p);
        deps.status();
        return;
    }
    deps.applyZoom(candidate);
    const focused = documentFocused(p);
    replaceFrame(p, candidate, win, url, focused);
    state.installedBase = base;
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
    deps.status();
    queueMicrotask(() => void deps.refreshFormats());
    await deps.continueVisual();
}

/** The candidate becomes the shown frame (`openingScroll`). */
function replaceFrame(
    p: Publication,
    candidate: HTMLIFrameElement,
    win: Window,
    url: string,
    focused: boolean,
) {
    const { state, deps } = p;
    const [x, y] = openingScroll(p, url);
    const view = state.frame.contentWindow?.litrynView?.state();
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
        // The replaced frame took its input field with it: the new page's takes the keyboard in
        // this same task, typing meanwhile going on to the continuation through it. With no caret
        // the new frame takes it itself, for the handle of the object that had it, drawn on its
        // page anew (ui/canvas/keyboard_note.ts).
        win.litrynPreview?.adopted(win.litrynPreview.publication, focused, true);
        p.deps.loadCaret.place(win);
        if (focused && document.activeElement !== candidate)
            candidate.focus({ preventScroll: true });
    } finally {
        state.adoptingFrame = false;
    }
}
