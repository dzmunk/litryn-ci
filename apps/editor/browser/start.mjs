import { hashedName } from './hashed_name.mjs';
import { engineRoute } from './routes.mjs';
import { engineResponse } from './engine_response.mjs';

// What the start says before the app's own message line exists (the app mounts it): a line of its
// own at the top of the page, calm while it waits, an alert when the start cannot complete.
function say(text, alert = false) {
    let line = document.querySelector('#notice') ?? document.querySelector('#start-notice');
    if (!line) {
        line = document.createElement('p');
        line.id = 'start-notice';
        line.className = 'kit-notice';
        line.dataset.test = 'start.notice';
        document.body.prepend(line);
    }
    line.hidden = text === null;
    line.setAttribute('role', alert ? 'alert' : 'status');
    line.textContent = text ?? '';
}

// A newer release than the one this page's service worker holds: the page takes it, never starting
// the held one, when it is the only page open; with other pages open it keeps the held release, as
// they do. Resolves when this page is to start the release its worker holds (no newer one, other
// pages open, offline, or the newer one failed to install); taking over, it reloads instead.
const trace = (window.litrynTrace = []);
const t0 = performance.now();
const mark = (what) => trace.push(Math.round(performance.now() - t0) + ' ' + what);
navigator.serviceWorker.addEventListener('message', (e) => e.data?.kind === 'litryn-trace' && mark('sw: ' + e.data.what));
async function takeNewer(registration) {
    mark('update…');
    // The host's release, checked now: offline or unreachable, the held release starts.
    await registration.update().catch(() => {});
    const newer = registration.installing ?? registration.waiting;
    mark('update done: newer ' + (newer?.state ?? 'none'));
    if (!newer) return;
    newer.addEventListener('statechange', () => mark('newer ' + newer.state));
    navigator.serviceWorker.addEventListener('controllerchange', () => mark('controllerchange'));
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
    mark('taking ' + taking);
    if (taking) {
        say('Updating Litryn…');
        await new Promise((resolve) => {
            newer.addEventListener('statechange', () => newer.state === 'redundant' && resolve());
        });
        say(null);
    }
    navigator.serviceWorker.removeEventListener('controllerchange', restart);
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
    // This page stays: it shows (build.mjs hides it until here).
    document.body.hidden = false;
    const token = path[1];
    const base = new URL('./', location.href);
    // A page of a held release asks the host for a newer one first; the engine starts beside the
    // question, and the app (the person's first sight of the release) after its answer.
    const held = await navigator.serviceWorker.getRegistration('/');
    const current = held ? takeNewer(held) : Promise.resolve();
    mark('manifest…');
    const manifest = await (await fetch(new URL('manifest.json', base))).json();
    mark('manifest ok');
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
        .filter((name) => /\.[0-9a-f]{16}(\.[^./]+)?$/.test(name) && !listed.has(name));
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
    const appLoaded = current.then(() => import(named('app.js').href));
    navigator.serviceWorker.addEventListener('message', (event) => {
        if (
            event.source !== navigator.serviceWorker.controller ||
            event.data?.kind !== 'litryn-request' ||
            event.data.token !== token ||
            event.ports.length !== 1
        )
            return;
        // Refused with the engine's start: the page shows why.
        ready.then(
            () => engine.postMessage({ kind: 'request', request: event.data.request }, event.ports),
            () => {},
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
    ready.then(() => mark('engine ready'), (e) => mark('engine failed ' + e.message));
    controlled.then(() => mark('controlled'));
    current.then(() => mark('current done'));
    await Promise.all([started, appLoaded]);
    mark('started');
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
await start().catch((error) => {
    mark('start failed: ' + error.message);
    document.body.hidden = false;
    say(`Local engine could not start: ${error.message}`, true);
});
