// The engine's answer on a message port (browser/engine.mjs) as a Response: one message, or a
// command's exchange (host/exchange.mjs) as a stream of them, the first opening the response,
// each `chunk` the parts ready together, `done` ending it and `failed` breaking it. An abort of
// `signal` refuses a response not yet opened and breaks one being read. Once the response ends,
// breaks or is cancelled by its reader, a message still on its way is dropped.
export function engineResponse(target, message, url, signal) {
    return new Promise((resolve, reject) => {
        signal?.throwIfAborted();
        const { port1: port, port2: reply } = new MessageChannel();
        let stream = null;
        let ended = false;
        const finish = () => {
            ended = true;
            port.close();
            signal?.removeEventListener('abort', abort);
        };
        const fail = (error) => {
            if (ended) return;
            finish();
            if (stream) stream.error(error);
            reject(error); // Once opened, only the stream can still fail.
        };
        const abort = () => fail(signal.reason);
        signal?.addEventListener('abort', abort, { once: true });
        port.onmessageerror = () => fail(Error('Unreadable engine response'));
        port.onmessage = ({ data }) => {
            if (ended) return;
            try {
                if (stream) {
                    if (data?.chunk instanceof ArrayBuffer)
                        return stream.enqueue(new Uint8Array(data.chunk));
                    if (typeof data?.failed === 'string') return fail(Error(data.failed));
                    if (data?.done !== true) throw Error('Invalid engine response');
                    finish();
                    stream.close();
                    return;
                }
                if (!Number.isInteger(data?.status)) throw Error('Invalid engine response');
                let body = data.body;
                if (data.streaming) {
                    if (!(body instanceof ArrayBuffer)) throw Error('Invalid engine response');
                    body = new ReadableStream({
                        start(controller) {
                            stream = controller;
                            controller.enqueue(new Uint8Array(data.body));
                        },
                        cancel: finish,
                    });
                }
                const response = new Response(body, { status: data.status, headers: data.headers });
                // The engine answered exactly this URL. A consumer can check for redirection.
                if (url) Object.defineProperty(response, 'url', { value: url });
                if (!stream) finish();
                resolve(response);
            } catch (error) {
                fail(error);
            }
        };
        try {
            target.postMessage(message, [reply]);
        } catch (error) {
            reply.close();
            fail(error);
        }
    });
}

// The frame's service worker sent its reply port through the page. The page
// owns the port until it transfers it, including when the transfer itself fails.
export async function forwardEngineRequest(ready, engine, request, port) {
    try {
        await ready;
        engine.postMessage({ kind: 'request', request }, [port]);
    } catch (error) {
        port.postMessage({
            status: 503,
            body: 'Local engine unavailable. ' + String(error.message),
        });
        port.close();
    }
}
