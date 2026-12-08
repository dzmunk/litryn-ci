// Stateless routing only: document/history stay in the page's dedicated worker.
// Restarting this service worker does not replace an editor session.
import { engineRoute } from './routes.mjs';
self.addEventListener('install', (event) => event.waitUntil(self.skipWaiting()));
self.addEventListener('activate', (event) => event.waitUntil(self.clients.claim()));
self.addEventListener('fetch', (event) => {
    const url = new URL(event.request.url);
    if (url.origin !== self.location.origin) return;
    const match = /^\/([a-f0-9-]{36})\/(.+)$/.exec(url.pathname);
    if (!match) return;
    const [, token, route] = match;
    if (!engineRoute(route)) return;
    event.respondWith(
        (async () => {
            if (!['GET', 'POST'].includes(event.request.method))
                return new Response('Method refused', { status: 405 });
            if (event.request.headers.get('sec-fetch-site') === 'cross-site')
                return new Response('Cross-site request refused', { status: 403 });
            const clients = await self.clients.matchAll({ type: 'window' });
            const owners = clients.filter(
                (client) => new URL(client.url).pathname === `/${token}/`,
            );
            const owner = owners.length === 1 ? owners[0] : null;
            if (!owner)
                return new Response('Local session unavailable; source is not sent to a server', {
                    status: 410,
                });
            // Iframe navigation has no source clientId. Its unguessable URL and same-origin
            // frame-ancestors policy protect the publication, just as in the process host.
            if (event.request.mode !== 'navigate') {
                const client = await self.clients.get(event.clientId);
                if (
                    !client ||
                    new URL(client.url).origin !== url.origin ||
                    !new URL(client.url).pathname.startsWith(`/${token}/`)
                )
                    return new Response('Session capability refused', { status: 403 });
            }
            let body = '';
            if (event.request.method === 'POST') {
                if (event.request.headers.get('content-type') !== 'application/json')
                    return new Response('Invalid command envelope', { status: 403 });
                try {
                    // Firefox's service-worker Request can expose no body stream while
                    // blob() still reads the POST.
                    const bytes = await event.request.blob();
                    body = new TextDecoder('utf-8', { fatal: true }).decode(
                        await bytes.arrayBuffer(),
                    );
                } catch (error) {
                    return new Response(
                        'Malformed command bytes: ' + String(error.message).slice(0, 160),
                        {
                            status: 400,
                        },
                    );
                }
            }
            return new Promise((resolve) => {
                const channel = new MessageChannel();
                channel.port1.onmessage = ({ data }) => {
                    channel.port1.close();
                    resolve(
                        new Response(data.body, { status: data.status, headers: data.headers }),
                    );
                };
                owner.postMessage(
                    {
                        kind: 'litryn-request',
                        token,
                        request: { route, method: event.request.method, body },
                    },
                    [channel.port2],
                );
            });
        })(),
    );
});
