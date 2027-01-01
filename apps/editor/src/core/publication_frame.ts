// The frames publications are shown in. A frame loads the shell, the scripts and styles of a
// publication's page with no page in it, the same for every publication; its installer then paints
// each publication there (core/publication_install.ts). Beside the shown frame stands, hidden, the
// next one, for the first publication and for one the shown frame cannot take. It belongs to no
// publication: one superseded or withdrawn before it is painted leaves the frame, loading or
// loaded, to the one after it.
import { discardFrame, openingScroll, type Publication } from './publication_state';

type Installer = NonNullable<Window['litrynPreviewInstallation']>;

declare global {
    interface Window {
        /** Settles once this page's frames are answered: set where a service worker answers them
         * (browser/start.mjs), which on a first visit controls the page only after it starts. */
        litrynFramesAnswered?: Promise<void>;
    }
}

const shells = new WeakMap<HTMLIFrameElement, Promise<Installer>>();

/** The installer of the shell `frame` loads, the one this app installs with. */
async function loaded(frame: HTMLIFrameElement): Promise<Installer> {
    await new Promise((resolve) => frame.addEventListener('load', resolve, { once: true }));
    const win = frame.contentWindow;
    await win?.litrynPreviewReady;
    const installer = win?.litrynPreviewInstallation;
    if (installer?.version !== 1 || installer.visualMetadata !== 1 || installer.sections !== 1)
        throw Error('The page reader is not the one this editor installs');
    return installer;
}

/** The next frame's installer once its shell has loaded, unless `signal` ends the wait. */
export const shellOf = (frame: HTMLIFrameElement, signal: AbortSignal) =>
    new Promise<Installer>((resolve, reject) => {
        const ended = () => reject(signal.reason);
        if (signal.aborted) ended();
        signal.addEventListener('abort', ended, { once: true });
        shells.get(frame)!.then(resolve, reject);
    });

/** The next frame, made when there is none. One whose shell cannot load is let go, so the
 * publication after has another. */
export function nextFrame({ state }: Publication): HTMLIFrameElement {
    if (state.nextFrame) return state.nextFrame;
    const frame = state.frame.cloneNode(false) as HTMLIFrameElement;
    frame.removeAttribute('id');
    frame.style.cssText = 'position:absolute;visibility:hidden;pointer-events:none;border:0';
    const shell = loaded(frame);
    shells.set(frame, shell);
    shell.catch(() => {
        frame.remove();
        if (state.nextFrame === frame) state.nextFrame = null;
    });
    // The shell answers at every artifact's address; no document has this one.
    frame.src = new URL('artifact/0/0/shell.html', location.href).href;
    state.frame.parentElement!.append(frame);
    return (state.nextFrame = frame);
}

/** The next frame, `paint` putting the publication at `url` in it, takes the shown one's place:
 * laid out and scaled as that one is before it shows, with the room the editor keeps at its edges
 * (ui/canvas/rulers.ts), then scrolled and viewed as that one was (`openingScroll`). */
export function showNext(p: Publication, url: string, paint: () => void) {
    const { state, deps } = p;
    const shown = state.frame,
        frame = state.nextFrame!,
        win = frame.contentWindow!;
    frame.style.width = `${shown.clientWidth}px`;
    frame.style.height = `${shown.clientHeight}px`;
    const room = shown.contentDocument?.documentElement.style.cssText;
    if (room) win.document.documentElement.style.cssText = room;
    paint();
    deps.applyZoom(frame);
    const [x, y] = openingScroll(p, url);
    const view = shown.contentWindow?.litrynView?.state();
    state.frameResize.unobserve(shown);
    discardFrame(shown);
    state.frame = frame;
    state.nextFrame = null;
    frame.id = 'native-frame';
    frame.removeAttribute('style');
    state.frameResize.observe(frame);
    win.scrollTo(x, y);
    if (view) win.litrynView?.follow(view);
}
