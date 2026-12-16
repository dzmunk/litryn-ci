// A throttled network link in front of a local editor host, for load measurements
// (docs/EDITOR_PERFORMANCE.md, "Load"): every response's bytes leave through one shared downlink
// of `bitsPerSecond`, each request waits `latencyMs` (one round trip) before it reaches the host,
// and the link records what each request moved over the wire (the encoded body, as sent).
//
//   const link = await throttledLink(app.url, { bitsPerSecond: 10e6, latencyMs: 40 });
//   await browser.navigate(link.url); ... link.take() // the transfers since the last take
//   await link.close();
//
// The host sees its own address as the request's Host, so a host checking Host still answers.
import http from 'node:http';

export async function throttledLink(upstream, { bitsPerSecond = 10e6, latencyMs = 40 } = {}) {
    const target = new URL(upstream);
    const started = performance.now();
    // The time (performance.now) at which the downlink is next free: chunks leave in turn.
    let free = 0;
    let transfers = [];
    const sockets = new Set();
    const pause = (ms) => new Promise((resolve) => setTimeout(resolve, Math.max(0, ms)));
    // Sends one chunk after the ones already queued on the downlink; resolves once it has left.
    const send = async (res, chunk) => {
        const now = performance.now();
        free = Math.max(free, now) + (chunk.length * 8 * 1000) / bitsPerSecond;
        await pause(free - now);
        await new Promise((resolve) => (res.write(chunk) ? resolve() : res.once('drain', resolve)));
    };
    const server = http.createServer(async (req, res) => {
        const at = performance.now();
        const transfer = {
            path: new URL(req.url, target).pathname,
            status: 0,
            encoding: 'identity',
            bytes: 0,
            startMs: Math.round(at - started),
            endMs: 0,
        };
        transfers.push(transfer);
        await pause(latencyMs);
        const request = http.request(
            {
                host: target.hostname,
                port: target.port,
                path: req.url,
                method: req.method,
                headers: { ...req.headers, host: target.host },
            },
            async (response) => {
                transfer.status = response.statusCode;
                transfer.encoding = response.headers['content-encoding'] ?? 'identity';
                res.writeHead(response.statusCode, response.headers);
                // Slices of at most 16 KiB, so that concurrent responses share the link.
                for await (const part of response)
                    for (let i = 0; i < part.length; i += 16384) {
                        const chunk = part.subarray(i, i + 16384);
                        await send(res, chunk);
                        transfer.bytes += chunk.length;
                    }
                res.end();
                transfer.endMs = Math.round(performance.now() - started);
            },
        );
        request.on('error', () => res.destroy());
        req.pipe(request);
    });
    server.on('connection', (socket) => {
        sockets.add(socket);
        socket.on('close', () => sockets.delete(socket));
    });
    await new Promise((resolve, reject) => {
        server.once('error', reject);
        server.listen(0, '127.0.0.1', resolve);
    });
    const { port } = server.address();
    return {
        url: new URL(target.pathname + target.search, `http://127.0.0.1:${port}`).href,
        // Milliseconds since the link opened, the clock of each transfer's startMs and endMs.
        elapsed: () => performance.now() - started,
        take() {
            const taken = transfers;
            transfers = [];
            return taken;
        },
        close: async () => {
            for (const socket of sockets) socket.destroy();
            await new Promise((resolve) => server.close(resolve));
        },
    };
}
