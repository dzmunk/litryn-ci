// A reply's source bytes and projection as pieces (EDITOR_APP "Source replacements"): a reply
// that replaces a range of the last one's source keeps that source's pieces outside the range, as
// views, and adds its own middle, so a keystroke allocates its changed middle, not a new megabyte
// source and projection. A source is joined only when read whole (a reply sent whole, a saved or
// captured file); the pieces it is read from then become that one piece.
// The host supplies Buffer and the page Uint8Array. Keep each side's byte
// type, without loading a Buffer implementation into the page.
function joinBytes(parts, length) {
    const bytes = new Uint8Array(length);
    let at = 0;
    for (const part of parts) {
        bytes.set(part, at);
        at += part.length;
    }
    return bytes;
}
const cutBytes = (piece, from, to) => piece.subarray(from, to);
const TEXT = {
    cut: (piece, from, to) => piece.slice(from, to),
    // One flat string, as a later slice of it must be.
    join: (parts) => parts.join(''),
    empty: '',
};
// Runs of pieces below SMALL merge, once a source holds more than MOST pieces; past MOST after
// that it is joined whole.
const SMALL = 4096,
    MOST = 64;

export class Pieces {
    #kind;
    #parts;
    #length;
    constructor(kind, parts, length) {
        this.#kind = kind;
        this.#parts = parts;
        this.#length = length;
    }
    /** Bytes (a Uint8Array) as one piece. */
    static bytes(whole) {
        const kind = {
            cut: cutBytes,
            join: whole.constructor.concat ?? joinBytes,
            empty: whole.constructor.from([]),
        };
        return new Pieces(kind, whole.length ? [whole] : [], whole.length);
    }
    /** A string as one piece. */
    static text(whole) {
        return new Pieces(TEXT, whole.length ? [whole] : [], whole.length);
    }
    get length() {
        return this.#length;
    }
    /** The pieces held (a test's measure of what a replacement allocated). */
    get count() {
        return this.#parts.length;
    }
    /** The whole source, joined once. */
    whole() {
        const kind = this.#kind;
        if (this.#parts.length === 0) return kind.empty;
        if (this.#parts.length > 1) this.#parts = [kind.join(this.#parts, this.#length)];
        return this.#parts[0];
    }
    /** The range `from`-`to`: a view or slice of one piece, else those of each piece joined. */
    slice(from, to) {
        const kind = this.#kind,
            out = [];
        let at = 0;
        for (const piece of this.#parts) {
            const start = at,
                end = (at += piece.length);
            if (end <= from) continue;
            if (start >= to) break;
            out.push(
                kind.cut(piece, Math.max(0, from - start), Math.min(piece.length, to - start)),
            );
        }
        return out.length === 1 ? out[0] : out.length ? kind.join(out, to - from) : kind.empty;
    }
    /** These pieces with `from`-`to` replaced by `middle`, which the new pieces hold as given. */
    replace(from, to, middle) {
        if (from === to && !middle.length) return this;
        const kind = this.#kind,
            out = [];
        let at = 0,
            placed = false;
        const place = () => {
            if (!placed && middle.length) out.push(middle);
            placed = true;
        };
        for (const piece of this.#parts) {
            const start = at,
                end = (at += piece.length);
            if (end <= from) {
                out.push(piece);
                continue;
            }
            if (start >= to) {
                place();
                out.push(piece);
                continue;
            }
            if (start < from) out.push(kind.cut(piece, 0, from - start));
            place();
            if (end > to) out.push(kind.cut(piece, to - start, piece.length));
        }
        place();
        return new Pieces(kind, compact(kind, out), this.#length - (to - from) + middle.length);
    }
}

function compact(kind, parts) {
    if (parts.length <= MOST) return parts;
    const out = [];
    let run = [],
        runLength = 0;
    const flush = () => {
        if (run.length) out.push(run.length === 1 ? run[0] : kind.join(run, runLength));
        run = [];
        runLength = 0;
    };
    for (const piece of parts) {
        if (piece.length < SMALL) {
            run.push(piece);
            runLength += piece.length;
        } else {
            flush();
            out.push(piece);
        }
    }
    flush();
    if (out.length <= MOST) return out;
    const length = out.reduce((n, piece) => n + piece.length, 0);
    return [kind.join(out, length)];
}
