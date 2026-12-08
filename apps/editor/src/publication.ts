// Checked complete-publication transfer. This grants no source or edit authority.
import type { CarriedUpdate } from './exchange.ts';
import {
    applySectionsDelta,
    publicationLimit,
    sectionBytes,
    sectionSlice,
    type SectionBytes,
} from './section_bytes.ts';
export { publicationLimit, type SectionBytes } from './section_bytes.ts';
export type PublicationIdentity = {
    document: string;
    revision: string;
    publication: string;
    generation?: string;
};
export type PublicationTransfer = {
    bytes: number;
    wireBytes: number; // Bytes read: a delta is smaller than the complete artifact.
    reusedBytes: number; // Base bytes copied into the complete artifact.
    completeBytes?: number;
    transferMs: number;
    // Of transferMs: until the response's headers, and rebuilding a delta's sections.
    headersMs: number;
    deltaMs: number;
    verificationMs: number;
    textDecodeMs: number;
    // The host's own account of its part (its `Server-Timing` header).
    serverTiming: string;
};
export async function loadPublication(
    url: string,
    identity: PublicationIdentity,
    signal: AbortSignal,
    fetcher: typeof fetch = fetch,
    observe?: (work: PublicationTransfer) => void,
    sections = false,
    // The complete sections of the publication currently installed, if retained.
    base?: {
        publication: string;
        sections: SectionBytes;
        units?: Map<number, Uint8Array>;
        decoded?: Map<string, string>;
    },
    // Given the complete sections once verified, even when the installation was cancelled while
    // they drained: they can be the next update's base.
    verified?: (complete: { sections: SectionBytes; units: Map<number, Uint8Array> }) => void,
    // The update a command's exchange carried for this publication: taken instead of asking
    // `url` when it is against the base given (or complete), else asked for.
    carried?: Promise<CarriedUpdate | null>,
) {
    const started = performance.now();
    signal.throwIfAborted();
    const update = sections && carried ? await carried : null;
    const { headers, payload, length, hash, delta, wire } =
        update && fits(update, base)
            ? {
                  headers: update.headers,
                  payload: update.bytes,
                  ...envelope(update, identity, !!base),
              }
            : await fetched(url, identity, fetcher, sections, base);
    const headed = performance.now();
    if (!(sections && verified)) signal.throwIfAborted();
    const read = performance.now();
    const reconstructed = delta ? applySectionsDelta(base!, payload, length) : null,
        bytes = reconstructed ? reconstructed.sections : sectionBytes(payload);
    const received = performance.now();
    const units = sections ? await verifiedUnits(bytes, reconstructed?.copies, base?.units) : null;
    const digest = hex(
        await crypto.subtle.digest('SHA-256', (units ? units.root : payload) as BufferSource),
    );
    if (digest !== hash) throw Error('Native publication digest mismatch');
    const checked = performance.now();
    if (sections && !delta && headers.get('Content-Type') !== 'application/vnd.litryn.sections-v1')
        throw Error('Invalid native sections content type');
    if (units) verified?.({ sections: bytes, units: units.digests });
    signal.throwIfAborted();
    const html = sections
        ? decodePublicationSections(bytes, units!.digests, base?.decoded)
        : new TextDecoder('utf-8', { fatal: true }).decode(payload);
    observe?.({
        bytes: length,
        wireBytes: wire,
        reusedBytes: reconstructed?.reused ?? 0,
        completeBytes: typeof html === 'string' ? length : html.completeBytes,
        transferMs: received - started,
        headersMs: headed - started,
        deltaMs: received - read,
        verificationMs: checked - received,
        textDecodeMs: performance.now() - checked,
        serverTiming: (headers.get('Server-Timing') ?? '').slice(0, 256),
    });
    return html;
}

