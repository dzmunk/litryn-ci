import { contentNamed, hashedName } from './hashed_name.mjs';
import { engineRoute } from './routes.mjs';
import { engineResponse } from './engine_response.mjs';

// What the start says: in the page's start mark (index.html) until the app shows its shell, calm
// while it waits, an alert when the start cannot complete; then in the app's message line. Returns
// what it said before, to say again.
function say(text, alert = false) {
    const starting = document.documentElement.hasAttribute('data-starting');
    const place =
        (!starting && document.querySelector('#notice')) || document.querySelector('#start');
    const line = place.id === 'start' ? place.querySelector('span') : place;
    const before = [
        place.hidden || !line.textContent ? null : line.textContent,
        place.getAttribute('role') === 'alert',
    ];
    if (place.id !== 'start') place.hidden = text === null;
    place.setAttribute('role', alert ? 'alert' : 'status');
    line.textContent = text ?? (place.id === 'start' ? 'Starting Litryn…' : '');
    return before;
}

// A start that cannot complete says why where the page shows: in the start mark, with Reload, or in
// the app's message line once its shell shows.
function failed(text) {
    const root = document.documentElement;
    if (root.hasAttribute('data-starting')) {
        root.dataset.starting = 'failed';
        const reload = document.querySelector('#start button');
        reload.hidden = false;
        reload.onclick = () => location.reload();
    }
    say(text, true);
}

// The app's code by its release's name. A fetch that fails (a dropped connection, a host briefly
// refusing) is tried again after a short wait, then once more at a fresh address, which a browser
// that remembers a failed module for the page fetches anew (src/state/code_parts.ts does the same
// for the app's parts); a release whose code still cannot load asks for a reload.
class CodeUnavailable extends Error {}
async function loadApp(url) {
    const tries = [
        [0, url],
        [300, url],
        [1000, `${url}?again`],
    ];
    for (const [wait, address] of tries) {
        await new Promise((resolve) => setTimeout(resolve, wait));
        try {
            return await import(address);
        } catch (error) {
            if (!(error instanceof TypeError)) throw error;
        }
    }
    throw new CodeUnavailable('Litryn could not load: reload to update');
}

// A newer release than the one this page's service worker holds: the page takes it, never starting
// the held one, when it is the only page open; with other pages open it keeps the held release, as
// they do. Resolves when this page is to start the release its worker holds (no newer one, other
// pages open, offline, or the newer one failed to install); taking over, it reloads instead.
async function takeNewer(registration) {
    // The host's release, checked now: offline or unreachable, the held release starts.
    await registration.update().catch(() => {});
    const newer = registration.installing ?? registration.waiting;
    if (!newer) return;
    // Taking over, the newer release controls the page, which starts again from it.
    const restart = () => location.reload();
    navigator.serviceWorker.addEventListener('controllerchange', restart);
    const taking = await new Promise((resolve) => {
        const answer = (event) => {
            if (event.data?.kind !== 'litryn-take-over') return;
            navigator.serviceWorker.removeEventListener('message', answer);
            resolve(event.data.taking === true);
        };
        navigator.serviceWorker.addEventListener('message', answer);
        // A worker that stops before it answers (its install failed) leaves the held release.
        newer.addEventListener('statechange', () => newer.state === 'redundant' && resolve(false));
        navigator.serviceWorker.startMessages();
        newer.postMessage({ kind: 'litryn-take-over' });
    });
    if (taking) {
        // Said over whatever the held release's start said meanwhile, which stands again if the
        // newer release fails to install.
        const before = say('Updating Litryn…');
        await new Promise((resolve) => {
            newer.addEventListener('statechange', () => newer.state === 'redundant' && resolve());
        });
        say(...before);
    }
    navigator.serviceWorker.removeEventListener('controllerchange', restart);
}

