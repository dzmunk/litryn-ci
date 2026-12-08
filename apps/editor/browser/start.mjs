import { hashedName } from './hashed_name.mjs';
import { engineRoute } from './routes.mjs';
import { engineResponse } from './engine_response.mjs';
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
    const manifest = await (await fetch(new URL('manifest.json', base))).json();
    if (manifest.execution !== 'browser-lua51-v1')
        throw Error('Incompatible browser engine assets');
    // The engine starts at once, beside the service worker's install (on a first visit its
    // requests then go to the network, for the same content-named files the release's cache
    // holds); the page's requests wait for both.
    const controlled = (async () => {
        await navigator.serviceWorker.register('/browser-service.js', {
            scope: '/',
            type: 'module',
            updateViaCache: 'none',
        });
        const registration = await navigator.serviceWorker.ready;
        // A newer release waiting takes over when this is the only page open, and the page
        // starts again from it: a page never runs two releases' files.
        if (registration.waiting) {
            navigator.serviceWorker.addEventListener('controllerchange', () => location.reload());
            registration.waiting.postMessage({ kind: 'litryn-take-over' });
        }
        if (!navigator.serviceWorker.controller)
            await new Promise((resolve) =>
                navigator.serviceWorker.addEventListener('controllerchange', resolve, {
                    once: true,
                }),
            );
    })();
    controlled.catch(() => {}); // awaited below, with the engine's start
    // The release this page runs is gone from its host, as the engine or the service worker
    // found: the app says so once (EDITOR_APP "Serving the browser app"), and the registration
    // looks for the new release, which this page never mixes with its own.
    let goneSaid = false;
    const releaseGone = () => {
        if (goneSaid) return;
        goneSaid = true;
        navigator.serviceWorker
            .getRegistration('/')
            .then((registration) => registration?.update())
            .catch(() => {});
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
    const started = Promise.all([ready, controlled]);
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
    const appLoaded = import(named('app.js').href);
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
    await Promise.all([started, appLoaded]);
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
    document.body.hidden = false;
    const notice = document.querySelector('#notice');
    notice.hidden = false;
    notice.setAttribute('role', 'alert');
    notice.textContent = `Local engine could not start: ${error.message}`;
});
