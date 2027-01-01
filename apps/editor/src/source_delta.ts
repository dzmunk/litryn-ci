// The page's side of the source delta (host/source_delta.mjs): a reply carrying only what changed
// of the source the page holds reuses its pieces (PUBLISHING "Update transport").
import { Text } from '@codemirror/state';
import {
    changedProblems,
    movedProblems,
    type ProblemChanges,
    type ToldProblem,
} from '../host/problem_list.mjs';
import { Pieces } from '../host/source_pieces.mjs';
import { type HeldText, parseSnapshot, type Problem, type Snapshot } from './protocol.ts';

// The source of the newest reply, which the next request names so its reply can carry only what
// changed (host/source_delta.mjs): the bytes, their text and what is wrong with them.
export type HeldSource = {
    name: string;
    bytes: Pieces<Uint8Array>;
    shown: ShownText;
    atoms: number[];
    problems: readonly Problem[];
};
/** A source's text as the tree the Source pane holds it in: of two that share parts, only the rest
 * is compared. */
type ShownText = { text: Text };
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
    const shift = units - base.shown.text.length,
        moved = length - base.bytes.length;
    const kept = base.atoms.slice(base.atoms.length - 3 * (end as number));
    for (let i = 0; i < kept.length; i += 3) {
        kept[i] += shift;
        kept[i + 1] += moved;
    }
    return [...base.atoms.slice(0, 3 * (start as number)), ...(atoms as number[]), ...kept];
}

let keys = 0;
/** `problems` told for the first time, each with a key of its own. */
const keyed = (problems: readonly ToldProblem[]): Problem[] =>
    problems.map((problem) => ({ ...problem, key: ++keys }));

/** The problems of a reply that carries what changed: those of the base, moved with what `delta`
 * replaces, `put` bytes with it, and the changes made in them. */
function heldProblems(
    delta: Record<string, unknown>,
    base: HeldSource,
    put: number,
    changes: ProblemChanges | undefined,
) {
    const moved = movedProblems(
        base.problems,
        { from: delta.from as number, to: delta.to as number, inserted: put },
        {
            from: delta.projectionFrom as number,
            to: delta.projectionTo as number,
            inserted: (delta.projection as string).length,
        },
    );
    return changes
        ? changedProblems(moved, { changes: changes.changes, added: keyed(changes.added) })
        : moved;
}

// Source atom boxes read only their own bytes. Keep the same pieces as the
// transport. A whole, unnamed snapshot has just its base64 until first use.
const sources = new WeakMap<Snapshot, Pieces<Uint8Array>>();
export function snapshotRange(snapshot: Snapshot, from: number, length: number) {
    let bytes = sources.get(snapshot);
    if (!bytes) {
        bytes = Pieces.bytes(fromBase64(snapshot.source));
        sources.set(snapshot, bytes);
    }
    // Never hand the caller a mutable view into a retained source.
    return bytes.slice(from, from + length).slice();
}

const linesOf = (text: string) => Text.of(text.split('\n'));
const texts = new WeakMap<Snapshot, ShownText>();
function shownText(snapshot: Snapshot) {
    let shown = texts.get(snapshot);
    if (!shown) texts.set(snapshot, (shown = { text: linesOf(snapshot.projection) }));
    return shown;
}
/** The snapshot's projection. */
export const snapshotText = (snapshot: Snapshot) => shownText(snapshot).text;
/** Whether `text` is the snapshot's projection; then it is kept as that, so that what an edit makes
 * of either shares all it leaves alone with the other. */
export function showsText(snapshot: Snapshot, text: Text) {
    const shown = shownText(snapshot);
    if (!shown.text.eq(text)) return false;
    shown.text = text;
    return true;
}

// A render often keeps the command's exact byte pieces. Encode them once on
// demand, without holding the previous reply or the rest of the delta.
const encoded = new WeakMap<Pieces<Uint8Array>, string>();
function encodedBytes(bytes: Pieces<Uint8Array>) {
    let text = encoded.get(bytes);
    if (text === undefined) encoded.set(bytes, (text = toBase64(bytes.whole())));
    return text;
}

/** A source held in parts, each of its strings written where it is asked for. */
function heldText(bytes: Pieces<Uint8Array>, { text }: ShownText): HeldText {
    let projection: string | undefined;
    return {
        source: () => encodedBytes(bytes),
        projection: () => (projection ??= text.toString()),
        units: text.length,
    };
}

/** The base's text with what the delta puts in its place; the base's own where it puts nothing. */
function replacedText(delta: Record<string, unknown>, { shown }: HeldSource): ShownText {
    const from = delta.projectionFrom as number,
        to = delta.projectionTo as number,
        put = delta.projection as string;
    return from === to && !put ? shown : { text: shown.text.replace(from, to, linesOf(put)) };
}

/** The reply with its exact source and projection, and the source to hold for the next request. */
export function withSource(item: Record<string, unknown>, base: HeldSource | null) {
    const delta = item.sourceDelta as Record<string, unknown> | undefined;
    let bytes: Pieces<Uint8Array> | null = null,
        shown: ShownText | null = null;
    if (delta !== undefined) {
        if (!base || delta.base !== base.name) throw Error('Source delta against an unknown base');
        const { from, to, length, projectionFrom, projectionTo, projectionLength } = delta;
        if (
            !count(to, base.bytes.length) ||
            !count(from, to as number) ||
            !count(projectionTo, base.shown.text.length) ||
            !count(projectionFrom, projectionTo as number) ||
            typeof delta.bytes !== 'string' ||
            typeof delta.projection !== 'string'
        )
            throw Error('Invalid source delta');
        const put = fromBase64(delta.bytes);
        bytes = base.bytes.replace(from as number, to as number, put);
        shown = replacedText(delta, base);
        if (bytes.length !== length || shown.text.length !== projectionLength)
            throw Error('Source delta length mismatch');
        item.atoms = replacedAtoms(delta, base, bytes.length, shown.text.length);
        const told = item.problemChanges as ProblemChanges | undefined;
        item.problems = item.problems
            ? keyed(item.problems as ToldProblem[])
            : heldProblems(delta, base, put.length, told);
        delete item.sourceDelta;
        delete item.problemChanges;
    } else item.problems = keyed((item.problems as ToldProblem[] | undefined) ?? []);
    const snapshot = parseSnapshot(item, bytes && shown ? heldText(bytes, shown) : undefined);
    if (shown) texts.set(snapshot, shown);
    const name = item.sourceName;
    if (!bytes && typeof name !== 'string') return { snapshot, held: null };
    if (!bytes) {
        bytes = Pieces.bytes(fromBase64(snapshot.source));
        encoded.set(bytes, snapshot.source);
    }
    sources.set(snapshot, bytes);
    const held =
        typeof name === 'string'
            ? {
                  name,
                  bytes,
                  shown: shownText(snapshot),
                  atoms: snapshot.atoms,
                  problems: snapshot.problems,
              }
            : null;
    return { snapshot, held };
}