// The publication asked of `url`: its headers checked, and its bytes. Cancellation retires
// installation authority immediately. Let the bounded immutable transfer drain: aborting a
// service-worker fetch produces browser-level interception errors for ordinary superseded
// publications. The installation owner bounds draining transfers (core/publication_install.ts).
// An independent deadline still refuses an unresponsive transport.
async function fetched(
    url: string,
    identity: PublicationIdentity,
    fetcher: typeof fetch,
    sections: boolean,
    base?: { publication: string },
) {
    const response = await fetcher(url, {
        signal: AbortSignal.timeout(15000),
        redirect: 'error',
        ...(sections && base ? { headers: { 'X-Litryn-Base': base.publication } } : {}),
    });
    const headers = response.headers;
    let checked;
    try {
        if (!response.ok || response.url !== url || !response.body)
            throw Error('Invalid native publication envelope');
        checked = envelope({ headers }, identity, sections && !!base);
    } catch (error) {
        await response.body?.cancel();
        throw error;
    }
    const { wire } = checked,
        payload = new Uint8Array(wire),
        reader = response.body.getReader();
    let offset = 0;
    try {
        for (;;) {
            const { done, value } = await reader.read();
            if (done) break;
            if (!value.length || value.length > wire - offset)
                throw Error('Native publication length exceeded');
            payload.set(value, offset);
            offset += value.length;
        }
    } finally {
        await reader.cancel();
        reader.releaseLock();
    }
    if (offset !== wire) throw Error('Truncated native publication');
    return { headers, payload, ...checked };
}

const DELTA_TYPE = 'application/vnd.litryn.sections-delta-v1';

// A carried update serves when it is complete sections, or a delta against the base given.
function fits(update: CarriedUpdate, base?: { publication: string }) {
    if (update.headers.get('Content-Type') !== DELTA_TYPE) return true;
    const bytes = update.bytes;
    return (
        !!base &&
        bytes.length >= 16 &&
        String(new DataView(bytes.buffer, bytes.byteOffset, 16).getBigUint64(8)) ===
            base.publication
    );
}

// An update's headers checked against the publication asked for: its complete length and
// digest, whether it is a delta, and the bytes it carries (all of them, when they are given).
// Anything else refuses.
function envelope(
    { headers, bytes }: { headers: Headers; bytes?: Uint8Array },
    identity: PublicationIdentity,
    deltaAllowed: boolean,
) {
    const length = Number(headers.get('X-Litryn-Artifact-Length')),
        hash = headers.get('X-Litryn-Artifact-Sha256'),
        delta = deltaAllowed && headers.get('Content-Type') === DELTA_TYPE,
        wire = delta ? Number(headers.get('X-Litryn-Transfer-Length')) : length;
    if (
        headers.get('X-Litryn-Document') !== identity.document ||
        headers.get('X-Litryn-Revision') !== identity.revision ||
        headers.get('X-Litryn-Publication') !== identity.publication ||
        (identity.generation !== undefined &&
            headers.get('X-Litryn-Generation') !== identity.generation) ||
        !Number.isSafeInteger(length) ||
        length <= 0 ||
        length > publicationLimit ||
        !hash ||
        !/^[a-f0-9]{64}$/.test(hash) ||
        !Number.isSafeInteger(wire) ||
        wire <= 0 ||
        wire > publicationLimit
    )
        throw Error('Invalid native publication envelope');
    if (bytes && bytes.length !== wire) throw Error('Truncated native publication');
    return { length, hash, delta, wire };
}
// A directory entry's length, its second u64, read as two words: thousands of entries a publication
// are read twice, and a BigInt each cost more than the rest of their reading. A length past the safe
// integers loses nothing here: the directory's sum is checked against the sections' length.
const unitLength = (view: DataView, entry: number) =>
    view.getUint32(entry + 8) * 4294967296 + view.getUint32(entry + 12);
const hex = (digest: ArrayBuffer) =>
    [...new Uint8Array(digest)].map((x) => x.toString(16).padStart(2, '0')).join('');
// SHA-256 of no bytes: most units of a large publication are empty.
const emptyDigest = new Uint8Array(
    'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855'
        .match(/../g)!
        .map((x) => parseInt(x, 16)),
);
// Units below smallUnit are hashed here at once, up to syncBytes a publication; WebCrypto's
// per-call round trip (about half a millisecond) cost a 550-page keystroke 560 ms over its
// thousand small units that arrived. Past syncBytes (a cold load, where nearly every unit
// arrives) WebCrypto's threads are faster than this one.
const smallUnit = 65536,
    syncBytes = 4 << 20;
