import { engineRoute } from './routes.mjs';
import { engineResponse } from './engine_response.mjs';

// A page can issue requests before its worker and service worker are ready.
// Subscribe once to startup. If startup stalls, an expired request must be
// detachable, including its body and any listeners. The other requests can wait.
export function engineFetch(network, location, token, engine, started) {
    const waiting = new Set();
    let settled = false;
    let failure;
    const finish = () => {
        settled = true;
        for (const complete of waiting) complete();
        waiting.clear();
    };
    started.then(finish, (cause) => {
        failure = Object.assign(Error('Local engine could not start', { cause }), {
            name: 'EngineRefused',
        });
        finish();
    });
    return async (input, init = {}) => {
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
        if (!settled) {
            await new Promise((resolve, reject) => {
                const complete = () => {
                    init.signal?.removeEventListener('abort', abort);
                    resolve();
                };
                const abort = () => {
                    waiting.delete(complete);
                    reject(init.signal.reason);
                };
                waiting.add(complete);
                init.signal?.addEventListener('abort', abort, { once: true });
            });
            // Startup may have ended in the same turn as a cancellation.
            init.signal?.throwIfAborted();
        }
        if (failure) throw failure;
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
}
