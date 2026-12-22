// Checked complete-publication transfer. This grants no source or edit authority.
import { cancelRead, readWithDeadline } from './deadline.ts';
import type { CarriedUpdate } from './exchange.ts';
import {
    applySectionsDelta,
    publicationLimit,
    sectionBytes,
    type SectionBytes,
} from './section_bytes.ts';
import { decodePublicationSections, verifiedUnits, type SectionUnits } from './section_units.ts';
export { publicationLimit, type SectionBytes } from './section_bytes.ts';
export {
    decodePublicationSections,
    verifiedUnits,
    type PublicationSections,
    type SectionUnits,
} from './section_units.ts';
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
    // Work counters: the sections' units, and the units and bytes that arrived (hashed and decoded
    // here; every other unit was taken from the base by run).
    units?: number;
    arrivedUnits?: number;
    sharedEntries?: number;
    arrivedBytes?: number;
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
    base?: { publication: string; sections: SectionBytes; units?: SectionUnits },
    // Given the complete sections once verified, even when the installation was cancelled while
    // they drained: they can be the next update's base.
    verified?: (complete: { sections: SectionBytes; units: SectionUnits }) => void,
    // The update a command's exchange carried for this publication: taken instead of asking
    // `url` when it is against the base given (or complete), else asked for.
    carried?: Promise<CarriedUpdate | null>,
) {
    const started = performance.now();
    signal.throwIfAborted();
    const update = sections && carried ? await carried : null;
    const { headers, payload, length, hash, delta, wire } =
        update && fits(update, base)
            ? carriedPayload(update, identity, !!base)
            : await fetched(url, identity, fetcher, sections, base);
    const headed = performance.now();
    if (!(sections && verified)) signal.throwIfAborted();
    const read = performance.now();
    const reconstructed = delta ? applySectionsDelta(base!, payload, length) : null,
        bytes = reconstructed ? reconstructed.sections : sectionBytes(payload);
    const received = performance.now();
    const units = sections
        ? await verifiedUnits(bytes, reconstructed?.copies, reconstructed ? base?.units : undefined)
        : null;
    const digest = hex(
        await crypto.subtle.digest('SHA-256', (units ? units.root : payload) as BufferSource),
    );
    if (digest !== hash) throw Error('Native publication digest mismatch');
    const checked = performance.now();
    if (sections && !delta && headers.get('Content-Type') !== 'application/vnd.litryn.sections-v1')
        throw Error('Invalid native sections content type');
    if (units) verified?.({ sections: bytes, units: units.units });
    signal.throwIfAborted();
    const html = sections
        ? decodePublicationSections(bytes, units!.units, base?.units, !reconstructed?.moved)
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
        ...unitWork(units?.units),
        serverTiming: (headers.get('Server-Timing') ?? '').slice(0, 256),
    });
    return html;
}

function unitWork(units?: Awaited<ReturnType<typeof verifiedUnits>>['units']) {
    return units
        ? {
              units: units.count,
              arrivedUnits: units.arrivedUnits,
              sharedEntries: units.sharedEntries,
              arrivedBytes: units.arrived,
          }
        : {};
}

function carriedPayload(update: CarriedUpdate, identity: PublicationIdentity, hasBase: boolean) {
    return {
        headers: update.headers,
        payload: update.bytes,
        ...envelope(update, identity, hasBase),
    };
}

// The publication asked of `url`: its headers checked, and its bytes. Cancellation retires
// installation authority immediately. Let the bounded immutable transfer drain: aborting a
// service-worker fetch produces browser-level interception errors for ordinary superseded
// publications. The installation owner bounds draining transfers (core/publication_install.ts).
// An independent deadline still refuses an unresponsive transport.
function fetched(
    url: string,
    identity: PublicationIdentity,
    fetcher: typeof fetch,
    sections: boolean,
    base?: { publication: string },
) {
    return readWithDeadline(15000, async (signal) => {
        const response = await fetcher(url, {
            signal,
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
            cancelRead(response.body);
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
        } catch (error) {
            cancelRead(reader);
            throw error;
        } finally {
            reader.releaseLock();
        }
        if (offset !== wire) throw Error('Truncated native publication');
        return { headers, payload, ...checked };
    });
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
const hex = (digest: ArrayBuffer) =>
    [...new Uint8Array(digest)].map((x) => x.toString(16).padStart(2, '0')).join('');
