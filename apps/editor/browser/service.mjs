// The service worker: one release of the browser app, and the router of local engine requests.
//
// It holds the release's map of file names to content-hashed names (LITRYN_ASSETS, written by
// apps/editor/served_form.mjs) and serves the page and every file it names from that release's
// cache, filled as files are first fetched and then completely in the background, so a repeat
// visit and an offline one start from it. A new release installs as a new worker that fetches
// its whole release first and takes over only when no page of the old one is open, or when the
// one page open, starting, asks it to and waits for it (start.mjs), so a page never mixes two
// releases' files.
//
// A language's hyphenation pack (`*.hyph`), a script's word list (`*.words`) and a catalogue
// family's face (`catalogue-*`) are held once the engine first reads them, and a new release
// fetches those the old one held; the other packs only when the person asks to keep every
// language offline, a setting kept apart from any release, and the other faces never.
//
// A file of the release the host no longer has (404 or 410) means the release is gone, not that
// the network is down: see releaseGone.
//
// Routing is stateless: document and history stay in the page's dedicated worker, and restarting
// this worker does not replace an editor session.
import { engineRoute } from './routes.mjs';
import { engineResponse } from './engine_response.mjs';

const CACHE = 'litryn-' + LITRYN_RELEASE;
const assets = new Map(Object.entries(LITRYN_ASSETS));
// The release's files by their hashed path; a hashed file never changes, so a cached one is it.
const hashed = (name) => new URL('/' + assets.get(name), self.location.origin).href;
// Each hashed name's release file name.
const files = new Map([...assets].map(([name, hashedName]) => [hashedName, name]));
const pack = (name) => name.endsWith('.hyph') || name.endsWith('.words');
const face = (name) => name.startsWith('catalogue-');
// Held once read, not with the rest of the release.
const onUse = (name) => pack(name) || face(name);
// A pack's source and its compiler, served for whoever asks, never by the app.
const source = (name) => name.endsWith('.tex') || name.endsWith('.py');

// Kept across releases: whether every pack is held, and which packs were fetched.
const SETTINGS = 'litryn-settings';
async function setting(key, value) {
    const cache = await caches.open(SETTINGS);
    const url = new URL('/litryn-settings/' + key, self.location.origin).href;
    if (value !== undefined) await cache.put(url, Response.json(value));
    const hit = await cache.match(url);
    return hit ? hit.json() : undefined;
}
// Packs and faces are recorded by file name (`da.hyph`), which every release shares.
async function held(name) {
    const names = new Set((await setting('held')) ?? []);
    if (!names.has(name)) await setting('held', [...names, name].sort());
}

// A file of this release the host no longer has (404 or 410; a network error is offline): the
// release is gone. The registration looks for the new one, and each page is told once, to offer a
// save and a reload; the file is never fetched from another release.
let gone = false;
const goneStatus = (response) => response.status === 404 || response.status === 410;
async function releaseGone() {
    if (gone) return;
    gone = true;
    self.registration.update().catch(() => {});
    for (const client of await self.clients.matchAll({ type: 'window' }))
        client.postMessage({ kind: 'litryn-release-gone' });
}

async function cached(url) {
    const cache = await caches.open(CACHE);
    const hit = await cache.match(url);
    if (hit) return hit;
    const response = await fetch(url);
    if (response.ok) await cache.put(url, response.clone());
    else if (goneStatus(response)) await releaseGone();
    return response;
}
// The release's files, but of its packs and faces only those held before (or every pack when asked
// to keep them), and no pack sources.
const fill = async () => {
    const cache = await caches.open(CACHE);
    const keep = (await setting('keep-all-languages')) === true;
    const before = new Set((await setting('held')) ?? []);
    const names = [...assets.keys()].filter(
        (name) => !source(name) && (!onUse(name) || (keep && pack(name)) || before.has(name)),
    );
    for (const url of names.map(hashed))
        if (!(await cache.match(url))) {
            const response = await fetch(url);
            // A file gone from the host: the fill stops quietly, the release incomplete.
            if (goneStatus(response)) return releaseGone();
            if (!response.ok) throw Error('Release file unavailable: ' + url);
            await cache.put(url, response);
        }
};