// Whether the host serves another release than the manifest `held` says: its manifest, fetched
// past the service worker (service.mjs). Offline or unreachable, the held release starts.
async function hostDiffers(base, held) {
    try {
        const response = await fetch(new URL('manifest.json', base), { cache: 'no-store' });
        return response.ok && (await response.text()) !== held;
    } catch {
        return false;
    }
}

async function start() {
    // One local engine per page. No document or edit request is sent to the server.
    if (!isSecureContext || !navigator.serviceWorker)
        throw Error('Local editing requires HTTPS or localhost');
    // A copied URL/reloaded tab must never attach to another tab's source owner.
    // Consume a navigation-only marker after a real navigation (Client.url must match).
    const serializationProfile = location.hash === '#serialization-profile=1';
    const path = /^\/([a-f0-9-]{36})\/$/.exec(location.pathname);
    const next = sessionStorage.getItem('litryn-local-navigation');
    sessionStorage.removeItem('litryn-local-navigation');
    if (!path || next !== path[1]) {
        const token = crypto.randomUUID();
        sessionStorage.setItem('litryn-local-navigation', token);
        location.replace(`/${token}/${serializationProfile ? '#serialization-profile=1' : ''}`);
        await new Promise(() => {});
    }
    // This page stays: its shell lays out, unseen behind the start mark until the app shows it
    // (build.mjs holds it until here). No form submits it, before the app runs as after (createUi
    // in src/ui.ts).
    document.addEventListener('submit', (event) => event.preventDefault(), true);
    document.documentElement.dataset.starting = '';
    const token = path[1];
    const base = new URL('./', location.href);
    // A page of a held release asks the host for a newer one first; the engine starts beside the
    // question, and the app (the person's first sight of the release) after its answer. A page its
    // worker serves compares the host's manifest with the worker's, which names every file and
    // the worker itself, and asks the worker's registration only when they differ: the
    // registration's own check waits a second or more in the browser. A page the worker does not
    // control (a reload that bypassed it) holds the host's manifest, so it asks the registration.
    const held = await navigator.serviceWorker.getRegistration('/');
    const own = fetch(new URL('manifest.json', base)).then((response) => response.text());
    const current = !held
        ? Promise.resolve()
        : navigator.serviceWorker.controller
          ? own
                .then((text) => hostDiffers(base, text))
                .then((differs) => differs && takeNewer(held))
          : takeNewer(held);
    const manifest = JSON.parse(await own);
    if (manifest.execution !== 'browser-lua51-v1')
        throw Error('Incompatible browser engine assets');
    // The page and its manifest are one release's: every content-named file the page names is one
    // the manifest lists. A page fetched from the host just as a deploy replaced the manifest is
    // fetched again, once; a host that keeps serving two releases' files is named as the cause.
    const listed = new Set(
        Object.entries(manifest.files).map(([name, sha]) => '/' + hashedName(name, sha)),
    );
    const mixed = [...document.querySelectorAll('script[src], link[href]')]
        .map((element) => new URL(element.src || element.href, location.href))
        .filter((url) => url.origin === location.origin)
        .map((url) => url.pathname)
        .filter(
            (name) =>
                (/\.[0-9a-f]{16}(\.[^./]+)?$/.test(name) || contentNamed(name.slice(1))) &&
                !listed.has(name),
        );
    if (mixed.length) {
        if (!sessionStorage.getItem('litryn-mixed-release')) {
            sessionStorage.setItem('litryn-mixed-release', '1');
            location.reload();
            await new Promise(() => {});
        }
        throw Error(`the host serves files of two releases (${mixed[0].slice(1)})`);
    }
    sessionStorage.removeItem('litryn-mixed-release');
    // The engine starts at once, beside the service worker's install (on a first visit its
    // requests then go to the network, for the same content-named files the release's cache
    // holds); the page's requests wait for both.
    const controlled = (async () => {
        const registration = await navigator.serviceWorker.register('/browser-service.js', {
            scope: '/',
            type: 'module',
            updateViaCache: 'none',
        });
        await navigator.serviceWorker.ready;
        if (navigator.serviceWorker.controller) return;
        const claimed = new Promise((resolve) =>
            navigator.serviceWorker.addEventListener('controllerchange', resolve, { once: true }),
        );
        // A page its release's worker does not control (a reload that bypassed it, or one that
        // began before the worker was active) asks to be controlled: the active worker claims it.
        registration.active?.postMessage({ kind: 'litryn-claim' });
        await claimed;
    })();
    controlled.catch(() => {}); // awaited below, with the engine's start
    // The release this page runs is gone from its host, as the engine or the service worker
    // found: the app says so once (EDITOR_APP "Serving the browser app"), and the registration
    // looks for the new release, which this page never mixes with its own. Said before the app
    // listens, it is kept for the app (release_gone.ts).
    let goneSaid = false;
    const releaseGone = () => {
        if (goneSaid) return;
        goneSaid = true;
        navigator.serviceWorker
            .getRegistration('/')
            .then((registration) => registration?.update())
            .catch(() => {});
        window.litrynReleaseGone = true;
        window.dispatchEvent(new Event('litryn-release-gone'));
    };
    navigator.serviceWorker.addEventListener('message', (event) => {
        if (event.data?.kind === 'litryn-release-gone') releaseGone();
    });
    const named = (name) => new URL('/' + hashedName(name, manifest.files[name]), location.href);
    const engine = new Worker(named('browser-engine.js'), { type: 'module' });
    const ready = new Promise((resolve, reject) => {
        engine.onmessage = ({ data }) => {
            if (serializationProfile && typeof data.serializationProfile === 'string') {
                console.info(data.serializationProfile);
                return;
            }
            // The engine can now have what it could not (hyphenation packs, back online): the
            // app renders the current revision again.
            if (data.republish) {
                window.dispatchEvent(new Event('litryn-republish'));
                return;
            }
            // A file of this release its host no longer has: the app offers a save and a reload.
            if (data.gone) {
                releaseGone();
                return;
            }
            // A hyphenation pack or catalogue face the engine read: the service worker holds it
            // for offline use.
            if (typeof data.held === 'string') {
                controlled.then(
                    () =>
                        navigator.serviceWorker.controller?.postMessage({
                            kind: 'litryn-hold',
                            name: data.held,
                        }),
                    () => {},
                );
                return;
            }
            data.ready ? resolve() : reject(Error(data.error));
        };
        engine.onerror = (event) => reject(Error(event.message));
    });
    engine.postMessage({
        kind: 'start',
        serializationProfile,
        manifest,
        starter: await (await fetch(named('starter.litryn'))).text(),
    });
    // Progressive start: the app (its shell and canvas) loads while the engine starts, by its
    // content-named copy whether or not the service worker controls the page yet; its requests
    // wait below for the engine and for the service worker, which serves the frame's navigations.
    const started = Promise.all([ready, controlled, current]);
    // Handled from the first: a failed start is said below, or by the app.
    const engineStarted = started.then(
        () => true,
        () => false,
    );
    document.documentElement.dataset.litrynBrowserOwned = 'true';
    // The Language lists' marks and the setting that keeps every language offline, which the
    // service worker owns (service.mjs): each call answers once it controls the page and has
    // answered, or null without it.
    const languages = (message, reply) =>
        new Promise((resolve) => {
            const worker = navigator.serviceWorker.controller;
            if (!worker) return resolve(null);
            const answer = (event) => {
                if (event.source !== worker || event.data?.kind !== reply) return;
                navigator.serviceWorker.removeEventListener('message', answer);
                resolve(event.data);
            };
            navigator.serviceWorker.addEventListener('message', answer);
            worker.postMessage(message);
        });
    const ask = (message, reply) =>
        controlled.then(
            () => languages(message, reply),
            () => null,
        );
    window.litrynLanguages = {
        held: () => ask({ kind: 'litryn-languages' }, 'litryn-languages'),
        keepAll: (on) => ask({ kind: 'litryn-keep-all-languages', on }, 'litryn-kept-languages'),
    };
    const appLoaded = current.then(() => loadApp(named('app.js').href));
    navigator.serviceWorker.addEventListener('message', (event) => {
        if (
            event.source !== navigator.serviceWorker.controller ||
            event.data?.kind !== 'litryn-request' ||
            event.data.token !== token ||
            event.ports.length !== 1
        )
            return;
        // Refused with the engine's start, as the page shows: answered, so the service worker
        // holds no request open.
        ready.then(
            () => engine.postMessage({ kind: 'request', request: event.data.request }, event.ports),
            (error) =>
                event.ports[0].postMessage({
                    status: 503,
                    body: `Local engine could not start: ${error.message}`,
                }),
        );
    });
    // This page's own requests go straight to its engine worker: the service worker would add
    // two thread hops to every command, render and transfer. It still serves the frame's
    // navigations, which a page cannot answer. Same routes, bounds and envelope as service.mjs.
    // `fetch` stays the one entry point, so anything observing this page's requests sees these.
    const network = window.fetch.bind(window);
    window.fetch = async (input, init = {}) => {
        const url = new URL(input, location.href);
        const match = /^\/([a-f0-9-]{36})\/(.+)$/.exec(url.pathname);
        const route = match?.[2];
        if (url.origin !== location.origin || !match || match[1] !== token || !engineRoute(route))
            return network(input, init);
        const method = init.method ?? 'GET';
        if (!['GET', 'POST'].includes(method))
            return new Response('Method refused', { status: 405 });
        let body = '';
        if (method === 'POST') {
            if (new Headers(init.headers).get('content-type') !== 'application/json')
                return new Response('Invalid command envelope', { status: 403 });
            body = typeof init.body === 'string' ? init.body : '';
        }
        init.signal?.throwIfAborted();
        // A request to an engine that could not start is refused as such (EngineRefused), not
        // as a connection that may come back: the page's own files are what is wrong.
        await started.catch((cause) => {
            throw Object.assign(Error('Local engine could not start', { cause }), {
                name: 'EngineRefused',
            });
        });
        init.signal?.throwIfAborted();
        const channel = new MessageChannel();
        const response = engineResponse(channel.port1, url.href, init.signal);
        // The installed base an update may be a delta against (see publication.ts), and the
        // source the page holds, which a reply may replace (source_delta.mjs).
        const headers = new Headers(init.headers),
            base = headers.get('X-Litryn-Base') ?? undefined,
            source = headers.get('X-Litryn-Source') ?? undefined;
        engine.postMessage({ kind: 'request', request: { route, method, body, base, source } }, [
            channel.port2,
        ]);
        return response;
    };
    window.addEventListener('pagehide', () => engine.terminate(), { once: true });
    // Back online, the engine asks again for what it could not fetch (engine.mjs).
    window.addEventListener('online', () => engine.postMessage({ kind: 'online' }));
    // An engine that could not start is the app's to say once its code has loaded: its session's
    // first request is refused, and its shell shows saying why (docs/EDITOR_APP.md, Loading). The
    // start mark says only what keeps the app itself from loading.
    await appLoaded;
    if (!(await engineStarted)) return;
    // The rest of the release, for offline use, once the page is editable (the app's mark) and at
    // the latest half a minute after it started, so it never competes with the start itself.
    const fill = () => navigator.serviceWorker.controller?.postMessage({ kind: 'litryn-fill' });
    if (performance.getEntriesByName('litryn-editable').length) fill();
    else {
        const timer = setTimeout(fill, 30000);
        new PerformanceObserver((entries, observer) => {
            if (!entries.getEntriesByName('litryn-editable').length) return;
            observer.disconnect();
            clearTimeout(timer);
            fill();
        }).observe({ type: 'mark' });
    }
}
await start().catch((error) =>
    failed(
        error instanceof CodeUnavailable
            ? error.message
            : `Litryn could not start: ${error.message}`,
    ),
);