// The artifact digest is SHA-256 of the header, directory and each unit's SHA-256
// (host/sections.mjs). A unit copied from the verified base keeps its digest, so only
// bytes that arrived are hashed. Returns the digest input and the digests by unit start.
async function verifiedUnits(
    bytes: SectionBytes,
    copies?: [number, number, number][],
    baseUnits?: Map<number, Uint8Array>,
) {
    if (bytes.length < 48) throw Error('Invalid native sections');
    const header = sectionSlice(bytes, 0, 48),
        directory = Number(
            new DataView(header.buffer, header.byteOffset, header.byteLength).getBigUint64(40),
        );
    if (directory % 16 || directory > bytes.length - 48) throw Error('Invalid native sections');
    const end = bytes.length - directory,
        entries = sectionSlice(bytes, end, bytes.length),
        view = new DataView(entries.buffer, entries.byteOffset, entries.byteLength),
        digests = new Map<number, Uint8Array>(),
        root = new Uint8Array(48 + directory + (directory / 16) * 32);
    root.set(header);
    root.set(entries, 48);
    // The units' digests in directory order: a copied unit keeps its base digest, an empty one has
    // the empty input's, and the units that arrived are hashed together rather than one at a time
    // (a keystroke's sections hold hundreds of units, most of them copied or empty).
    const pending: Promise<void>[] = [];
    let at = 48,
        write = 48 + directory,
        copy = 0,
        synchronous = 0;
    for (let i = 0; i < directory; i += 16) {
        const length = unitLength(view, i);
        if (length > end - at) throw Error('Invalid native directory');
        // A unit wholly inside a copy was that copy's base unit at the same distance; an empty
        // unit shares its start with the next one and is simply hashed.
        while (copies && copy < copies.length && copies[copy][0] + copies[copy][2] <= at) copy++;
        const c = copies?.[copy],
            from =
                length && c && c[0] <= at && at + length <= c[0] + c[2]
                    ? c[1] + (at - c[0])
                    : undefined,
            kept = from === undefined ? undefined : baseUnits?.get(from),
            start = at,
            slot = write;
        if (kept) {
            digests.set(start, kept);
            root.set(kept, slot);
        } else if (!length) root.set(emptyDigest, slot);
        else if (length < smallUnit && synchronous + length <= syncBytes) {
            synchronous += length;
            const digest = sha256(sectionSlice(bytes, start, start + length));
            digests.set(start, digest);
            root.set(digest, slot);
        } else
            pending.push(
                crypto.subtle
                    .digest('SHA-256', sectionSlice(bytes, start, start + length) as BufferSource)
                    .then((value) => {
                        const digest = new Uint8Array(value);
                        digests.set(start, digest);
                        root.set(digest, slot);
                    }),
            );
        write += 32;
        at += length;
    }
    if (at !== end) throw Error('Incomplete native directory');
    await Promise.all(pending);
    return { root, digests };
}
// A body unit as its key (its digest) and text: a page's paint is one unit, so the page reader
// takes an unchanged page by its key without reading or joining its text.
type BodyUnit = { key: string; text: string };
export type PublicationSections = {
    version: 1;
    // The body as one text; with digests it is joined from bodyUnits only when read.
    body: string;
    bodyUnits?: BodyUnit[];
    // The snapshot as one text when its units carry no digests, else as its directory's units in
    // order (`unit`: a producer unit, one whole JSON value with its separating comma).
    snapshot?: string;
    snapshotParts?: { text: string; unit: boolean }[];
    packetLength: number;
    packet?: Uint8Array; // The packed packet in one view, when the units have no digests.
    completeBytes: number;
    sections: SectionBytes; // The complete verified sections: the next update's base.
    units?: Map<number, Uint8Array>; // Their unit digests by start.
    // Decoded text of body units by digest: a later publication decodes only new units.
    decoded?: Map<string, string>;
    // Packed packet units, with digest keys the reader uses to keep decoded pages.
    packetUnits?: { key: string; bytes: Uint8Array }[];
};
// A unit's key is its digest as a string. A unit a delta copied keeps its base unit's digest, the
// same array, so its key is made once, when the unit first arrives, not again for every
// publication that keeps it (a keystroke's sections hold thousands of units).
const keys = new WeakMap<Uint8Array, string>();
const keyOf = (digest: Uint8Array) => {
    let key = keys.get(digest);
    if (key === undefined) {
        key = String.fromCharCode.apply(null, digest as unknown as number[]);
        keys.set(digest, key);
    }
    return key;
};
export function decodePublicationSections(
    input: Uint8Array | SectionBytes,
    digests?: Map<number, Uint8Array>,
    previous?: Map<string, string>,
): PublicationSections {
    const bytes = input instanceof Uint8Array ? sectionBytes(input) : input;
    if (bytes.length < 48 || bytes.length > publicationLimit)
        throw Error('Invalid native sections');
    const header = sectionSlice(bytes, 0, 48);
    if (new TextDecoder().decode(header.subarray(0, 8)) !== 'LITRYNU2')
        throw Error('Invalid native sections');
    const view = new DataView(header.buffer, header.byteOffset, header.byteLength);
    const lengths = [8, 16, 24, 32, 40].map((at) => {
        const n = view.getBigUint64(at);
        if (n > BigInt(publicationLimit)) throw Error('Native section limit');
        return Number(n);
    });
    const [body, snapshot, packet, completeBytes, directory] = lengths;
    if (
        !body ||
        !snapshot ||
        !packet ||
        directory % 16 ||
        body > bytes.length - 48 ||
        snapshot > bytes.length - 48 - body ||
        directory > bytes.length - 48 - body - snapshot ||
        packet !== bytes.length - 48 - body - snapshot - directory ||
        completeBytes < body + snapshot + packet ||
        completeBytes > publicationLimit - 48
    )
        throw Error('Contradictory native sections');
    const decoder = new TextDecoder('utf-8', { fatal: true });
    const packetAt = 48 + body + snapshot,
        end = bytes.length - directory,
        entries = sectionSlice(bytes, end, bytes.length),
        entry = new DataView(entries.buffer, entries.byteOffset, entries.byteLength);
    let bodyText = '',
        bodyUnits: BodyUnit[] | undefined,
        snapshotText = '',
        decoded: Map<string, string> | undefined,
        packetUnits: PublicationSections['packetUnits'],
        snapshotParts: PublicationSections['snapshotParts'];
    if (digests) {
        // Whole units in the same directory: a unit never splits a UTF-8 sequence, since
        // its boundaries are the producer's own element and JSON value boundaries.
        decoded = new Map();
        packetUnits = [];
        snapshotParts = [];
        bodyUnits = [];
        let at = 48;
        for (let i = 0; i < directory; i += 16) {
            const length = unitLength(entry, i),
                digest = length ? digests.get(at) : undefined;
            // An empty unit shares its start with the next one: its kind says whose it is.
            if (length ? at < packetAt : entries[i + 7] !== 2) {
                const key = digest && keyOf(digest),
                    text =
                        (key && previous?.get(key)) ??
                        decoder.decode(sectionSlice(bytes, at, at + length));
                if (key) decoded.set(key, text);
                if (at < 48 + body) bodyUnits.push({ key: key ?? '', text });
                else if (length) snapshotParts.push({ text, unit: entries[i + 7] === 3 });
            } else {
                // Every packet unit, an empty one too (a publication without components has an
                // empty components unit): the reader takes the units as the packet lays them out.
                // An empty unit has no digest of its own; its bytes, none, are all one key.
                if (length && !digest) throw Error('Native packet unit without digest');
                packetUnits.push({
                    key: digest ? keyOf(digest) : '',
                    bytes: sectionSlice(bytes, at, at + length),
                });
            }
            at += length;
        }
        if (at !== end) throw Error('Incomplete native directory');
    } else {
        bodyText = decoder.decode(sectionSlice(bytes, 48, 48 + body));
        snapshotText = decoder.decode(sectionSlice(bytes, 48 + body, packetAt));
    }
    const result: PublicationSections = {
        version: 1,
        body: bodyText,
        ...(snapshotParts ? { snapshotParts } : { snapshot: snapshotText }),
        packetLength: packet,
        completeBytes,
        sections: bytes,
        ...(digests
            ? { units: digests, decoded, packetUnits }
            : { packet: sectionSlice(bytes, packetAt, end) }),
    };
    if (bodyUnits) {
        const units = bodyUnits;
        result.bodyUnits = units;
        // Not a spread or copy target: reading it joins the units.
        Object.defineProperty(result, 'body', {
            get: () => (bodyText ||= units.map((u) => u.text).join('')),
            enumerable: false,
        });
    }
    return result;
}