self.addEventListener('install', (event) =>
    // A first install serves the page that registered it at once; a new release first fetches
    // all of itself, so it can take over offline.
    event.waitUntil(self.registration.active ? fill() : self.skipWaiting()),
);
self.addEventListener('activate', (event) =>
    event.waitUntil(
        (async () => {
            for (const name of await caches.keys())
                if (name.startsWith('litryn-') && name !== CACHE && name !== SETTINGS)
                    await caches.delete(name);
            await self.clients.claim();
        })(),
    ),
);
self.addEventListener('message', (event) => {
    // The page has started: fetch the rest of the release for offline use, and say when it is
    // all held.
    if (event.data?.kind === 'litryn-fill')
        event.waitUntil(
            fill().then(
                () => event.source?.postMessage({ kind: 'litryn-filled' }),
                () => {},
            ),
        );
    // The Language lists' marks: the packs this release holds, and whether all are kept.
    if (event.data?.kind === 'litryn-languages')
        event.waitUntil(
            (async () => {
                const cache = await caches.open(CACHE);
                const names = [...assets.keys()].filter(pack);
                const hits = await Promise.all(names.map((name) => cache.match(hashed(name))));
                event.source?.postMessage({
                    kind: 'litryn-languages',
                    held: names.filter((_, i) => hits[i]),
                    keepAll: (await setting('keep-all-languages')) === true,
                });
            })(),
        );
    // Keep all languages offline (or no longer): each pack is fetched now, or kept as it is.
    if (event.data?.kind === 'litryn-keep-all-languages')
        event.waitUntil(
            (async () => {
                await setting('keep-all-languages', event.data.on === true);
                if (event.data.on === true) await fill();
            })().then(
                () => event.source?.postMessage({ kind: 'litryn-kept-languages', ok: true }),
                () => event.source?.postMessage({ kind: 'litryn-kept-languages', ok: false }),
            ),
        );
    // A pack or face the engine read (its page tells): held from now on, in this release and the
    // next, whether or not the engine's own requests came through here.
    if (event.data?.kind === 'litryn-hold' && assets.has(event.data.name) && onUse(event.data.name))
        event.waitUntil(
            cached(hashed(event.data.name)).then(
                (response) => (response.ok ? held(event.data.name) : undefined),
                () => {},
            ),
        );
    // A page starting while this release installs or waits: it takes over, once installed, when
    // that page is the only one open, and says whether it does. The pages are counted whichever
    // release controls them (a newer worker controls none), a window another opened (an auxiliary
    // one) among them and frames apart.
    if (event.data?.kind === 'litryn-take-over')
        event.waitUntil(
            (async () => {
                const pages = await self.clients.matchAll({
                    type: 'window',
                    includeUncontrolled: true,
                });
                const taking = pages.filter((page) => page.frameType !== 'nested').length <= 1;
                event.source?.postMessage({ kind: 'litryn-take-over', taking });
                if (taking) await self.skipWaiting();
            })(),
        );
    // A page of this release it does not control (a reload that bypassed it): it claims it.
    if (event.data?.kind === 'litryn-claim') event.waitUntil(self.clients.claim().catch(() => {}));
});

self.addEventListener('fetch', (event) => {
    const url = new URL(event.request.url);
    if (url.origin !== self.location.origin) return;
    const match = /^\/([a-f0-9-]{36})\/(.+)$/.exec(url.pathname);
    if (match && engineRoute(match[2])) {
        route(event, url, match[1], match[2]);
        return;
    }
    if (event.request.method !== 'GET') return;
    // The page, at the origin's root or at a session's own path: this release's.
    if (event.request.mode === 'navigate' && /^\/(?:[a-f0-9-]{36}\/)?$/.test(url.pathname)) {
        event.respondWith(cached(hashed('index.html')));
        return;
    }
    const name = url.pathname.slice(url.pathname.lastIndexOf('/') + 1);
    // The host's manifest, which a starting page compares with this release's (start.mjs): the
    // host's own, never this release's copy.
    if (name === 'manifest.json' && event.request.cache === 'no-store') return;
    if (assets.has(name)) event.respondWith(cached(hashed(name)));
    else if (files.has(name))
        event.respondWith(cached(new URL('/' + name, self.location.origin).href));
});

function route(event, url, token, route) {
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
            const channel = new MessageChannel();
            // A page gone before it answers (reloaded or closed) leaves no request open here: an
            // open one would hold this release's worker busy, and a newer release waiting to take
            // over (which Chrome lets in only once this one is idle) would wait with it.
            const abandoned = new AbortController();
            const response = engineResponse(channel.port1, undefined, abandoned.signal);
            owner.postMessage(
                {
                    kind: 'litryn-request',
                    token,
                    request: { route, method: event.request.method, body },
                },
                [channel.port2],
            );
            const watch = setInterval(async () => {
                if (!(await self.clients.get(owner.id))) abandoned.abort(Error('The page is gone'));
            }, 1000);
            return response.finally(() => clearInterval(watch));
        })(),
    );
}
