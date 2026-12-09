import { decodeResponse } from './protocol.mjs';
import { RESPONSE_HEADER as HEADER, OP, VERSION, REQUEST_HEADER } from './protocol_constants.mjs';
import { Buffer } from 'buffer';
import { resolveSections, sectionRootInput } from './sections.mjs';

export class ProtocolWorker {
    // `hash` (bytes to digest) makes sections carry unit digests and their artifact digest.
    constructor(write, shutdown, protocol = VERSION, hash = null) {
        if (protocol !== VERSION) throw Error('Unsupported worker protocol');
        this.hash = hash;
        this.lastSections = null;
        this.protocol = protocol;
        this.write = write;
        this.shutdown = shutdown;
        this.pending = null;
        this.prefix = Buffer.alloc(4);
        this.have = 0;
        this.body = null;
        this.used = 0;
        this.dead = false;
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
    request(
        op,
        document,
        sequence,
        revision,
        payload = Buffer.alloc(0),
        count = 0,
        sourceFormat = 0,
    ) {
        // Only the four-byte length prefix bounds a frame (ROADMAP D11).
        if (this.dead || this.pending || REQUEST_HEADER + payload.length > 0xffffffff)
            throw Error('Worker unavailable or request too large');
        const frame = Buffer.alloc(4 + REQUEST_HEADER + payload.length);
        frame.writeUInt32BE(frame.length - 4);
        [this.protocol, op, document, sequence, revision, count, sourceFormat, 0].forEach((v, i) =>
            frame.writeBigUInt64BE(BigInt(v), 4 + i * 8),
        );
        payload.copy(frame, 4 + REQUEST_HEADER);
        return new Promise((resolve, reject) => {
            this.pending = {
                resolve,
                reject,
                op,
                sections:
                    op === OP.prepare_sections ||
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
            if (!this.pending) {
                this.fail('Unexpected worker output');
                return;
            }
            if (!this.body) {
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
            try {
                const reply = decodeResponse(this.body, {
                    protocol: this.protocol,
                    ...this.pending,
                });
                if (reply.sections) {
                    // Only the prepare-sections stream is a delta against the worker's last
                    // sections; a selected story's sections are complete and leave that base.
                    const stream = this.pending.op === OP.prepare_sections;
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
                    reply.sectionUnits = resolved.units;
                    reply.sectionReusedBytes = resolved.reused;
                    if (this.hash)
                        reply.sectionRoot = this.hash(
                            sectionRootInput(
                                resolved.view,
                                resolved.units.map((unit) => unit.digest),
                            ),
                        ).toString('hex');
                }
                const { resolve } = this.pending;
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
}