// SHA-256 (FIPS 180-4) in plain JavaScript, synchronous. WebCrypto's digest costs a round trip to
// another thread per call, which dominates for the many small units a publication's sections
// carry: those are hashed here, large ones by WebCrypto. tests/editor_sections.mjs compares it
// with Node's crypto.
const K = new Uint32Array([
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
]);
const W = new Uint32Array(64);

function blocks(h: Uint32Array, data: Uint8Array, at: number, end: number) {
    for (; at < end; at += 64) {
        for (let i = 0; i < 16; i++) {
            const p = at + i * 4;
            W[i] = (data[p] << 24) | (data[p + 1] << 16) | (data[p + 2] << 8) | data[p + 3];
        }
        for (let i = 16; i < 64; i++) {
            const a = W[i - 15],
                b = W[i - 2];
            const s0 = ((a >>> 7) | (a << 25)) ^ ((a >>> 18) | (a << 14)) ^ (a >>> 3);
            const s1 = ((b >>> 17) | (b << 15)) ^ ((b >>> 19) | (b << 13)) ^ (b >>> 10);
            W[i] = (W[i - 16] + s0 + W[i - 7] + s1) | 0;
        }
        let a = h[0],
            b = h[1],
            c = h[2],
            d = h[3],
            e = h[4],
            f = h[5],
            g = h[6],
            k = h[7];
        for (let i = 0; i < 64; i++) {
            const S1 = ((e >>> 6) | (e << 26)) ^ ((e >>> 11) | (e << 21)) ^ ((e >>> 25) | (e << 7));
            const t1 = (k + S1 + ((e & f) ^ (~e & g)) + K[i] + W[i]) | 0;
            const S0 =
                ((a >>> 2) | (a << 30)) ^ ((a >>> 13) | (a << 19)) ^ ((a >>> 22) | (a << 10));
            const t2 = (S0 + ((a & b) ^ (a & c) ^ (b & c))) | 0;
            k = g;
            g = f;
            f = e;
            e = (d + t1) | 0;
            d = c;
            c = b;
            b = a;
            a = (t1 + t2) | 0;
        }
        h[0] = (h[0] + a) | 0;
        h[1] = (h[1] + b) | 0;
        h[2] = (h[2] + c) | 0;
        h[3] = (h[3] + d) | 0;
        h[4] = (h[4] + e) | 0;
        h[5] = (h[5] + f) | 0;
        h[6] = (h[6] + g) | 0;
        h[7] = (h[7] + k) | 0;
    }
}

export function sha256(data: Uint8Array): Uint8Array {
    const h = new Uint32Array([
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab,
        0x5be0cd19,
    ]);
    const whole = data.length - (data.length % 64);
    blocks(h, data, 0, whole);
    // The rest, the 0x80 marker, zeros and the bit length: one or two blocks.
    const tail = new Uint8Array(data.length % 64 < 56 ? 64 : 128);
    tail.set(data.subarray(whole));
    tail[data.length % 64] = 0x80;
    const bits = data.length * 8;
    const view = new DataView(tail.buffer);
    view.setUint32(tail.length - 8, Math.floor(bits / 4294967296));
    view.setUint32(tail.length - 4, bits >>> 0);
    blocks(h, tail, 0, tail.length);
    const out = new Uint8Array(32);
    const o = new DataView(out.buffer);
    for (let i = 0; i < 8; i++) o.setUint32(i * 4, h[i]);
    return out;
}
