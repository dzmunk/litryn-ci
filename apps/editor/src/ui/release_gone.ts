// The release this page runs is gone from its host (EDITOR_APP "Serving the browser app"): a file
// of it answered 404 or 410, so a pack, face or the rest of the release cannot be fetched. The page
// keeps its document and its release; what needed the file degrades with its usual problem, and one
// message from the catalogue offers Save and Reload. Nothing reloads by itself: Reload is the
// person's, and leaving with unsaved work still asks first.
import { button } from './kit/button';
import { notice } from './kit/notice';

interface ReleaseGoneDeps {
    /** The catalogue's message (4068). */
    text: string;
    /** File › Save. */
    save(): void;
    /** Keeps the document in local recovery, when it is on, before the page reloads. */
    checkpoint(): void;
    /** Where the message stands. */
    mount(bar: HTMLElement): void;
}

export function watchReleaseGone(deps: ReleaseGoneDeps) {
    let bar: HTMLElement | null = null;
    const show = () => {
        if (bar) return;
        bar = notice({
            test: 'release.gone',
            tone: 'warning',
            text: `${deps.text}.`,
            actions: [
                button({ label: 'Save', test: 'release.save', onClick: () => deps.save() }),
                button({
                    label: 'Reload',
                    test: 'release.reload',
                    onClick: () => {
                        deps.checkpoint();
                        location.reload();
                    },
                }),
            ],
        });
        deps.mount(bar);
    };
    // A root composed without a page (the assembly test) has no window to hear it. The start
    // (browser/start.mjs) may have found the release gone before the app listened.
    globalThis.window?.addEventListener('litryn-release-gone', show);
    if ((globalThis.window as { litrynReleaseGone?: boolean } | undefined)?.litrynReleaseGone)
        show();
}
