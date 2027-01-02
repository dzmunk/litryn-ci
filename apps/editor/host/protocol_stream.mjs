import { digest } from './digest.mjs';
import { decodeResponse } from './protocol.mjs';
import { RESPONSE_HEADER as HEADER, OP, VERSION, REQUEST_HEADER } from './protocol_constants.mjs';
import { Buffer } from 'buffer';
import { resolveSections } from './sections.mjs';
import { SOURCE_PIECES } from './source_delta.mjs';

export class ProtocolWorker {
    // `hash` computes SHA-256 on arriving units. WebCrypto hashes the complete root.
    constructor(write, shutdown, protocol = VERSION, hash = null) {
        if (protocol !== VERSION) throw Error('Unsupported worker protocol');
        this.hash = hash;
        this.lastSections = null;
        // The last reply's source pieces, which a reply after `replaceSources`
        // replaces a range of (EDITOR_APP "Source replacements").
        this.lastSource = null;
        // The last publishing graph read, whose unchanged tables the next one has too.
        this.lastGraph = null;
        this.protocol = protocol;
        // The page's viewport, its first page and its last plus one, as its last request stated it,
        // and the pages the request being served asks for before the page shows them.
        this.viewport = [0, 0];
        this.ask = [0, 0];
        // What its Pages list shows, alike, and the two pages its selection ends on, from one.
        this.list = [0, 0];
        this.ends = [0, 0];
        this.write = write;
        this.shutdown = shutdown;
        this.pending = null;
        this.prefix = Buffer.alloc(4);
        this.have = 0;
        this.body = null;
        this.used = 0;
        this.dead = false;
        // The latest replies' times (`Server-Timing`, EDITOR_PERFORMANCE "Typing latency"): sent,
        // the reply's first byte, its last, and read into sections and digests.
        this.timing = [];
    }
    timed(times) {
        this.timing.push(times);
        if (this.timing.length > 64) this.timing.shift();
    }
    // A call of the engine beside its requests, timed as the wait for a reply.
    beside(call) {
        const sent = performance.now(),
            answer = call(),
            first = performance.now();
        this.timed({ sent, first, received: first, read: first });
        return answer;
    }
    fail(message) {
        if (this.dead) return;
        this.dead = true;
        this.pending?.reject(Error(message));
        this.pending = null;
        this.shutdown();
    }
    close() {
        this.fail('Editor closed');
    }
    // From its reply on, every reply carries the source as a replacement of the last one's.
    replaceSources(document) {
        return this.request(OP.source_replacements, document, 0, 0);
    }
    request(
        op,
        document,
        sequence,
        revision,
        payload = Buffer.alloc(0),
        count = 0,
        sourceFormat = 0,
        typing = 0,
        given = 0,
    ) {
        // Only the four-byte length prefix bounds a frame (DEVELOPMENT "No artificial limits").
        if (this.dead || this.pending || REQUEST_HEADER + payload.length > 0xffffffff)
            throw Error('Worker unavailable or request too large');
        const frame = Buffer.alloc(4 + REQUEST_HEADER + payload.length);
        frame.writeUInt32BE(frame.length - 4);
        // The last eight header words are where the page looks and what it is about to look at
        // (EDITOR_APP "Protocol"), outside replay identity: its viewport's first page and its
        // last plus one, the asked pages' and its list's alike, then the pages its selection ends
        // on, counted from one; 0 when not stated.
        [
            this.protocol,
            op,
            document,
            sequence,
            revision,
            count,
            sourceFormat,
            typing,
            given,
            ...this.viewport,
            ...this.ask,
            ...this.list,
            ...this.ends,
        ].forEach((v, i) => frame.writeBigUInt64BE(BigInt(v), 4 + i * 8));
        payload.copy(frame, 4 + REQUEST_HEADER);
        return new Promise((resolve, reject) => {
            this.pending = {
                resolve,
                reject,
                sent: performance.now(),
                op,
                sections:
                    op === OP.prepare_sections ||
                    op === OP.complete ||
                    (op === OP.prepare_story &&
                        payload.length > 8 &&
                        payload.readBigUInt64BE(0) !== 0n),
            };
            this.write(frame);
        });
    }
    receive(chunk) {
        let at = 0;
        while (at < chunk.length && !this.dead) {
            if (!this.pending || this.pending.reading) {
                this.fail('Unexpected worker output');
                return;
            }
            if (!this.body) {
                if (!this.have) this.pending.first = performance.now();
                const n = Math.min(4 - this.have, chunk.length - at);
                chunk.copy(this.prefix, this.have, at, at + n);
                this.have += n;
                at += n;
                if (this.have < 4) continue;
                const length = this.prefix.readUInt32BE();
                if (length < HEADER) {
                    this.fail('Invalid worker response size');
                    return;
                }
                this.body = Buffer.alloc(length);
                this.used = 0;
            }
            const n = Math.min(this.body.length - this.used, chunk.length - at);
            chunk.copy(this.body, this.used, at, at + n);
            at += n;
            this.used += n;
            if (this.used !== this.body.length) continue;
            this.pending.reading = true;
            this.readReply(this.pending, performance.now());
        }
    }
    // Keep ownership of the request while WebCrypto reads the root. A second
    // response is unsolicited even when it follows in the same chunk.
    async readReply(request, received) {
        try {
            const reply = decodeResponse(this.body, {
                protocol: this.protocol,
                ...request,
                base: this.lastSource,
                graph: this.lastGraph,
            });
            if (reply.publishing) this.lastGraph = reply.publishing;
            // The reply's own pieces, so the next reply's replacement names them
            // (source_delta.mjs).
            this.lastSource = reply[SOURCE_PIECES];
            if (reply.sections) {
                // Only the prepare-sections stream (and completing it) is a delta against the
                // worker's last sections; a selected story's sections are complete and leave
                // that base.
                const stream = request.op === OP.prepare_sections || request.op === OP.complete;
                const resolved = resolveSections(
                    reply.sections,
                    stream ? this.lastSections : null,
                    this.hash,
                );
                if (stream) this.lastSections = resolved;
                // The host reads the view; `sections` joins it for a caller that wants
                // one buffer (tests and tools), only when asked.
                reply.sectionView = resolved.view;
                Object.defineProperty(reply, 'sections', {
                    get: () => resolved.view.buffer(),
                    enumerable: false, // A spread or serialization never joins it.
                    configurable: true,
                });
                // The units as objects only for a reader that lists them (tests).
                reply.sectionsResolved = resolved;
                Object.defineProperty(reply, 'sectionUnits', {
                    get: () => resolved.units,
                    enumerable: false,
                    configurable: true,
                });
                reply.sectionReusedBytes = resolved.reused;
                if (this.hash) reply.sectionRoot = await digest(resolved.rootInput());
            }
            if (this.pending !== request) return; // Closed while reading.
            const { resolve, sent, first } = request;
            this.timed({ sent, first, received, read: performance.now() });
            this.pending = null;
            this.body = null;
            this.have = 0;
            this.used = 0;
            resolve(reply);
        } catch (error) {
            this.fail(`Malformed worker response: ${error.message}`);
        }
    }
}
// A `Server-Timing` value for a request that began at `started`: of its time, waiting for the
// worker's replies to begin (an earlier request still running included), receiving them, reading
// them, `extra`, and the host's own rest.
export function serverTiming(worker, started, extra = []) {
    const now = performance.now(),
        within = (from, to) => Math.max(0, Math.min(to, now) - Math.max(from, started));
    let wait = 0,
        stream = 0,
        read = 0;
    for (const t of worker.timing) {
        wait += within(t.sent, t.first);
        stream += within(t.first, t.received);
        read += within(t.received, t.read);
    }
    const total = now - started;
    return [
        ['worker', wait],
        ['stream', stream],
        ['read', read],
        ...extra,
        [
            'host',
            Math.max(0, total - wait - stream - read - extra.reduce((n, [, ms]) => n + ms, 0)),
        ],
    ]
        .map(([name, ms]) => `${name};dur=${ms.toFixed(2)}`)
        .join(', ');
}
