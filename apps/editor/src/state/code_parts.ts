// The app's code parts loaded when first wanted (esbuild's chunks, apps/editor/build.mjs). A part
// whose fetch fails (a dropped connection, a host briefly refusing) is fetched again after a short
// wait, then once more at a fresh address: a browser that remembers a failed module for the page
// fetches that one anew. A part that still cannot load has most likely gone with a deploy: the page
// says once that it was updated, offering Save and Reload (ui/release_gone.ts), and the caller's
// own refusal stands. What is made of a part and held for later wishes is let go when the part
// could not load, so the next wish loads it again (`heldPart`).

/** The waits before the second and the third try, in milliseconds. */
const WAITS = [300, 1000];

// A module that could not be fetched, as each browser words it; a module that threw while it ran
// is not fetched again.
const unfetched = (failure: unknown) =>
    failure instanceof TypeError &&
    /dynamically imported module|module script failed/i.test(failure.message);

// The module the failure names, at a fresh address of this page's own origin.
function freshAddress(failure: TypeError): string | null {
    const named = /(https?:\/\/\S+)$/.exec(failure.message)?.[1];
    if (!named) return null;
    const url = new URL(named);
    if (url.origin !== globalThis.location?.origin) return null;
    url.search = '?again';
    return url.href;
}

/** Loads a part by its `import()`, fetching it again when its fetch fails. */
export async function loadPart<T>(load: () => Promise<T>): Promise<T> {
    for (let attempt = 0; ; attempt++) {
        try {
            return await load();
        } catch (error) {
            if (!unfetched(error)) throw error;
            if (attempt === WAITS.length) {
                partUnavailable();
                throw error;
            }
            await new Promise((resolve) => setTimeout(resolve, WAITS[attempt]));
            const fresh = attempt === WAITS.length - 1 && freshAddress(error as TypeError);
            if (fresh) load = () => import(fresh) as Promise<T>;
        }
    }
}

/** What `make` makes of a part at the first wish, held for every wish after it: one promise while
 * it is made and once it is, let go when it failed (the part could not load, `loadPart` having
 * fetched it again and said so), so that the next wish makes it again. */
export function heldPart<T>(make: () => Promise<T>): () => Promise<T> {
    let held: Promise<T> | null = null;
    return () =>
        (held ??= make().catch((error: unknown) => {
            held = null;
            throw error;
        }));
}

// The message the start (browser/start.mjs) and the service worker give for a release gone from
// its host: Save, then Reload to the new release.
function partUnavailable() {
    const page = globalThis.window as (Window & { litrynReleaseGone?: boolean }) | undefined;
    if (!page) return;
    page.litrynReleaseGone = true;
    page.dispatchEvent(new Event('litryn-release-gone'));
}
