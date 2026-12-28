// Optional dedicated-worker adapter. No service worker, editor controllers or
// shared session. Source/project bytes stay in this worker and browser context.
import { connectPublishing } from './client.mjs';
export { SDK_VERSION, nextCommand } from './client.mjs';
export async function createBrowserPublishing(base = new URL('./', import.meta.url)) {
    base = new URL(base, import.meta.url);
    if (base.origin !== location.origin || !isSecureContext)
        throw Error('Same-origin secure publishing assets required');
    const manifest = await (await fetch(new URL('manifest.json', base))).json();
    if (manifest.version !== 13 || manifest.execution !== 'browser-lua51-v1')
        throw Error('Browser publishing asset mismatch');
    const engine = new Worker(new URL('browser-engine.js', base), {
        type: 'module',
    });
    const pending = new Map();
    let closed = false,
        readyReject;
    const close = (reason) => {
        if (closed) return;
        closed = true;
        engine.terminate();
        const error = Error(reason || 'Publishing engine closed');
        readyReject?.(error);
        for (const [port, reject] of pending) {
            port.close();
            reject(error);
        }
        pending.clear();
    };
    const ready = new Promise((resolve, reject) => {
        readyReject = reject;
        // The engine also tells a page which files it read (`held`, for an app's service worker
        // to keep) and when it is online again (`republish`); a publishing host keeps no files
        // and serves no page, so only `ready` and `error` concern it.
        engine.onmessage = ({ data }) => {
            if (data?.ready) resolve();
            else if (data?.error !== undefined) close(String(data.error));
            else if (data?.held === undefined && data?.republish === undefined)
                close('Invalid engine startup');
        };
        engine.onerror = (event) => close(event.message);
    });
    try {
        engine.postMessage({
            kind: 'start',
            manifest,
            starter: '\\paginate(text){Litryn.}\n',
        });
        await ready;
        readyReject = null;
        const request = (route, body) =>
            new Promise((resolve, reject) => {
                if (closed) {
                    reject(Error('Publishing engine closed'));
                    return;
                }
                const channel = new MessageChannel(),
                    port = channel.port1;
                pending.set(port, reject);
                port.onmessage = ({ data }) => {
                    pending.delete(port);
                    port.close();
                    try {
                        if (data.status !== 200) throw Error(String(data.body));
                        resolve(
                            JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(data.body)),
                        );
                    } catch (error) {
                        reject(error);
                    }
                };
                engine.postMessage(
                    {
                        kind: 'request',
                        request: {
                            route,
                            method: body ? 'POST' : 'GET',
                            body: body ? JSON.stringify(body) : '',
                        },
                    },
                    [channel.port2],
                );
            });
        return await connectPublishing({
            state: () => request('state'),
            post: request,
            close,
        });
    } catch (error) {
        close();
        throw error;
    }
}
