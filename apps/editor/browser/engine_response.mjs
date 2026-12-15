// The engine's answer on a message port (browser/engine.mjs) as a Response: one message, or a
// command's exchange (host/exchange.mjs) as a stream of them, the first opening the response,
// each `chunk` the parts ready together, `done` ending it and `failed` breaking it. An abort of
// `signal` refuses a response not yet opened and breaks one being read. Once the response ends,
// breaks or is cancelled by its reader, a message still on its way is dropped.
export function engineResponse(port, url, signal) {
    return new Promise((resolve, reject) => {
        let stream = null;
        let ended = false;
        const abort = () => {
            ended = true;
            port.close();
            if (stream) stream.error(signal.reason);
            else reject(signal.reason);
        };
        signal?.addEventListener('abort', abort, { once: true });
        const finish = () => {
            ended = true;
            port.close();
            signal?.removeEventListener('abort', abort);
        };
        port.onmessage = ({ data }) => {
            if (ended) return;
            if (stream) {
                if (data.chunk) return stream.enqueue(new Uint8Array(data.chunk));
                finish();
                if (data.failed !== undefined) stream.error(Error(data.failed));
                else stream.close();
                return;
            }
            let body = data.body;
            if (data.streaming)
                body = new ReadableStream({
                    start(controller) {
                        stream = controller;
                        controller.enqueue(new Uint8Array(data.body));
                    },
                    cancel: finish,
                });
            else finish();
            const response = new Response(body, { status: data.status, headers: data.headers });
            // The engine answered exactly this URL; nothing redirects here. Consumers that refuse
            // a redirected response compare it, as they do for fetch.
            if (url) Object.defineProperty(response, 'url', { value: url });
            resolve(response);
        };
    });
}
