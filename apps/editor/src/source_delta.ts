// The page's side of the source delta (host/source_delta.mjs): a reply carrying only what changed
// of the source the page holds is rebuilt whole before it is read (PUBLISHING "Update transport").
import { parseSnapshot } from './protocol';

// The source of the newest reply, which the next request names so its reply can carry only what
// changed (host/source_delta.mjs): the bytes and their projection.
export type HeldSource = { name: string; bytes: Uint8Array; projection: string; atoms: number[] };
type Base64Bytes = { toBase64?: () => string };
type Base64Codec = { fromBase64?: (text: string) => Uint8Array };

const fromBase64 = (text: string) =>
    (Uint8Array as Base64Codec).fromBase64?.(text) ??
    Uint8Array.from(atob(text), (c) => c.charCodeAt(0));
function toBase64(bytes: Uint8Array) {
    const own = (bytes as Base64Bytes).toBase64;
    if (own) return own.call(bytes);
    let text = '';
    for (let i = 0; i < bytes.length; i += 0x8000)
        text += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
    return btoa(text);
}
const count = (value: unknown, limit: number) =>
    Number.isSafeInteger(value) && (value as number) >= 0 && (value as number) <= limit;

/** The delta's atoms: those it carries, between the ones it keeps of the base's at the start and,
 * moved by the change in units and bytes, at the end (host/source_delta.mjs). */
function replacedAtoms(
    delta: Record<string, unknown>,
    base: HeldSource,
    length: number,
    units: number,
): number[] {
    const { atomsKeptStart: start, atomsKeptEnd: end, atoms } = delta;
    const held = base.atoms.length / 3;
    if (
        !count(start, held) ||
        !count(end, held - (start as number)) ||
        !Array.isArray(atoms) ||
        !atoms.every((n) => Number.isSafeInteger(n))
    )
        throw Error('Invalid source delta');
    const shift = units - base.projection.length,
        moved = length - base.bytes.length;
    const kept = base.atoms.slice(base.atoms.length - 3 * (end as number));
    for (let i = 0; i < kept.length; i += 3) {
        kept[i] += shift;
        kept[i + 1] += moved;
    }
    return [...base.atoms.slice(0, 3 * (start as number)), ...(atoms as number[]), ...kept];
}

/** The reply with its whole source and projection, and the source to hold for the next request. */
export function withSource(item: Record<string, unknown>, base: HeldSource | null) {
    const delta = item.sourceDelta as Record<string, unknown> | undefined;
    let bytes: Uint8Array | null = null;
    if (delta !== undefined) {
        if (!base || delta.base !== base.name) throw Error('Source delta against an unknown base');
        const { from, to, length, projectionFrom, projectionTo, projectionLength } = delta;
        if (
            !count(to, base.bytes.length) ||
            !count(from, to as number) ||
            !count(projectionTo, base.projection.length) ||
            !count(projectionFrom, projectionTo as number) ||
            typeof delta.bytes !== 'string' ||
            typeof delta.projection !== 'string'
        )
            throw Error('Invalid source delta');
        const middle = fromBase64(delta.bytes);
        bytes = new Uint8Array(
            (from as number) + middle.length + base.bytes.length - (to as number),
        );
        bytes.set(base.bytes.subarray(0, from as number));
        bytes.set(middle, from as number);
        bytes.set(base.bytes.subarray(to as number), (from as number) + middle.length);
        const projection =
            base.projection.slice(0, projectionFrom as number) +
            delta.projection +
            base.projection.slice(projectionTo as number);
        if (bytes.length !== length || projection.length !== projectionLength)
            throw Error('Source delta length mismatch');
        item.source = toBase64(bytes);
        item.projection = projection;
        item.atoms = replacedAtoms(delta, base, bytes.length, projection.length);
        delete item.sourceDelta;
    }
    const snapshot = parseSnapshot(item);
    const name = item.sourceName;
    const held =
        typeof name === 'string'
            ? {
                  name,
                  bytes: bytes ?? fromBase64(snapshot.source),
                  projection: snapshot.projection,
                  atoms: snapshot.atoms,
              }
            : null;
    return { snapshot, held };
}
