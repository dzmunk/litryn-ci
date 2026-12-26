// A typed command's one exchange as the page reads it (host/exchange.mjs): the command's reply,
// then the render of the revision it made, then that render's publication update, each part read
// as it arrives. This grants no source or edit authority.

import { cancelRead } from './deadline.ts';

export const EXCHANGE_TYPE = 'application/vnd.litryn.exchange-v1';
export const PART = { reply: 1, render: 2, refused: 3, update: 4 } as const;

/** A render's publication update as `update.bin` answers it: its headers and its bytes. */
export type CarriedUpdate = { headers: Headers; bytes: Uint8Array };

/** The parts of an exchange's body, each whole, in order; a truncated part refuses. */
export async function* exchangeParts(body: ReadableStream<Uint8Array>) {
    const reader = body.getReader(),
        head = new Uint8Array(5);
    let ended = false,
        headHave = 0,
        part: Uint8Array | null = null,
        kind = 0,
        have = 0;
    try {
        for (;;) {
            const { done, value } = await reader.read();
            if (done) {
                ended = true;
                break;
            }
            let at = 0;
            while (at < value.length) {
                if (!part) {
                    const take = Math.min(5 - headHave, value.length - at);
                    head.set(value.subarray(at, at + take), headHave);
                    headHave += take;
                    at += take;
                    if (headHave < 5) break;
                    headHave = 0;
                    kind = head[0];
                    const length = new DataView(head.buffer).getUint32(1);
                    if (kind < PART.reply || kind > PART.update) throw Error('Invalid exchange');
                    // A part wholly within this read is a view of it, not a copy.
                    if (length <= value.length - at) {
                        yield { kind, bytes: value.subarray(at, at + length) };
                        at += length;
                        continue;
                    }
                    part = new Uint8Array(length);
                    have = 0;
                }
                const take = Math.min(part.length - have, value.length - at);
                part.set(value.subarray(at, at + take), have);
                have += take;
                at += take;
                if (have === part.length) {
                    const whole = part;
                    part = null;
                    yield { kind, bytes: whole };
                }
            }
        }
    } finally {
        if (!ended) cancelRead(reader);
        reader.releaseLock();
    }
    if (part || headHave) throw Error('Truncated exchange');
}

/** A reply or render part: the host's `Server-Timing` value and the reply's JSON. */
export function timedReply(bytes: Uint8Array) {
    const text = new TextDecoder('utf-8', { fatal: true }).decode(bytes),
        line = text.indexOf('\n');
    if (line < 0 || line > 1024) throw Error('Invalid exchange reply');
    return {
        serverTiming: text.slice(0, line),
        reply: JSON.parse(text.slice(line + 1)) as Record<string, unknown>,
    };
}

const text = (bytes: Uint8Array) => new TextDecoder('utf-8', { fatal: true }).decode(bytes);

/** An update part: its headers' JSON object and a newline, then its bytes (a view of the part). */
function carriedUpdate(bytes: Uint8Array): CarriedUpdate {
    const line = bytes.indexOf(10);
    if (line < 0 || line > 65536) throw Error('Invalid exchange update');
    const fields = JSON.parse(text(bytes.subarray(0, line))) as Record<string, unknown>;
    if (
        !fields ||
        typeof fields !== 'object' ||
        Object.values(fields).some((v) => typeof v !== 'string')
    )
        throw Error('Invalid exchange update');
    return {
        headers: new Headers(fields as Record<string, string>),
        bytes: bytes.subarray(line + 1),
    };
}

/** A single stream. Each read begins only after the previous part has
 * been checked, including the source it names. Close on early exit. */
export function openExchange(response: Response) {
    if (response.headers.get('Content-Type') !== EXCHANGE_TYPE || !response.body) {
        cancelRead(response.body);
        throw Error('Invalid exchange');
    }
    const parts = exchangeParts(response.body);
    return {
        close: () => parts.return(),
        async reply() {
            const first = await parts.next();
            if (first.done || first.value.kind !== PART.reply) throw Error('Invalid exchange');
            return timedReply(first.value.bytes);
        },
        async render() {
            const next = await parts.next();
            if (next.done) return null;
            const { kind, bytes } = next.value;
            if (kind === PART.refused) throw Error(text(bytes).slice(0, 512));
            if (kind !== PART.render) throw Error('Invalid exchange');
            return timedReply(bytes);
        },
        async update() {
            const after = await parts.next();
            if (after.done) return null;
            if (after.value.kind !== PART.update || !(await parts.next()).done)
                throw Error('Invalid exchange');
            return carriedUpdate(after.value.bytes);
        },
    };
}
