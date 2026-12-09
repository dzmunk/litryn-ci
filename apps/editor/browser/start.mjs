import { engineRoute } from './routes.mjs';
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
    const token = path[1];
    const base = new URL('./', location.href);
    const manifest = await (await fetch(new URL('manifest.json', base))).json();
    if (manifest.execution !== 'browser-lua51-v1')
        throw Error('Incompatible browser engine assets');
    await navigator.serviceWorker.register('/browser-service.js', {
        scope: '/',
        type: 'module',
        updateViaCache: 'none',
    });
    await navigator.serviceWorker.ready;
    if (!navigator.serviceWorker.controller)
        await new Promise((resolve) =>
            navigator.serviceWorker.addEventListener('controllerchange', resolve, { once: true }),
        );
    const engine = new Worker(new URL('browser-engine.js', base), { type: 'module' });
    const ready = new Promise((resolve, reject) => {
        engine.onmessage = ({ data }) => {
            if (serializationProfile && typeof data.serializationProfile === 'string') {
                console.info(data.serializationProfile);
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
        starter: await (await fetch(new URL('starter.litryn', base))).text(),
        fonts: manifest.fonts,
    });
    await ready;
    navigator.serviceWorker.addEventListener('message', (event) => {
        if (
            event.source !== navigator.serviceWorker.controller ||
            event.data?.kind !== 'litryn-request' ||
            event.data.token !== token ||
            event.ports.length !== 1
        )
            return;
        engine.postMessage({ kind: 'request', request: event.data.request }, event.ports);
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
        return new Promise((resolve, reject) => {
            const channel = new MessageChannel();
            init.signal?.addEventListener('abort', () => reject(init.signal.reason), {
                once: true,
            });
            channel.port1.onmessage = ({ data }) => {
                channel.port1.close();
                const response = new Response(data.body, {
                    status: data.status,
                    headers: data.headers,
                });
                // The engine answered exactly this URL; nothing redirects here. Consumers
                // that refuse a redirected response compare it, as they do for fetch.
                Object.defineProperty(response, 'url', { value: url.href });
                resolve(response);
            };
            // The installed base an update may be a delta against (see publication.ts).
            const base = new Headers(init.headers).get('X-Litryn-Base') ?? undefined;
            engine.postMessage({ kind: 'request', request: { route, method, body, base } }, [
                channel.port2,
            ]);
        });
    };
    window.addEventListener('pagehide', () => engine.terminate(), { once: true });
    document.documentElement.dataset.litrynBrowserOwned = 'true';
    await import('./app.js');
}
await start().catch((error) => {
    const notice = document.querySelector('#notice');
    notice.hidden = false;
    notice.setAttribute('role', 'alert');
    notice.textContent = `Local engine could not start: ${error.message}`;
    document.querySelector('#connection-state').textContent = 'Unavailable';
});
