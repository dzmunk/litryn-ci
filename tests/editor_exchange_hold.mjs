// Test-only control of a typed command's exchange (host/exchange.mjs): the page reads the
// command's reply as it arrives, and the render the exchange carries only once
// `window.__exchangeHold(body)` (when set) settles, as a render request answered late would be.
// The render's update follows only once `window.__exchangeUpdate(body)` (when set) settles; when it
// settles as 'drop' the exchange ends before its update, and the page asks `update.bin` for it, as
// it does when an exchange breaks there, so a journey holds or fails that request.
// Evaluated in the top Window: `(${installExchangeHold.toString()})()`.
export function installExchangeHold() {
    if (window.__exchangeHoldInstalled) return;
    window.__exchangeHoldInstalled = true;
    const send = window.fetch.bind(window);
    window.fetch = async (...args) => {
        const response = await send(...args);
        if (
            String(args[0]) !== 'command' ||
            response.headers.get('Content-Type') !== 'application/vnd.litryn.exchange-v1'
        )
            return response;
        const body = JSON.parse(args[1].body),
            reader = response.body.getReader();
        // Bytes read and not yet passed on, and whether the response has ended.
        let held = new Uint8Array(0),
            ended = false;
        const more = async () => {
            const { done, value } = await reader.read();
            if (done) ended = true;
            else {
                const all = new Uint8Array(held.length + value.length);
                all.set(held);
                all.set(value, held.length);
                held = all;
            }
        };
        const stream = new ReadableStream({
            async start(controller) {
                // Each part passes as it arrives; the render and the update wait for their holds.
                for (let part = 0; ; part++) {
                    while (!ended && held.length < 5) await more();
                    if (held.length < 5) break;
                    if (part === 1 && window.__exchangeHold) await window.__exchangeHold(body);
                    if (held[0] === 4 && window.__exchangeUpdate) {
                        if ((await window.__exchangeUpdate(body)) === 'drop') {
                            held = new Uint8Array(0);
                            await reader.cancel();
                            break;
                        }
                    }
                    let rest = 5 + new DataView(held.buffer).getUint32(1);
                    for (;;) {
                        const n = Math.min(rest, held.length);
                        if (n) controller.enqueue(held.slice(0, n));
                        held = held.slice(n);
                        rest -= n;
                        if (!rest || ended) break;
                        await more();
                    }
                }
                if (held.length) controller.enqueue(held);
                controller.close();
            },
        });
        return new Response(stream, { status: response.status, headers: response.headers });
    };
}
