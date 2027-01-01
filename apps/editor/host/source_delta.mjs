// A reply's source as one replacement of a source the page already holds (PUBLISHING
// "Update transport"). Every command and render reply carries the whole
// source twice, as base64 bytes and as its projection, and its problems; on a 100-page story that
// is over a megabyte encoded, sent and parsed per reply. The page names the source it holds, by
// this host's instance, document and revision and the number of its list of problems; when this
// host still has those bytes, the reply carries the bytes and the projection that differ between
// them instead, and of the problems what changed. Anything else is whole.
import { Buffer } from 'buffer';

// A decoded worker reply's source bytes and projection, as pieces (source_pieces.mjs) its
// `source` and `projection` join when read: a symbol, so a snapshot's copy keeps it and JSON
// leaves it out.
export const SOURCE_PIECES = Symbol('litryn source pieces');
// What a worker reply's source replaced of the reply before it (EDITOR_APP "Source
// replacements"): `base`, that reply's source byte pieces, its byte range `from`-`to` and UTF-16
// range `projectionFrom`-`projectionTo` with its projection's length; and what it `told` of that
// reply's `problems` (problem_list.mjs). A page holding exactly that base receives the same
// replacement, so no reply compares the sources.
export const SOURCE_CHANGE = Symbol('litryn source change');
// Sources this host remembers, an edit's and its render's at each revision: the page names the
// newest it holds, and a request overtaken by a later reply still names one of these.
const REMEMBERED = 8;

const encode = (bytes) =>
    typeof bytes.toBase64 === 'function'
        ? bytes.toBase64()
        : Buffer.from(bytes.buffer, bytes.byteOffset, bytes.length).toString('base64');
// A reply's `source`, its bytes in base64, encoded when first read and once per source: a reply
// sent as a delta never reads it, and replies that keep a source share its pieces.
const encoded = new WeakMap();
export function encodedSource(pieces) {
    let text = encoded.get(pieces);
    if (text === undefined) encoded.set(pieces, (text = encode(pieces.whole())));
    return text;
}
// A copy of a reply that leaves its accessors unread, as a spread would not.
export const copyReply = (reply) =>
    Object.defineProperties({}, Object.getOwnPropertyDescriptors(reply));

function sharedEnds(a, b, at) {
    const limit = Math.min(a.length, b.length);
    let start = 0;
    while (start < limit && at(a, start) === at(b, start)) start++;
    let end = 0;
    while (end < limit - start && at(a, a.length - 1 - end) === at(b, b.length - 1 - end)) end++;
    return { start, end };
}
const byte = (bytes, i) => bytes[i];
const unit = (text, i) => text.charCodeAt(i);

// Of two atom lists (three numbers each), how many atoms they share at the start and, each moved
// by the change in units and bytes, at the end.
function sharedAtoms(was, now, units, length) {
    const limit = Math.min(was.length, now.length) / 3;
    let start = 0;
    while (
        start < limit &&
        was[3 * start] === now[3 * start] &&
        was[3 * start + 1] === now[3 * start + 1] &&
        was[3 * start + 2] === now[3 * start + 2]
    )
        start++;
    let end = 0;
    while (end < limit - start) {
        const a = was.length - 3 * (end + 1),
            b = now.length - 3 * (end + 1);
        if (
            was[a] + units !== now[b] ||
            was[a + 1] + length !== now[b + 1] ||
            was[a + 2] !== now[b + 2]
        )
            break;
        end++;
    }
    return { start, end };
}

// `whole` is the same-build control (`LITRYN_SOURCE_DELTA=off` on the native host): every reply
// carries its whole source.
export function createSourceDeltas({ whole = false, instance = crypto.randomUUID() } = {}) {
    const remembered = [];
    // Each list of problems by the number it was first sent as.
    const lists = new WeakMap();
    let listed = 0;
    const numbered = (problems) => {
        if (!lists.has(problems)) lists.set(problems, ++listed);
        return lists.get(problems);
    };
    return {
        // The JSON-ready reply: `snapshot` itself, or a copy whose source and projection are
        // replacements of the source `base` names, and whose problems are the changes since.
        reply(snapshot, base) {
            const source = snapshot?.[SOURCE_PIECES];
            if (!source) return snapshot;
            const { bytes, projection, atoms, problems } = source;
            const { document, revision } = snapshot;
            const name = `${instance}/${document}/${revision}/${numbered(problems)}`;
            const held = remembered.find((r) => r.name === base);
            // The pieces are the reply's own and never written: held by reference.
            if (!remembered.some((r) => r.name === name)) {
                remembered.push({ name, document, bytes, projection, atoms, problems });
                if (remembered.length > REMEMBERED) remembered.shift();
            }
            const reply = copyReply(snapshot);
            reply.sourceName = name;
            if (whole || !held || held.document !== document) return reply;
            // The worker's own replacement when the page holds the source it replaced, else the
            // ends the two sources share.
            const change = snapshot[SOURCE_CHANGE],
                stated =
                    change?.base === held.bytes &&
                    change.projectionLength === held.projection.length;
            const b = stated
                    ? { start: change.from, end: held.bytes.length - change.to }
                    : sharedEnds(held.bytes.whole(), bytes.whole(), byte),
                p = stated
                    ? {
                          start: change.projectionFrom,
                          end: held.projection.length - change.projectionTo,
                      }
                    : sharedEnds(held.projection.whole(), projection.whole(), unit);
            delete reply.source;
            delete reply.projection;
            delete reply.atoms;
            // Changes are told against the very list they were found in and its source.
            const same = bytes === held.bytes && problems === held.problems;
            if (same || (stated && change.problems === held.problems)) {
                delete reply.problems;
                if (!same && change.told.changes.length) reply.problemChanges = change.told;
            }
            const a = sharedAtoms(
                held.atoms,
                atoms,
                projection.length - held.projection.length,
                bytes.length - held.bytes.length,
            );
            reply.sourceDelta = {
                atomsKeptStart: a.start,
                atomsKeptEnd: a.end,
                atoms: atoms.slice(3 * a.start, atoms.length - 3 * a.end),
                base: held.name,
                from: b.start,
                to: held.bytes.length - b.end,
                bytes: encode(bytes.slice(b.start, bytes.length - b.end)),
                length: bytes.length,
                projectionFrom: p.start,
                projectionTo: held.projection.length - p.end,
                projection: projection.slice(p.start, projection.length - p.end),
                projectionLength: projection.length,
            };
            return reply;
        },
    };
}
