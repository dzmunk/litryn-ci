import { digest } from './digest.mjs';
import { base64Text, base64Decode as decodeBytes, base64Encode } from './project.mjs';
import { writeProjectEntries, encodeProject } from './project.mjs';
import { compareProjectProfile, projectLibraryPathAllowed } from './project.mjs';
import { projectProfile } from './project_profile.mjs';
import {
    VERSION,
    LIMIT,
    OP,
    COMPOSITION_FIELD,
    FRAME_FIELDS,
    PARAGRAPH_FIELDS,
    PARAGRAPH_OPTIONS,
    TEXT_PROPERTIES,
    TABLE_OPERATIONS,
    LEVELS_OF,
    INSERT_PLACES,
    REFERENCE_SHOWS,
    TREE_ACTIONS,
    TREE_FIELDS,
    EDGES,
    IMAGE_OPERATIONS,
    WRAPPERS,
    BREAKS,
    PAPERS,
    FORMATTED,
    POINTED,
} from './protocol_constants.mjs';
import { graphReads } from './graph_reads.mjs';
import { MOST_COLUMNS } from './publishing.mjs';
// Session metadata and request mapping shared by process and browser hosts.
// Source, history, command receipts and edit authority remain owned by C.
import { Buffer } from 'buffer';
import { shell, verifySections } from './sections.mjs';
import { encodeChanges } from './protocol.mjs';
import { SOURCE_PIECES, copyReply } from './source_delta.mjs';
import { compositionWireValue } from './composition_values.mjs';
// Canonical base64 text's bytes as a Buffer, which the protocol stream frames and copies: a
// browser's decoder gives a Uint8Array (project.mjs), viewed here without a copy.
const base64Decode = (text) => {
    const bytes = decodeBytes(text);
    return bytes && Buffer.from(bytes.buffer, bytes.byteOffset, bytes.byteLength);
};
// The numbered kinds a counter style selects, in protocol order (operation 84).
const COUNTED = ['heading', 'figure', 'list', 'table', 'footnote', 'endnote', 'equation'];
const UINT64 = (1n << 64n) - 1n;
const id = (value) => {
    if (typeof value !== 'string' || !/^\d{1,20}$/.test(value) || BigInt(value) > UINT64)
        throw Error('Invalid integer identity');
    return BigInt(value);
};
// Composition intentions name one settable source field; records are not values.
const COMPOSITION_RECORDS = ['word-spacing', 'glyph-scaling', 'letter-spacing', 'scoring'];
// A box inset's sides, each written alone (LANGUAGE §6).
const INSET_SIDES = ['inset-top', 'inset-right', 'inset-bottom', 'inset-left'];
const compositionField = (name) => {
    if (
        typeof name !== 'string' ||
        !Object.hasOwn(COMPOSITION_FIELD, name) ||
        COMPOSITION_RECORDS.includes(name)
    )
        return -1;
    return COMPOSITION_FIELD[name];
};
// A composition value word: two's complement, a range part's absolute signed value.
const compositionWord = (wire) => BigInt.asUintN(64, BigInt(wire));
// Fields written together, each [path, value] as a composition intention takes them: their
// (field, value word) pairs.
const compositionPairs = (pairs) => {
    if (!Array.isArray(pairs) || pairs.length > Object.keys(COMPOSITION_FIELD).length)
        throw Error('Invalid composition fields');
    const bytes = Buffer.alloc(16 * pairs.length);
    pairs.forEach((pair, i) => {
        const field = Array.isArray(pair) && pair.length === 2 ? compositionField(pair[0]) : -1,
            wire = field < 0 ? null : compositionWireValue(pair[0], pair[1]);
        if (wire === null) throw Error('Invalid composition fields');
        bytes.writeBigUInt64BE(BigInt(field), 16 * i);
        bytes.writeBigUInt64BE(compositionWord(wire), 16 * i + 8);
    });
    return bytes;
};
// The most matches one Find asks the places of: the most the find bar looks at.
const FIND_MATCHES = 10000;
// A `protrusion-amounts` list's entries (LANGUAGE §6), each its characters and a left and a
// right Ratio from 0% to 100% to 0.1% ('50%', '50.5%'), one or both: a u64 left and a u64 right in
// thousandths, 65535 for a side not set, then the characters as a wire name. None refuses.
const UNSET = 65535n;
const thousandths = (ratio) => {
    if (ratio === undefined) return UNSET;
    const m = typeof ratio === 'string' ? /^(\d{1,3})(?:\.(\d))?%$/.exec(ratio) : null;
    const t = m ? BigInt(m[1]) * 10n + BigInt(m[2] ?? '0') : -1n;
    if (t < 0n || t > 1000n) throw Error('Invalid protrusion amount');
    return t;
};
const amountEntries = (entries) => {
    if (!Array.isArray(entries) || !entries.length) throw Error('Invalid protrusion amounts');
    return Buffer.concat(
        entries.map((entry) => {
            const sides = Buffer.alloc(16);
            const left = thousandths(entry?.left),
                right = thousandths(entry?.right);
            if (
                (left === UNSET && right === UNSET) ||
                typeof entry.characters !== 'string' ||
                !entry.characters ||
                [...entry.characters].some((c) => c < ' ' || c === '\x7f')
            )
                throw Error('Invalid protrusion amounts');
            sides.writeBigUInt64BE(left);
            sides.writeBigUInt64BE(right, 8);
            return Buffer.concat([sides, wireName(entry.characters)]);
        }),
    );
};
// A name on the wire (EDITOR_APP "Names"): its byte length as a u64, then its UTF-8 bytes zero
// padded to a multiple of eight, however long.
export const wireName = (value) => {
    const bytes = Buffer.from(value, 'utf8');
    const out = Buffer.alloc(8 + Math.ceil(bytes.length / 8) * 8);
    out.writeBigUInt64BE(BigInt(bytes.length));
    bytes.copy(out, 8);
    return out;
};
const objectId = (value, empty = false) => {
    if (
        typeof value !== 'string' ||
        // One optional qualifier names a library's style; the native owner decides admission.
        (!(empty && value === '') &&
            !/^[A-Za-z_][A-Za-z0-9_-]*(?:\.[A-Za-z_][A-Za-z0-9_-]*)?$/.test(value))
    )
        throw Error('Invalid publication object ID');
    return wireName(value);
};
// A style a declaration command edits: a name, the `#N` (`library.#N`) of a `for:` style with no
// name of its own, or `#document`, the document's style. A story's style is always a name.
const styleId = (value) =>
    typeof value === 'string' &&
    (value === '#document' || /^(?:[A-Za-z_][A-Za-z0-9_-]*\.)?#[0-9]+$/.test(value))
        ? wireName(value)
        : objectId(value);
// A drawn shape or an image: its id, or `#N` for node N of this revision; none to make one.
const leafId = (value, create = false) => {
    if (create ? value !== '' : typeof value !== 'string')
        throw Error('Invalid publication object key');
    return create || /^#[0-9]+$/.test(value) ? wireName(value) : objectId(value);
};
// A page or a paginate: its id, or `@pageN` or `@paginateN` when it has none (a name no source
// can spell; the native owner resolves it in the request's revision).
const producerId = (value) =>
    typeof value === 'string' && /^@(?:page|paginate)[1-9][0-9]*$/.test(value)
        ? wireName(value)
        : objectId(value);
// A paginate's text: its id, or `@@paginateN` for a paginate without one.
const storyId = (value) =>
    typeof value === 'string' && /^@@paginate[1-9][0-9]*$/.test(value)
        ? wireName(value)
        : objectId(value);
// Pages also include generated occurrences: @flow/N (derived, never source), an id-less flow's
// @@paginateN/N.
const pageId = (value) =>
    typeof value === 'string' &&
    /^@(?:@paginate[1-9][0-9]*|[A-Za-z_][A-Za-z0-9_-]*)\/[1-9][0-9]*$/.test(value)
        ? wireName(value)
        : producerId(value);
/** One exact length of zero or more, zero where none is given: its numerator and denominator. */
const exactLength = (value = { numerator: '0', denominator: '1' }) => {
    if (
        !value ||
        typeof value !== 'object' ||
        Array.isArray(value) ||
        Object.keys(value).some((key) => !['numerator', 'denominator'].includes(key))
    )
        throw Error('Invalid exact length');
    const numerator = id(value.numerator),
        denominator = id(value.denominator);
    let a = numerator,
        b = denominator;
    while (b) [a, b] = [b, a % b];
    if (!denominator || a !== 1n) throw Error('Lengths must be reduced nonnegative inches');
    const bytes = Buffer.alloc(16);
    bytes.writeBigUInt64BE(numerator);
    bytes.writeBigUInt64BE(denominator, 8);
    return bytes;
};
// A frame's lengths, moved, resized or new: each as an image's length is, signed, and
// x and y alone may be negative, a frame standing off its page's top left as any object may.
const signedFrameLengths = (values) => {
    if (
        !values ||
        typeof values !== 'object' ||
        Array.isArray(values) ||
        Object.keys(values).some((key) => !FRAME_FIELDS.includes(key))
    )
        throw Error('Invalid frame fields');
    let fields = 0;
    const bytes = Buffer.alloc(24 * FRAME_FIELDS.length);
    FRAME_FIELDS.forEach((key, i) => {
        const value = values[key];
        if (value === undefined) {
            bytes.writeBigUInt64BE(1n, i * 24 + 8);
            return;
        }
        if (value?.negative && i > 1) throw Error('Frame sizes must be nonnegative');
        signedLength(value, bytes, i * 24, 'exact frame length');
        fields |= 1 << i;
    });
    return { fields, bytes };
};
// Open with files: the source and every file at its path in one request, so the worker builds
// the new document whole and a refused file leaves the current one as it was. Shape, canonical
// base64 and distinct paths are checked here before anything is sent.
export const openFilesPayload = (source, files) => {
    const paths = new Set(),
        decoded = [];
    for (const file of files) {
        if (
            !file ||
            typeof file !== 'object' ||
            Array.isArray(file) ||
            typeof file.path !== 'string' ||
            !file.path.length ||
            typeof file.bytes !== 'string' ||
            !base64Text(file.bytes)
        )
            throw Error('Invalid project file');
        if (paths.has(file.path)) throw Error('Project file named twice: ' + file.path);
        paths.add(file.path);
        const bytes = base64Decode(file.bytes);
        if (!bytes) throw Error('Noncanonical project file bytes');
        decoded.push([Buffer.from(file.path), bytes]);
    }
    const head = Buffer.alloc(16);
    head.writeBigUInt64BE(BigInt(source.length));
    head.writeBigUInt64BE(BigInt(decoded.length), 8);
    const parts = [head, source];
    for (const [path, bytes] of decoded) {
        const lengths = Buffer.alloc(16);
        lengths.writeBigUInt64BE(BigInt(path.length));
        lengths.writeBigUInt64BE(BigInt(bytes.length), 8);
        parts.push(lengths, path, bytes);
    }
    return Buffer.concat(parts);
};
// One exact signed length in its 24-byte wire form: numerator, denominator, negative.
const signedLength = (value, out, at, label = 'image length') => {
    if (
        !value ||
        typeof value !== 'object' ||
        Array.isArray(value) ||
        Object.keys(value).some((k) => !['numerator', 'denominator', 'negative'].includes(k)) ||
        (value.negative !== undefined && typeof value.negative !== 'boolean')
    )
        throw Error(`Invalid ${label}`);
    const n = id(value.numerator),
        d = id(value.denominator);
    let a = n,
        b = d;
    while (b) [a, b] = [b, a % b];
    if (!d || a !== 1n || (value.negative && !n)) throw Error(`Invalid ${label} rational`);
    out.writeBigUInt64BE(n, at);
    out.writeBigUInt64BE(d, at + 8);
    out.writeBigUInt64BE(value.negative ? 1n : 0n, at + 16);
};
// The image request: id 0, page 64, operation 128, digest 136, x y width height 168,
// specified 264, fit 272, content-align 280, window 288, 384 bytes, then any PNG. Every field an
// operation does not use is its canonical zero: a length 0/1, an id or digest all zero.
// An image request's words after its key and page.
const imageSize = 256;
const IMAGE_FITS = ['none', 'contain', 'cover', 'stretch'];
const CONTENT_POSITIONS = [
    'top-left',
    'top',
    'top-right',
    'left',
    'center',
    'right',
    'bottom-left',
    'bottom',
    'bottom-right',
];
const imageFields = {
    create: ['pageId', 'digest', 'lengths', 'png'],
    update: ['pageId', 'digest', 'lengths', 'png'],
    'fit-once': [],
    insert: ['digest', 'png', 'visual', 'target', 'from', 'to', 'place'],
    crop: ['window', 'placed'],
    fit: ['fit', 'contentAlign'],
};
export const imagePayload = (body) => {
    const operation = IMAGE_OPERATIONS.indexOf(body.operation);
    if (operation < 0) throw Error('Invalid image operation');
    const allowed = imageFields[body.operation];
    if (
        Object.values(imageFields)
            .flat()
            .some((k) => !allowed.includes(k) && body[k] !== undefined)
    )
        throw Error('Unexpected image fields');
    const bytes = Buffer.alloc(imageSize);
    // A new image is asked for with no key, an existing one by its own.
    const insert = body.operation === 'insert';
    const newImage = operation === 0 || insert;
    if (
        newImage
            ? body.imageId !== ''
            : typeof body.imageId !== 'string' || !/^#[0-9]+$/.test(body.imageId)
    )
        throw Error('Invalid image');
    const key = leafId(body.imageId, newImage);
    bytes.writeBigUInt64BE(BigInt(operation), 0);
    for (let i = 0; i < 4; ++i) {
        bytes.writeBigUInt64BE(1n, 48 + i * 24);
        bytes.writeBigUInt64BE(1n, 168 + i * 24);
    }
    const unplaced = () => Buffer.concat([key, wireName(''), bytes]);
    if (body.operation === 'fit-once') return unplaced();
    if (body.operation === 'crop') {
        // The window in crop space, and the image's x, y and width there.
        if (
            !Array.isArray(body.window) ||
            body.window.length !== 4 ||
            !Array.isArray(body.placed) ||
            body.placed.length !== 3
        )
            throw Error('Invalid image crop');
        body.window.forEach((q, i) => signedLength(q, bytes, 160 + i * 24, 'image crop'));
        body.placed.forEach((q, i) => signedLength(q, bytes, 40 + i * 24, 'image crop'));
        if (
            [body.window[2], body.window[3], body.placed[2]].some(
                (q) => q.negative || BigInt(q.numerator) === 0n,
            )
        )
            throw Error('Invalid image crop size');
        return unplaced();
    }
    if (body.operation === 'fit') {
        // None clears the group's fit and content-align; a fit takes a position, centre by default.
        const fit = IMAGE_FITS.indexOf(body.fit);
        const align =
            body.contentAlign === undefined ? 4 : CONTENT_POSITIONS.indexOf(body.contentAlign);
        if (fit < 0 || align < 0 || (fit === 0 && body.contentAlign !== undefined))
            throw Error('Invalid image fit');
        bytes.writeBigUInt64BE(BigInt(fit), 144);
        if (fit) bytes.writeBigUInt64BE(BigInt(align), 152);
        return unplaced();
    }
    if (typeof body.digest !== 'string' || !/^[0-9a-f]{64}$/.test(body.digest))
        throw Error('Invalid image fields');
    Buffer.from(body.digest, 'hex').copy(bytes, 8);
    if (insert) {
        if (body.place !== 'line' && body.place !== 'block') throw Error('Invalid image placement');
        const selection = insertSelection(body, 'image selection');
        return Buffer.concat([unplaced(), selection, imageBytes(body.png)]);
    }
    const page = pageId(body.pageId);
    if (!Array.isArray(body.lengths) || body.lengths.length !== 4)
        throw Error('Invalid image fields');
    // At most one of width and height scales the image; neither is its natural size.
    let specified = 0;
    for (let i = 0; i < 4; ++i) {
        if (i >= 2 && body.lengths[i] === null) continue;
        if (i >= 2) {
            specified |= i === 2 ? 1 : 2;
            if (body.lengths[i]?.negative || body.lengths[i]?.numerator === '0')
                throw Error('Invalid image size');
        }
        signedLength(body.lengths[i], bytes, 40 + i * 24);
    }
    if (specified === 3) throw Error('An image takes width or height, not both');
    bytes.writeBigUInt64BE(BigInt(specified), 136);
    const placed = Buffer.concat([key, page, bytes]);
    return body.png === undefined ? placed : Buffer.concat([placed, imageBytes(body.png)]);
};

function imageBytes(value) {
    if (typeof value !== 'string' || !value.length || !base64Text(value))
        throw Error('Invalid image bytes');
    const png = base64Decode(value);
    if (!png) throw Error('Invalid image bytes');
    return png;
}
const graphicPayload = (body) => {
    const operation = ['create', 'update'].indexOf(body.operation);
    if (operation < 0) throw Error('Invalid graphic operation');
    // Its key and page, then its words.
    const names = [leafId(body.graphicId, operation === 0), pageId(body.pageId)];
    const bytes = Buffer.alloc(160);
    bytes.writeBigUInt64BE(BigInt(operation), 0);
    // The wire's kind: 0 rectangle, 1 line, 2 ellipse.
    const shape = ['rectangle', 'line', 'ellipse'].indexOf(body.shape);
    if (
        shape < 0 ||
        !Array.isArray(body.lengths) ||
        body.lengths.length !== 5 ||
        !Array.isArray(body.rgb) ||
        body.rgb.length !== 3
    )
        throw Error('Invalid graphic fields');
    bytes.writeBigUInt64BE(BigInt(shape), 8);
    body.lengths.forEach((q, j) => {
        if (
            !q ||
            typeof q !== 'object' ||
            Array.isArray(q) ||
            Object.keys(q).some((k) => !['numerator', 'denominator', 'negative'].includes(k)) ||
            typeof q.negative !== 'boolean'
        )
            throw Error('Invalid graphic length');
        const n = id(q.numerator),
            d = id(q.denominator);
        let a = n,
            b = d;
        while (b) [a, b] = [b, a % b];
        if (
            !d ||
            a !== 1n ||
            (q.negative && (!n || (shape !== 1 && j >= 2) || j === 4)) ||
            (shape !== 1 && j === 4 && n)
        )
            throw Error('Invalid graphic rational');
        bytes.writeBigUInt64BE(n, 16 + 24 * j);
        bytes.writeBigUInt64BE(d, 24 + 24 * j);
        bytes.writeBigUInt64BE(q.negative ? 1n : 0n, 32 + 24 * j);
    });
    body.rgb.forEach((v, j) => {
        if (!Number.isInteger(v) || v < 0 || v > 255) throw Error('Invalid sRGB color');
        bytes.writeBigUInt64BE(BigInt(v), 136 + 8 * j);
    });
    return Buffer.concat([...names, bytes]);
};
// A page tree action and a field a `set` writes are numbered as the engine's enums
// (TREE_ACTIONS, TREE_FIELDS); an image's own actions travel as image edits.
// A shadow's or a glow's parts (LANGUAGE §5), as `specified` names them; `effect` is the option.
const SHADE_PARTS = ['paint', 'offset', 'blur', 'opacity', 'effect'];
// Tree subjects are authored ids, or #N for an unnamed position leaf of this revision.
const treeSubject = (value, optional = false) => {
    if (optional && (value === undefined || value === '')) return wireName('');
    if (typeof value !== 'string' || !/^(?:#[0-9]{1,5}|@?[A-Za-z_@][A-Za-z_0-9/@-]*)$/.test(value))
        throw Error('Invalid page tree subject');
    return wireName(value);
};
// The object a line's end is tied to, `check.left`, and its point where it names one.
const tiedObject = (value) => {
    const [, object, point] = /^(.*?)(\.[a-z-]+)?$/.exec(value);
    treeSubject(object, true);
    return wireName(`${object}${point ?? ''}`);
};
const treeSubjects = (body) => {
    if (!Array.isArray(body.ids)) throw Error('Invalid page tree subject');
    return body.ids.map((value) => treeSubject(value));
};
const treeLength = (value) => {
    if (value === undefined) return { numerator: 0n, denominator: 1n, negative: 0n };
    if (
        !value ||
        typeof value !== 'object' ||
        Object.keys(value).some((k) => !['numerator', 'denominator', 'negative'].includes(k)) ||
        (value.negative !== undefined && typeof value.negative !== 'boolean')
    )
        throw Error('Invalid page tree delta');
    const n = id(value.numerator),
        d = id(value.denominator);
    let a = n,
        b = d;
    while (b) [a, b] = [b, a % b];
    if (!d || a !== 1n || (value.negative && !n)) throw Error('Invalid page tree rational');
    return { numerator: n, denominator: d, negative: value.negative ? 1n : 0n };
};
const NOWHERE = { numerator: '0', denominator: '1', negative: false };
// Text a field takes as it is given, or null for none.
const spelled = (value) =>
    value === null ||
    (typeof value === 'string' && !value.includes('\0') && !/[\uD800-\uDFFF]/u.test(value));
// The fields whose value is such a text.
const SPELLED_FIELDS = [
    'alt',
    'wrap-gap',
    'route',
    'turn-at',
    'corner',
    'label-at',
    'label-side',
    'label-style',
    'auto-size',
    'grow',
];
// The 160 bytes after the three names: field, clear, two ratios, width, height, two reserved
// zero words, specified, rgb. `set` takes one field and its value, or null to remove the field;
// `specified` carries a shadow's or glow's part or a wrap gap's edge, and `rgb` a paint given as
// { rgb }.
const treeExtra = (body) => {
    const extra = Buffer.alloc(160);
    extra.writeBigUInt64BE(1n, 24);
    extra.writeBigUInt64BE(1n, 48);
    extra.writeBigUInt64BE(1n, 72);
    extra.writeBigUInt64BE(1n, 96);
    const ratio = (slot, value) => signedLength(value, extra, 16 + slot * 24, 'page tree ratio');
    const length = (slot, value) => signedLength(value, extra, 64 + slot * 24, 'page tree length');
    if (body.action === 'set' || body.action === 'transform') {
        if (
            body.action === 'transform' &&
            !['rotation', 'scale', 'opacity', 'blend', 'feather', 'shadow', 'glow'].includes(
                body.field,
            )
        )
            throw Error('Invalid object transform');
        const field = TREE_FIELDS.indexOf(body.field);
        if (field < 0) throw Error('Invalid page tree field');
        extra.writeBigUInt64BE(BigInt(field));
        if (body.field !== 'wrap-gap' && SPELLED_FIELDS.includes(body.field)) {
            if (!spelled(body.value)) throw Error(`Invalid ${body.field}`);
            if (body.value === null) extra.writeBigUInt64BE(1n, 8);
            return { extra, name: body.value ?? '' };
        }
        if (body.field === 'wrap-ignore' || body.field === 'label') {
            if (body.value !== null && body.value !== true)
                throw Error(`Invalid ${body.field} flag`);
            if (body.value === null) extra.writeBigUInt64BE(1n, 8);
            return { extra };
        }
        if (body.field === 'shadow' || body.field === 'glow') {
            // One part merged into the option: paint by a colour's name or { rgb }, offset
            // [x, y], blur a length, opacity a ratio; `effect` true adds the option. Null clears.
            const part = SHADE_PARTS.indexOf(body.part);
            if (part < 0) throw Error('Invalid effect part');
            extra.writeBigUInt64BE(BigInt(part), 128);
            const value = body.value;
            if (value === null) {
                extra.writeBigUInt64BE(1n, 8);
                return { extra };
            }
            if (body.part === 'effect') {
                if (value !== true) throw Error('Invalid effect');
                return { extra };
            }
            if (body.part === 'paint') {
                if (typeof value === 'string') return { extra, name: value };
                const rgb = value?.rgb;
                if (!Array.isArray(rgb) || rgb.length !== 3) throw Error('Invalid effect paint');
                rgb.forEach((c, i) => {
                    if (!Number.isInteger(c) || c < 0 || c > 255)
                        throw Error('Invalid effect paint');
                    extra.writeBigUInt64BE(BigInt(c), 136 + i * 8);
                });
                return { extra };
            }
            if (body.part === 'offset') {
                if (!Array.isArray(value) || value.length !== 2)
                    throw Error('Invalid effect offset');
                return { extra, dx: value[0], dy: value[1] };
            }
            if (body.part === 'blur') length(0, value);
            else ratio(0, value);
            return { extra };
        }
        if (body.field === 'wrap-gap') {
            // Its length as source spells it, all round or at one edge.
            const edge = body.edge === undefined ? 0 : EDGES.indexOf(body.edge) + 1;
            if ((body.edge !== undefined && !edge) || !spelled(body.value))
                throw Error('Invalid wrap gap');
            extra.writeBigUInt64BE(BigInt(edge), 128);
            if (body.value === null) extra.writeBigUInt64BE(1n, 8);
            return { extra, name: body.value ?? '' };
        }
        if (body.value === null) {
            extra.writeBigUInt64BE(1n, 8);
            return { extra };
        }
        const value = body.value;
        if (
            body.field === 'rotation' ||
            body.field === 'opacity' ||
            body.field === 'columns' ||
            body.field === 'rows'
        )
            ratio(0, value);
        else if (body.field === 'scale' || body.field === 'skew') {
            if (!Array.isArray(value) || value.length !== 2) throw Error('Invalid page tree ratio');
            ratio(0, value[0]);
            ratio(1, value[1]);
        } else if (body.field === 'position' || body.field === 'origin') {
            if (!Array.isArray(value) || value.length !== 2) throw Error('Invalid page tree value');
            return { extra, dx: value[0], dy: value[1] };
        } else if (body.field === 'feather' || body.field === 'gap') {
            // A feather's length or an arrangement's gap, in the first length slot.
            length(0, value);
            return { extra };
        } else if (body.field === 'box') {
            // A group's width and height, in the two length slots.
            if (!Array.isArray(value) || value.length !== 2) throw Error('Invalid page tree box');
            length(0, value[0]);
            length(1, value[1]);
            return { extra };
        } else if (body.field === 'mask') {
            if (typeof value !== 'string') throw Error('Invalid page tree mask');
            return { extra, name: value };
        } else if (typeof value === 'string') return { extra, name: value };
        else if (value && Array.isArray(value.rect) && value.rect.length === 4) {
            length(0, value.rect[2]);
            length(1, value.rect[3]);
            return { extra, dx: value.rect[0], dy: value.rect[1] };
        } else throw Error('Invalid page tree clip');
        return { extra };
    }
    // A line's ends: each given one's object as an option spells it, in `name` and `before`, or its
    // place, and which are given in `specified`.
    if (body.action === 'tie') {
        const ends = [body.from, body.to];
        if (ends.every((end) => end === undefined)) throw Error('Invalid line end');
        const place = ends.map((end) => {
            if (end === undefined || typeof end === 'string') return [NOWHERE, NOWHERE];
            if (!Array.isArray(end) || end.length !== 2) throw Error('Invalid line end');
            return end;
        });
        extra.writeBigUInt64BE((ends[0] ? 1n : 0n) | (ends[1] ? 2n : 0n), 128);
        length(0, place[1][0]);
        length(1, place[1][1]);
        const [name, before] = ends.map((end) => (typeof end === 'string' ? end : ''));
        return { extra, dx: place[0][0], dy: place[0][1], name, before };
    }
    // The mask tool: `name` the artwork, or null to take the mask away.
    if (body.action === 'mask' && body.value === null) extra.writeBigUInt64BE(1n, 8);
    return { extra };
};
export const treePayload = (body, subjects) => {
    const action = TREE_ACTIONS.indexOf(body.action);
    if (action < 0 || body.action.startsWith('image-')) throw Error('Invalid page tree action');
    const { extra, dx, dy, name, before } = treeExtra(body);
    const head = Buffer.alloc(56);
    head.writeBigUInt64BE(BigInt(action));
    [treeLength(body.dx ?? dx), treeLength(body.dy ?? dy)].forEach((q, i) => {
        head.writeBigUInt64BE(q.numerator, 8 + i * 24);
        head.writeBigUInt64BE(q.denominator, 16 + i * 24);
        head.writeBigUInt64BE(q.negative, 24 + i * 24);
    });
    return Buffer.concat([
        head,
        treeSubject(body.target, true),
        body.action === 'tie' ? tiedObject(before) : treeSubject(body.before, true),
        body.action === 'tie'
            ? tiedObject(name)
            : body.action === 'set' && SPELLED_FIELDS.includes(body.field)
              ? wireName(name)
              : objectId(body.name ?? name ?? '', true),
        extra,
        ...subjects,
    ]);
};

/** The selection a command acts on, in the first 120 of `size` bytes, as a format has it: whether it
 * is the page's, the format's wrapper and state, Source's range and the page's target. */
const selectionPayload = (body, size, asked, wrapper = 0, state = 0) => {
    const { visual, target, from, to } = body;
    if (typeof visual !== 'boolean' || !Array.isArray(target) || target.length !== 10)
        throw Error(`Invalid ${asked}`);
    const bytes = Buffer.alloc(size);
    [visual ? 1 : 0, wrapper, state, from, to, ...target].forEach((value, i) =>
        bytes.writeBigUInt64BE(id(String(value)), i * 8),
    );
    return bytes;
};

// A plain insert and an image at a selection use the same place and selection words.
function insertSelection(body, asked) {
    const head = selectionPayload(body, 128, asked);
    head.writeBigUInt64BE(BigInt(INSERT_PLACES.indexOf(body.place)), 120);
    return head;
}

// A typed length's unit, in bits 8 to 15 of its word: written in it when the
// value is exact in it. None is a length the editor worked out.
const LENGTH_UNITS = ['in', 'mm', 'cm', 'pt', 'pc'];
const unitCode = (body, length) => {
    if (body.unit === undefined) return 0n;
    const code = LENGTH_UNITS.indexOf(body.unit);
    if (code < 0 || !length) throw Error('Invalid length unit');
    return BigInt(code + 1) << 8n;
};

// A text property's change, as a style's or a paragraph's own (LANGUAGE §6): its 40-byte
// field, inherit, Boolean and length words and its text.
const propertyChange = (body) => {
    // Its number is the engine's registry's.
    const field = TEXT_PROPERTIES.indexOf(body.field);
    // OpenType properties, tracking, math-font, strike, overprint, text-stroke and
    // the character transforms travel as their spelling (LANGUAGE §5, §6); a
    // colour as 0xRRGGBB, or as a paint's spelling, a colour's or a gradient's
    // name; a weight as a Boolean (700 or 400) or as its number's spelling;
    // italic as a Boolean or `toggle`; an underline or an overline as a Boolean or
    // as its line's spelling, `(skip: false)`.
    const named = (field === 7 || (field >= 3 && field <= 6)) && body.text !== undefined,
        textual = field === 0 || field === 2 || field >= 8 || named,
        flag = field >= 3 && field <= 6 && !named,
        valued = field === 1 || (field === 7 && !named);
    if (
        field < 0 ||
        typeof body.inherit !== 'boolean' ||
        ((body.inherit || !valued) && body.value !== undefined) ||
        ((body.inherit || !flag) && body.boolean !== undefined) ||
        ((body.inherit || !textual) && body.text !== undefined) ||
        (!body.inherit && flag && typeof body.boolean !== 'boolean') ||
        (!body.inherit && textual && typeof body.text !== 'string') ||
        (!body.inherit && valued && body.value === undefined)
    )
        throw Error('Invalid style property intention');
    const text = Buffer.from(body.text ?? '', 'utf8');
    if ((!body.inherit && textual && !text.length) || text.toString('utf8') !== (body.text ?? ''))
        throw Error('Invalid style property text');
    const length = exactLength(body.value ?? undefined);
    const tail = Buffer.alloc(40);
    tail.writeBigUInt64BE(BigInt(field));
    tail.writeBigUInt64BE(body.inherit ? 1n : 0n, 8);
    tail.writeBigUInt64BE(
        (body.boolean ? 1n : 0n) | unitCode(body, field === 1 && !body.inherit),
        16,
    );
    length.copy(tail, 24);
    return { tail, text };
};

// An option bound to a shared value: its name, `:` and an expression reading the value.
const boundOption = (bound) => {
    if (
        !/^[a-z][a-z0-9-]*$/.test(bound?.field) ||
        typeof bound.value !== 'string' ||
        !/^[A-Za-z0-9_.\-+*/% ()]{1,200}$/.test(bound.value)
    )
        throw Error('Invalid bound value');
    return Buffer.from(`${bound.field}:${bound.value}`, 'utf8');
};

// All waiting inputs have one count. Only text needs data for each input.
function validFollowing({ following, action, text, target, typing, formats, taking, source }) {
    if (following === undefined) return true;
    if (
        !following ||
        !Number.isInteger(following.count) ||
        following.count < 1 ||
        following.count > LIMIT.repeats ||
        target[8] !== target[9] ||
        taking ||
        formats !== undefined
    )
        return false;
    const { inputs, count } = following;
    if (action)
        return inputs === undefined && text === '' && (action === 1 || (action === 2 && !!typing));
    if (!text || typing !== undefined || !Array.isArray(inputs) || inputs.length !== count)
        return false;
    const validText = (value) => typeof value === 'string' && value.length && value.isWellFormed();
    for (const part of inputs) {
        if (
            !validText(part?.text) ||
            (source === undefined ? part.source !== undefined : !validText(part.source))
        )
            return false;
    }
    return true;
}

// Each offer holds the exact input boundaries. The native planner decides which
// insertions can share a commit and still restore each intermediate source on Undo.
const visualText = (text, pasted, following) => {
    const texts = [text],
        sources = pasted ? [pasted] : [],
        parts = [];
    let length = text.length,
        sourceLength = pasted?.length ?? 0;
    if (following) {
        const stride = pasted ? 16 : 8;
        const cuts = Buffer.alloc(following.length * stride);
        for (const [i, part] of following.entries()) {
            cuts.writeBigUInt64BE(BigInt(length), i * stride);
            const bytes = Buffer.from(part.text, 'utf8');
            texts.push(bytes);
            length += bytes.length;
            if (pasted) {
                cuts.writeBigUInt64BE(BigInt(sourceLength), i * stride + 8);
                const source = Buffer.from(part.source, 'utf8');
                sources.push(source);
                sourceLength += source.length;
            }
        }
        parts.push(cuts);
    }
    if (pasted) {
        const size = Buffer.alloc(8);
        size.writeBigUInt64BE(BigInt(length));
        parts.push(size);
    }
    return [...parts, ...texts, ...sources];
};

// The formats of the text typed next at a caret: first what the edit that made a revision left
// there, by that revision, then those chosen, in the order they were chosen: each a mark put on or
// off by its wrapper, a text property as a paragraph's own, an option bound to a shared value, or a
// named text style; none of an empty list. The worker reads each as its kind, a property's 40
// bytes, a mark's wrapper and state or a revision, and its text by its length.
const TYPING_FORMATS = ['wrapper', 'property', 'bound', 'style', 'kept'];
const typingFormats = (list) => {
    if (list === undefined) return { count: 0, records: Buffer.alloc(0) };
    if (!Array.isArray(list) || !list.length || list.length > 255)
        throw Error('Invalid typing formats');
    const records = list.flatMap((format) => {
        const kinds = TYPING_FORMATS.filter((name) => format?.[name] !== undefined),
            kind = TYPING_FORMATS.indexOf(kinds[0]);
        const wrapper = kind === 0 && [0, 1, 2, 3, 4, 5].includes(format.wrapper);
        if (kinds.length !== 1 || wrapper !== (typeof format.on === 'boolean'))
            throw Error('Invalid typing format');
        let tail = Buffer.alloc(40),
            text = Buffer.alloc(0);
        if (wrapper) {
            tail.writeBigUInt64BE(BigInt(format.wrapper));
            tail.writeBigUInt64BE(format.on ? 1n : 0n, 8);
        } else if (kind === 1) ({ tail, text } = propertyChange(format.property));
        else if (kind === 2) text = boundOption(format.bound);
        else if (kind === 4) tail.writeBigUInt64BE(id(format.kept));
        else {
            objectId(format.style);
            text = Buffer.from(format.style, 'utf8');
        }
        const head = Buffer.alloc(8),
            length = Buffer.alloc(8);
        head.writeBigUInt64BE(BigInt(kind));
        length.writeBigUInt64BE(BigInt(text.length));
        return [head, tail, length, text];
    });
    return { count: list.length, records: Buffer.concat(records) };
};

// A paragraph field's change, as a style's or a paragraph's own (LANGUAGE §4, §6): its 40-byte
// field, inherit, choice and length words; `lined` for a first line's style.
const paragraphChange = (body) => {
    // The paragraph record's fields in the engine's order: three lengths, then the rest.
    const names = PARAGRAPH_FIELDS;
    const name = body.field;
    const field = names.indexOf(name);
    const is = (...these) => these.includes(name);
    // Hyphenation's word rules (LANGUAGE §6): counts, a limit and a Boolean (a
    // zone is a length, below), and across a column 0 true, 1 false, 2 spread;
    // markers are written from the Outline. Keeping a paragraph's lines together,
    // indenting the next paragraph and balancing lines are Booleans.
    const hyphenation = is(
        'hyphenate-min-word',
        'hyphenate-min-before',
        'hyphenate-min-after',
        'hyphenate-limit',
        'hyphenate-capitalized',
        'hyphenate-across',
        'keep-together',
        'indent-next',
        'balance-lines',
    );
    // Indents (LANGUAGE §4), the lanes' gutter and a hyphenation zone are
    // lengths; a first-line indent may be negative.
    const indent = is(
        'start-indent',
        'first-indent',
        'end-indent',
        'split-gutter',
        'hyphenate-zone',
    );
    // A first line's style (LANGUAGE §4) is a declared style's name.
    const lined = name === 'first-line-style';
    const lengthField = field >= 0 && field < 3;
    const supplied = is('break-before')
        ? body.breakBefore
        : is('keep-with-next')
          ? body.keepWithNext
          : body.count;
    const choice = is('break-before')
        ? BREAKS.indexOf(supplied)
        : Number.isInteger(supplied)
          ? supplied
          : -1;
    if (
        lined &&
        (typeof body.inherit !== 'boolean' ||
            body.value !== undefined ||
            body.count !== undefined ||
            body.negative !== undefined ||
            body.breakBefore !== undefined ||
            body.keepWithNext !== undefined ||
            (body.inherit ? body.name !== undefined : typeof body.name !== 'string' || !body.name))
    )
        throw Error('Invalid style paragraph intention');
    if (
        (!lined && body.name !== undefined) ||
        field < 0 ||
        (field > 6 &&
            !is('drop-cap', 'split', 'span', 'baseline-grid-align') &&
            !hyphenation &&
            !indent &&
            !lined) ||
        typeof body.inherit !== 'boolean' ||
        (body.negative !== undefined &&
            (name !== 'first-indent' ||
                body.inherit ||
                typeof body.negative !== 'boolean' ||
                body.value?.numerator === '0')) ||
        (indent && body.count !== undefined) ||
        (name !== 'break-before' && body.breakBefore !== undefined) ||
        (name !== 'keep-with-next' && body.keepWithNext !== undefined) ||
        ((field < 5 || name === 'end-indent') && body.count !== undefined) ||
        (body.inherit && (body.value !== undefined || supplied !== undefined)) ||
        (!body.inherit &&
            !lengthField &&
            !indent &&
            !lined &&
            // Its range is the engine's (publishing_plans.c), which refuses one it does not
            // take: here only a whole number the request's word holds.
            (body.value !== undefined || choice < 0 || choice > 0xffffffff)) ||
        (!body.inherit && (lengthField || indent) && body.value === undefined)
    )
        throw Error('Invalid style paragraph intention');
    const length = exactLength(body.value ?? undefined);
    const tail = Buffer.alloc(40);
    tail.writeBigUInt64BE(BigInt(field));
    tail.writeBigUInt64BE(body.inherit ? 1n : 0n, 8);
    // An indent's choice is its sign, set only for a hanging first line.
    tail.writeBigUInt64BE(
        BigInt(
            indent
                ? Number(body.negative === true)
                : !body.inherit && !lengthField && !lined
                  ? choice
                  : 0,
        ) |
            (!body.inherit && name === 'leading' && body.unit === 'em'
                ? 1n << 16n
                : unitCode(body, !body.inherit && (lengthField || indent))),
        16,
    );
    length.copy(tail, 24);
    return { tail, lined };
};

// The written scopes round a paragraph, nearest first: whether each is the paragraph's own and
// a cell, its style, and the paragraph fields it writes, each value as written or null and the
// byte where it starts; how many of them, from the nearest on, its start and end indents may be
// written on, one more where the text's style may give them; the options the list round it writes
// itself, null when it is in none; the numbered element round it, its kind, label and the counter
// options it and its kind's `for:` style write, null when it is in none; and whether its box is
// painted; none of them for several paragraphs. The kinds that every paragraph is and that one of
// them at least can be made, with the level of headings all of one, else 0, and the problem a list
// would be where none of them can be one, else 0. The address or the id of the link written round
// the caret or the selected words, null when they are in none, and whether they are in a table.
// What the paragraphs resolve to alike, each value spelled as Properties shows it by its option's
// name, and the names they differ in. And of selected words, or of text typed at the caret, null
// where there is none, the text properties they differ in; those something nearer them than their
// paragraph gives, each value as written or null, the byte where it starts or null, and whether a
// command round the words writes it; and what they resolve to alike. A caret's has too whether its
// paragraph has no text yet, its marks, a bit for each wrapper, and those of the formats chosen
// there that change nothing, by their place in the request; or only why one of them cannot be
// written, as a refused format's reason or as the problem it is.
const COUNTED_ELEMENTS = ['heading', 'figure', 'table', 'footnote', 'endnote', 'equation'];
const PARAGRAPH_KINDS = ['heading', 'list', 'numbered-list', 'quote', 'body'];
const paragraphScopes = (json) => {
    const {
        scopes,
        indents,
        list,
        kinds,
        link,
        table,
        counted,
        effective,
        differ,
        boxPainted,
        text,
    } = JSON.parse(json);
    const word = (v) => typeof v === 'string';
    const byte = (v) => Number.isSafeInteger(v) && v >= 0;
    const names = (v) => Array.isArray(v) && v.every(word);
    const pairs = (fields) =>
        Array.isArray(fields) &&
        fields.every(
            (f) =>
                Array.isArray(f) &&
                f.length === 3 &&
                word(f[0]) &&
                (f[1] === null || word(f[1])) &&
                byte(f[2]),
        );
    const values = (v) =>
        typeof v === 'object' && v !== null && !Array.isArray(v) && Object.values(v).every(word);
    const kindNames = (v) => Array.isArray(v) && v.every((name) => PARAGRAPH_KINDS.includes(name));
    const refused = text?.caret === true && byte(text.refused) && byte(text.problem) && !text.mixed;
    const read =
        text?.caret === undefined ||
        (text.caret === true &&
            typeof text.empty === 'boolean' &&
            byte(text.marks) &&
            Array.isArray(text.idle) &&
            text.idle.every(byte));
    if (
        !Array.isArray(scopes) ||
        !byte(indents) ||
        !['boolean', 'undefined'].includes(typeof boxPainted) ||
        !(list === null || pairs(list)) ||
        !(kindNames(kinds?.now) && kindNames(kinds.can)) ||
        !(byte(kinds.level) && byte(kinds.problem) && typeof kinds.named === 'boolean') ||
        !(link === null || word(link)) ||
        !(
            table === null ||
            (typeof table?.header === 'boolean' && [0, 90, 180, 270, null].includes(table.turn))
        ) ||
        !(
            counted === null ||
            (COUNTED_ELEMENTS.includes(counted?.element) &&
                word(counted.kind) &&
                word(counted.number) &&
                pairs(counted.own) &&
                (counted.style === null || pairs(counted.style)))
        ) ||
        !scopes.every(
            (scope) =>
                typeof scope.own === 'boolean' &&
                typeof scope.cell === 'boolean' &&
                word(scope.style) &&
                pairs(scope.fields),
        ) ||
        !values(effective) ||
        !names(differ) ||
        !(
            text === null ||
            refused ||
            (read &&
                names(text?.mixed) &&
                values(text.effective) &&
                Array.isArray(text.given) &&
                text.given.every(
                    (g) =>
                        Array.isArray(g) &&
                        g.length === 4 &&
                        word(g[0]) &&
                        (g[1] === null || word(g[1])) &&
                        (g[2] === null || byte(g[2])) &&
                        typeof g[3] === 'boolean',
                ))
        )
    )
        throw Error('Invalid paragraph scopes');
    return {
        scopes,
        indents,
        list,
        kinds,
        link,
        table,
        counted,
        effective,
        differ,
        boxPainted,
        text,
    };
};

const refuse = (status, message) => {
    const error = Error(message);
    error.status = status;
    throw error;
};
export async function createEditorHost({
    worker,
    starter,
    manifest,
    fontIdentities,
    family = 'Tinos',
    projectAssets = null,
    supplyRelease = null,
    updateMode = 'sections',
    // Replies from the worker carry the source as a replacement of the last reply's (EDITOR_APP
    // "Source replacements"); false is the same-build control, every reply whole.
    sourceReplacements = true,
}) {
    if (manifest.workerProtocol !== VERSION) {
        worker.close();
        throw Error('Worker protocol manifest mismatch');
    }
    // Snapshot immutable dependency bytes once. Missing/incompatible project
    // support does not disable exact .litryn source saving or native editing.
    let portable = null,
        projectError = '';
    try {
        portable = await projectProfile(manifest, fontIdentities, family, projectAssets);
    } catch (error) {
        projectError = String(error.message);
    }
    let selectedStory = null;
    const storyPayload = (story, sections) => {
        const bytes = Buffer.alloc(8 + story.length);
        bytes.writeBigUInt64BE(sections ? 1n : 0n);
        bytes.write(story, 8, 'ascii');
        return bytes;
    };
    let writer = null,
        writerPage = null,
        document = 1n,
        name = 'Untitled.litryn',
        // What the document is while nothing in it has changed (EDITOR_APP "Application and
        // files"), and how often files had been supplied when it began.
        begun = { as: 'new', supplied: 0 },
        artifact = null,
        previewCurrent = false;
    let lastOpen = null,
        nameVersion = 0n,
        lastRename = null;
    let current = await worker.request(OP.open, document, 0, 0, starter);
    if (current.status) {
        worker.close();
        throw Error('Starter source refused');
    }
    current = await worker.request(OP.trust, document, 1, current.revision);
    if (
        sourceReplacements &&
        worker.replaceSources &&
        (await worker.replaceSources(document)).status
    ) {
        worker.close();
        throw Error('Source replacements refused');
    }
    const initial = await worker.request(
        OP.prepare,
        document,
        0,
        current.revision,
        Buffer.alloc(0),
    );
    current = initial;
    let template;
    try {
        template = shell(initial.html);
    } catch (error) {
        worker.close();
        throw error;
    }
    let libraryGeneration = 0;
    // The book the current document is one file of (operation 91): the main file's project path
    // and this file's, or null. Recovery keeps it, so a restored chapter opens within its book.
    let bookContext = null;
    // A bank file's exact bytes: this route needs no source revision and runs no Lua.
    const supplyLibrary = (path, bytes) => {
        const name = Buffer.from(path);
        const head = Buffer.alloc(8);
        head.writeBigUInt64BE(BigInt(name.length));
        return worker.request(
            OP.library_supply,
            document,
            0,
            current.revision,
            Buffer.concat([head, name, bytes]),
        );
    };
    // With `drawn`, also what the publication's pages draw of each file, which may compose some.
    const libraryState = async (drawn = false) => {
        const payload = Buffer.alloc(8);
        payload.writeBigUInt64BE(drawn ? 1n : 0n);
        const reply = await worker.request(
            OP.library_state,
            document,
            0,
            current.revision,
            payload,
        );
        if (reply.status || !reply.json) throw Error('Dependencies unavailable');
        return reply.json;
    };
    const libraryFile = async (index) => {
        const payload = Buffer.alloc(8);
        payload.writeBigUInt64BE(BigInt(index));
        const reply = await worker.request(OP.library_get, document, 0, current.revision, payload);
        if (reply.status || !reply.resource) throw Error('Library file unavailable');
        return base64Decode(reply.resource.bytes);
    };
    // The files this document's \use declarations resolve to: its dependency closure.
    const usedLibraries = async () => {
        const state = JSON.parse(await libraryState());
        const used = new Set(state.uses.filter((u) => u.status === 'ready').map((u) => u.path));
        // A book's included files are its sources too (LANGUAGE §7): a project carries them.
        for (const included of state.includes ?? [])
            if (included.status === 'ready') used.add(included.path);
        const out = [];
        for (const [index, path] of state.files.entries())
            if (used.has(path)) out.push({ path, bytes: await libraryFile(index) });
        return out;
    };
    // The files this document's declarations locate: the rest of its closure. They follow the
    // libraries in the native listing, in bank order. Warning 4065 is at each font file among them
    // whose licence permits embedding for preview and print only (LANGUAGE "Fonts").
    const usedAssets = async () => {
        const state = JSON.parse(await libraryState());
        const out = [];
        const warnings = [];
        for (const [index, asset] of state.assets.entries())
            if (asset.used) {
                out.push({
                    path: asset.path,
                    sha256: asset.sha256,
                    bytes: await libraryFile(state.files.length + index),
                });
                if (asset.font?.embedding === 'preview')
                    warnings.push({
                        code: 4065,
                        path: asset.path,
                        family: asset.font.family ?? null,
                    });
            }
        // The release's faces it uses, which the project carries too.
        const release = {
            catalogue: Array.isArray(state.release?.catalogue) ? state.release.catalogue : [],
            maths: state.release?.maths === true,
        };
        return { assets: out, warnings, release };
    };
    const adopt = (reply, render = false) => {
        if (
            !render &&
            !reply.committed &&
            !reply.html &&
            !reply.sectionView &&
            reply.revision === current.revision
        ) {
            for (const key of [
                'phase',
                'renderStatus',
                'attempt',
                'publication',
                'generation',
                'originStart',
                'originLength',
                'diagnostic',
                'documentOutcome',
                'usage',
                'flow',
            ])
                reply[key] = current[key];
        }
        if (reply.sectionView) verifySections(reply.sectionView, template);
        if (reply.document !== current.document) {
            selectedStory = null;
        }
        current = reply;
        if (reply.committed) previewCurrent = false;
        if (reply.html) {
            artifact = {
                document: reply.document,
                generation: reply.generation,
                revision: reply.revision,
                authorized: reply.authorized,
                publication: reply.publication,
                html: reply.html,
            };
            previewCurrent = true;
        }
        if (reply.sectionView) {
            artifact = {
                document: reply.document,
                generation: reply.generation,
                revision: reply.revision,
                authorized: reply.authorized,
                publication: reply.publication,
                sections: reply.sectionView,
                sectionsResolved: reply.sectionsResolved,
                sectionRoot: reply.sectionRoot,
            };
            previewCurrent = true;
        }
        delete current.html;
        delete current.sections;
        delete current.sectionView;
        delete current.sectionsResolved;
        delete current.sectionRoot;
    };
    adopt(initial);
    // The project's files with their paths: every library and every file an image or font
    // names, the image tool's acquisitions included. Recovery restores them through Open.
    const projectFiles = async () => {
        const state = JSON.parse(await libraryState());
        const out = [];
        for (const [index, path] of [
            ...state.files,
            ...state.assets.map((asset) => asset.path),
        ].entries())
            out.push({ path, bytes: base64Encode(await libraryFile(index)) });
        return out;
    };
    // The current reply with the host's state, as a command's reply carries it (EDITOR_APP
    // "Replies"); its source stays unencoded until read.
    const commandState = () =>
        Object.assign(copyReply(current), {
            name,
            nameVersion: String(nameVersion),
            // No history step stands behind its caret and no file was supplied since it began.
            untouched:
                current.cursor === 0 &&
                current.truncated === 0 &&
                begun.supplied === libraryGeneration
                    ? begun.as
                    : null,
            build: manifest.commit,
            buildDirty: manifest.dirty,
            workerBuild: manifest.workerSha256,
            fonts: fontIdentities,
            libraryGeneration,
            book: bookContext,
            selectedStory,
            compositionView: selectedStory ? `Story — ${selectedStory}` : 'Publication',
            publicationUpdate: updateMode,
            // The reader's interface version is the one its built assets recorded (build.mjs
            // checked it against app/inspection_abi.h).
            protocols: { app: 8, inspection: 16, abi: manifest.inspection?.abi, worker: VERSION },
            artifact: artifact
                ? {
                      url: `artifact/${artifact.document}/${artifact.generation}/index.html`,
                      revision: artifact.revision,
                      publication: artifact.publication,
                      generation: artifact.generation,
                      sections: !!artifact.sections,
                  }
                : null,
            // Current: the artifact shows the document's revision with its trust. An untrusted
            // document composes too (each Lua call a stand-in), so an acknowledged Trust, which
            // keeps the revision, leaves that publication outdated until the trusted one arrives.
            preview:
                previewCurrent &&
                artifact?.revision === current.revision &&
                artifact?.document === current.document &&
                artifact?.authorized === current.authorized
                    ? 'current'
                    : current.authorized
                      ? 'outdated'
                      : 'untrusted',
        });
    // The whole state: with the release's policies and the project profile, or why there is
    // none, both fixed for the host's life, which the page reads once, in its lease's reply.
    const snapshot = () =>
        Object.assign(commandState(), {
            policies: manifest.policies,
            projectProfile: portable?.profile.toString('base64') ?? null,
            projectError,
        });
    // A query's reply (EDITOR_APP "Replies"): the document and revision it describes, those the
    // worker answered at (`read`, or the session's own), and its own fields alone.
    const graphAnswer = graphReads();
    const answer = (read, fields) => ({
        document: read.document,
        revision: read.revision,
        ...fields,
    });

    // The two page numbers of a field `name` of `given`.
    function pagesOf(given, name) {
        const pages = given[name];
        if (
            !Array.isArray(pages) ||
            pages.length !== 2 ||
            !pages.every((page) => Number.isSafeInteger(page) && page >= 0)
        )
            throw Error(`Invalid ${name}`);
        return pages;
    }
    // Where the writer's page looks (EDITOR_APP "Protocol"), carried to every worker request after
    // it: the first page and the last plus one of its viewport and of what its Pages list shows,
    // and the pages its selection ends on, counted from one; 0 when not stated. They stand in a
    // field of their own, apart from the names an intention gives what it changes.
    function looksOf({ looks }) {
        if (looks === undefined) return;
        if (!looks || typeof looks !== 'object') throw Error('Invalid looks');
        for (const name of ['viewport', 'list', 'ends']) {
            if (looks[name] === undefined) continue;
            const [start, end] = pagesOf(looks, name);
            if (name !== 'ends' && end < start) throw Error(`Invalid ${name}`);
            worker[name] = [start, end];
        }
    }
    // The pages a request asks for before its page shows them (EDITOR_APP "Protocol"): the first
    // and the last plus one, carried to the worker requests that serve it alone.
    function askOf(body) {
        if (body.ask === undefined) return;
        const [start, end] = pagesOf(body, 'ask');
        if (end <= start) throw Error('Invalid ask');
        worker.ask = [start, end];
    }

    // Dispatch is one at a time (EDITOR_APP "Protocol"): a request made while another is served
    // waits for its turn and is served after, in the order made, never refused for it. `serve`
    // holds the turn across several of its own requests (an exchange's command and render). A
    // request made with none being served starts at once, reaching the worker in the same turn.
    // One whose page has gone meanwhile (`gone`, aborted when the request's connection closes)
    // is dropped when its turn comes, never served: nothing waits for its answer.
    let serving = 0,
        last = Promise.resolve();
    function serve(run, gone) {
        const start = async () => {
            try {
                if (gone?.aborted) throw Object.assign(Error('The page is gone'), { status: 410 });
                return await run(dispatch);
            } finally {
                worker.ask = [0, 0];
                serving--;
            }
        };
        const turn = serving++ ? last.then(start) : start();
        last = turn.then(
            () => {},
            () => {},
        );
        return turn;
    }
    const post = (route, body, gone) => serve((served) => served(route, body), gone);
    // What the sections of the artifact at `route` leave out of its snapshot (PUBLISHING "Update
    // transport"): its source and its stories' text and calls, as the worker's JSON, for whoever
    // looks into it. Null once another is shown.
    const inspection = (route, gone) =>
        serve(async () => {
            const shown = artifact;
            if (route !== `artifact/${shown?.document}/${shown?.generation}/inspection.json`)
                return null;
            const payload = Buffer.alloc(8);
            payload.writeBigUInt64BE(BigInt(shown.publication));
            const reply = await worker.request(
                OP.inspection,
                shown.document,
                0,
                current.revision,
                payload,
            );
            if (reply.status || !reply.json) throw Error('Inspection unavailable');
            return reply.json;
        }, gone);
    // Whether a request asks for its publication in sections, which a page's reader installs; a
    // client that reads whole pages does not.
    const sectionsOf = (body) => {
        if (body.sections !== undefined && typeof body.sections !== 'boolean')
            throw Error('Invalid native update request');
        return body.sections === true && updateMode === 'sections';
    };
    // Publishes the current revision, or the one story shown of it: in sections of the pages the
    // writer's page looks at, or, to `complete` them, of those near it; or whole.
    const prepare = async (sections, complete = false) => {
        const whole = complete ? OP.complete : sections ? OP.prepare_sections : OP.prepare;
        adopt(
            await worker.request(
                selectedStory ? OP.prepare_story : whole,
                document,
                0,
                current.revision,
                selectedStory ? storyPayload(selectedStory, sections) : Buffer.alloc(0),
            ),
            true,
        );
    };
    async function dispatch(route, body) {
        if (route === 'lease') {
            if (typeof body.writer !== 'string' || !/^[-a-zA-Z0-9]{20,80}$/.test(body.writer))
                throw Error('Invalid writer identity');
            if (typeof body.page !== 'string' || !/^[-a-zA-Z0-9]{20,80}$/.test(body.page))
                throw Error('Invalid page identity');
            if (writerPage && writerPage !== body.page && body.takeover !== true)
                return refuse(
                    409,
                    'This document is already open for writing in another tab. Explicit takeover is required.',
                );
            const sections = sectionsOf(body);
            writer = body.writer;
            writerPage = body.page;
            worker.viewport = worker.list = worker.ends = [0, 0];
            looksOf(body);
            // A new page instance gets a fresh native publication, never the stops
            // retained by the page it replaced. Document consent remains session-owned; an
            // untrusted document composes too, each Lua call a needs-trust stand-in.
            previewCurrent = false;
            await prepare(sections);
            return snapshot();
        }
        if (body.writer !== writer || body.page !== writerPage || !writer)
            return refuse(403, 'Writer lease revoked or required');
        looksOf(body);
        askOf(body);
        if (route === 'release') {
            writer = null;
            writerPage = null;
            return { released: true };
        }
        if (route === 'embedding-licensed') {
            // The restricted fonts whose embedding the person holds a licence for, by their
            // files' SHA-256s (LANGUAGE "Fonts"): the whole list, the host's like trust and
            // never the document's, given to every document's proofs (operation 108).
            if (
                !Array.isArray(body.digests) ||
                body.digests.some((d) => typeof d !== 'string' || !/^[0-9a-f]{64}$/.test(d))
            )
                throw Error('Invalid embedding licences');
            const digests = [...new Set(body.digests)];
            const reply = await worker.request(
                OP.embedding_licensed,
                document,
                0,
                current.revision,
                Buffer.concat(digests.map((d) => Buffer.from(d, 'hex'))),
                digests.length,
            );
            if (reply.status) throw Error('Embedding licences refused');
            return commandState();
        }
        const lifecycle = route === 'open' || route === 'new';
        if (
            id(body.document) !== document &&
            !(lifecycle && lastOpen?.from === body.document && lastOpen.sequence === body.sequence)
        )
            return refuse(409, 'Document changed');
        if (route === 'rename') {
            // Host filename metadata only: never a path, source edit or history step.
            const version = id(body.nameVersion),
                revision = id(body.revision),
                next = body.name;
            if (
                typeof next !== 'string' ||
                !next.isWellFormed() ||
                !next.length ||
                Buffer.byteLength(next) > 128 ||
                /[\\/:\x00-\x1f\x7f]/.test(next) ||
                next !== next.trim() ||
                !next.endsWith('.litryn')
            )
                throw Error(
                    'Use a filename ending in .litryn, without path separators, at most 128 UTF-8 bytes',
                );
            const repeat =
                lastRename?.version === version &&
                lastRename.revision === revision &&
                lastRename.name === next &&
                nameVersion === version + 1n;
            if (!repeat) {
                if (version !== nameVersion || revision !== BigInt(current.revision))
                    return refuse(409, 'Document name or revision changed');
                if (nameVersion === UINT64) throw Error('Name version exhausted');
                name = next;
                lastRename = { version, revision, name: next };
                nameVersion++;
            }
        } else if (route === 'open' || route === 'new') {
            let bytes;
            if (route === 'new') {
                // New always copies the blank starter: one empty \paginate.
                bytes = starter;
            } else {
                bytes = base64Decode(body.bytes);
                if (!bytes) throw Error('Invalid uploaded bytes');
            }
            if (document === UINT64) throw Error('Document limit');
            if (body.profile !== undefined) {
                if (!portable) throw Error(projectError);
                if (route !== 'open' || typeof body.profile !== 'string')
                    throw Error('Invalid project profile intention.');
                // Only the language gates acceptance; a layout, resource or build
                // difference is stated by the client and never rewrites anything.
                compareProjectProfile(Buffer.from(body.profile, 'base64'), portable.profile);
            }
            for (const group of ['libraries', 'assets', 'catalogue'])
                if (body[group] !== undefined && (route !== 'open' || !Array.isArray(body[group])))
                    throw Error('Invalid project files');
            // The release's faces a project carries: one this release has (same path and
            // bytes) is handed to the engine, so it needs no fetch; another release's is
            // named, and this release's face of that family is used.
            const releaseDiffers = [];
            for (const face of body.catalogue ?? []) {
                if (
                    typeof face?.path !== 'string' ||
                    typeof face.family !== 'string' ||
                    typeof face.version !== 'string' ||
                    typeof face.bytes !== 'string'
                )
                    throw Error('Invalid project files');
                const bytes = base64Decode(face.bytes);
                if (!bytes) throw Error('Invalid project files');
                const known = [...(manifest.catalogue ?? []), manifest.mathFont].find(
                    (release) => release?.path === face.path,
                );
                if (known && known.sha256 === (await digest(bytes))) supplyRelease?.(known, bytes);
                else if (!releaseDiffers.includes(`${face.family} ${face.version}`))
                    releaseDiffers.push(`${face.family} ${face.version}`);
            }
            // Libraries first, then the files images and fonts name: the bank's order.
            const files = [...(body.libraries ?? []), ...(body.assets ?? [])];
            // One file of a book (LANGUAGE §7): the main file is one of these files.
            if (
                body.book !== undefined &&
                (route !== 'open' ||
                    typeof body.book !== 'string' ||
                    typeof body.bookPath !== 'string' ||
                    body.bookPath === body.book ||
                    !projectLibraryPathAllowed(body.bookPath) ||
                    !(body.libraries ?? []).some((file) => file?.path === body.book))
            )
                throw Error('Invalid book');
            // A new document, or as its file has it; else it may hold work no file has.
            const as = route === 'new' ? 'new' : (body.untouched ?? null);
            if (![null, 'new', 'opened'].includes(as)) throw Error('Invalid origin');
            const payload = files.length ? openFilesPayload(bytes, files) : bytes;
            const operation = files.length ? OP.open_with_files : OP.open;
            const sequence = id(body.sequence),
                revision = id(body.revision),
                newName =
                    route === 'new'
                        ? 'Untitled.litryn'
                        : String(body.name || 'Document.litryn').slice(0, 128);
            const fingerprint = await digest(
                Buffer.concat([
                    Buffer.from(
                        JSON.stringify([
                            route,
                            operation,
                            body.document,
                            body.sequence,
                            body.revision,
                            newName,
                            body.book ?? null,
                            body.bookPath ?? null,
                            as,
                        ]),
                    ),
                    payload,
                ]),
            );
            const repeat = lastOpen?.from === body.document && lastOpen.sequence === body.sequence;
            if (repeat && lastOpen.fingerprint !== fingerprint)
                throw Error('Lifecycle identity reused with different contents');
            const target = repeat ? lastOpen.target : document + 1n;
            const candidate = await worker.request(operation, target, sequence, revision, payload);
            lastOpen = { from: body.document, sequence: body.sequence, target, fingerprint };
            if (candidate.status) {
                // The current document is unchanged; a refused file is named.
                adopt(candidate);
                return {
                    ...commandState(),
                    refusedFile:
                        candidate.refusedFile === null
                            ? null
                            : (files[candidate.refusedFile]?.path ?? null),
                    refusalProblem: candidate.refusalProblem,
                };
            }
            if (!candidate.replayed) {
                document = target;
                name = newName;
                nameVersion = 0n;
                lastRename = null;
                artifact = null;
                previewCurrent = false;
                adopt(candidate);
                if (files.length) libraryGeneration++;
                begun = { as, supplied: libraryGeneration };
                // The new document and its book are one state: a snapshot taken while the book
                // joins names both.
                bookContext =
                    body.book === undefined ? null : { main: body.book, path: body.bookPath };
                if (body.book !== undefined) await joinBook();
                if (route === 'new')
                    adopt(await worker.request(OP.trust, document, 1, current.revision));
            } else {
                adopt(candidate);
                // A repeated Open names the same book (the fingerprint holds it): joining
                // again changes nothing natively.
                if (body.book !== undefined) await joinBook();
            }
            if (releaseDiffers.length) return { ...commandState(), releaseDiffers };
            async function joinBook() {
                // It composes its whole book from now on, editing only its own bytes.
                const book = Buffer.from(body.book),
                    own = Buffer.from(body.bookPath),
                    head = Buffer.alloc(8);
                head.writeBigUInt64BE(BigInt(book.length));
                const joined = await worker.request(
                    OP.book_context,
                    document,
                    0,
                    current.revision,
                    Buffer.concat([head, book, own]),
                );
                if (joined.status) {
                    bookContext = null;
                    throw Error('Book refused');
                }
                adopt(joined);
                bookContext = { main: body.book, path: body.bookPath };
            }
        } else if (
            route === 'command' ||
            route === 'format-state' ||
            route === 'composition-state' ||
            route === 'paragraph-settings' ||
            route === 'style-settings' ||
            route === 'story-settings' ||
            route === 'reveal'
        ) {
            const sequence = route === 'command' ? id(body.sequence) : 0n,
                revision = id(body.revision);
            let op,
                payload = Buffer.alloc(0),
                // A format-state question's payload for each wrapper it asks about, in its order.
                asked = [],
                // The story a paragraph's question asks about besides, its payload.
                story = null,
                pasted = null,
                count = 0;
            if (route === 'composition-state') op = OP.composition_state;
            else if (route === 'paragraph-settings') {
                op = OP.paragraph_settings;
                if (body.story !== undefined) story = storyId(body.story);
                // A source caret or range: its UTF-16 from and to, which the
                // worker maps to the page's target and names in the reply's reveal.
                const source = body.source;
                if (source !== undefined) {
                    if (
                        !Number.isSafeInteger(source?.from) ||
                        !Number.isSafeInteger(source?.to) ||
                        source.from < 0 ||
                        source.to < source.from
                    )
                        throw Error('Invalid source selection');
                    payload = Buffer.alloc(16);
                    payload.writeBigUInt64BE(BigInt(source.from));
                    payload.writeBigUInt64BE(BigInt(source.to), 8);
                } else {
                    if (!Array.isArray(body.target) || body.target.length !== 10)
                        throw Error('Missing native selection');
                    const target = Buffer.alloc(80);
                    body.target.forEach((v, i) => target.writeBigUInt64BE(id(v), i * 8));
                    // At a caret, what is chosen there for the text typed next.
                    const formats = typingFormats(body.formats);
                    count = formats.count;
                    payload = Buffer.concat([target, formats.records]);
                }
            } else if (route === 'style-settings') {
                op = OP.style_settings;
                payload = styleId(body.style);
            } else if (route === 'story-settings') {
                op = OP.story_settings;
                payload = storyId(body.story);
            } else if (body.kind === 'style-delete' && route === 'command') {
                op = OP.style_delete;
                payload = styleId(body.style);
            } else if (body.kind === 'style-duplicate' && route === 'command') {
                op = OP.style_duplicate;
                payload = styleId(body.style);
            } else if (body.kind === 'style-create' && route === 'command') {
                // A new style holding exactly these values: lengths exact in inches, the rest
                // as its paragraph and composition intentions write them.
                const values = body.settings ?? {};
                const names = [
                    'font-size',
                    'language',
                    'font-weight',
                    'italic',
                    'leading',
                    'space-before',
                    'space-after',
                    'break-before',
                    'keep-with-next',
                    'orphans',
                    'widows',
                ];
                if (
                    typeof values !== 'object' ||
                    Array.isArray(values) ||
                    Object.keys(values).some((key) => !names.includes(key))
                )
                    throw Error('Invalid new style values');
                const count = (v, max) => {
                    if (!Number.isInteger(v) || v < 0 || v > max)
                        throw Error('Invalid new style value');
                    return BigInt(v);
                };
                const head = Buffer.alloc(136);
                let written = 0n;
                names.forEach((name, k) => {
                    if (values[name] !== undefined) written |= 1n << BigInt(k);
                });
                head.writeBigUInt64BE(written);
                ['font-size', 'leading', 'space-before', 'space-after'].forEach((name, i) => {
                    if (values[name] !== undefined)
                        exactLength(values[name]).copy(head, 8 + i * 16);
                    else head.writeBigUInt64BE(1n, 16 + i * 16);
                });
                if (values.italic !== undefined && typeof values.italic !== 'boolean')
                    throw Error('Invalid new style value');
                const breakBefore =
                    values['break-before'] === undefined
                        ? 0
                        : BREAKS.indexOf(values['break-before']);
                if (breakBefore < 0) throw Error('Invalid new style value');
                [
                    values['font-weight'] === undefined ? 0n : count(values['font-weight'], 1000),
                    values.italic ? 1n : 0n,
                    BigInt(breakBefore),
                    count(values['keep-with-next'] ?? 0, 8),
                    count(values.orphans ?? 0, 8),
                    count(values.widows ?? 0, 8),
                ].forEach((v, i) => head.writeBigUInt64BE(v, 72 + i * 8));
                const language = Buffer.from(values.language ?? '', 'utf8');
                if (
                    values.language !== undefined &&
                    (typeof values.language !== 'string' || !language.length)
                )
                    throw Error('Invalid new style language');
                const fields = compositionPairs(body.composition ?? []);
                head.writeBigUInt64BE(BigInt(fields.length / 16), 120);
                head.writeBigUInt64BE(BigInt(language.length), 128);
                op = OP.style_create;
                payload = Buffer.concat([objectId(body.style), head, fields, language]);
            } else if (body.kind === 'frame-fit' && route === 'command') {
                // Snapshot action on the frame's finite thread; native measures and plans.
                const action = ['fit', 'extend'].indexOf(body.action);
                if (action < 0) throw Error('Choose Fit or Extend.');
                const value = Buffer.alloc(8);
                value.writeBigUInt64BE(BigInt(action));
                op = OP.frame_fit;
                payload = Buffer.concat([objectId(body.frame), value]);
            } else if (body.kind === 'flow-set' && route === 'command') {
                const field = [
                    'width',
                    'height',
                    'margin.top',
                    'margin.right',
                    'margin.bottom',
                    'margin.left',
                    'gutter',
                    'columns',
                    'column-balance',
                    'bleed.top',
                    'bleed.right',
                    'bleed.bottom',
                    'bleed.left',
                    'size',
                ].indexOf(body.field);
                if (
                    field < 0 ||
                    // `size:`: a named paper numbered from 1 as the engine's PAPERS, or 0 for
                    // none, in the columns word.
                    (field === 13
                        ? !Number.isInteger(body.columns) ||
                          body.columns < 0 ||
                          body.columns > PAPERS.length ||
                          body.value !== undefined ||
                          body.balance !== undefined
                        : field === 8
                          ? typeof body.balance !== 'boolean' ||
                            body.columns !== undefined ||
                            body.value !== undefined
                          : body.balance !== undefined ||
                            (field === 7
                                ? !Number.isInteger(body.columns) ||
                                  body.columns < 1 ||
                                  body.columns > MOST_COLUMNS ||
                                  body.value !== undefined
                                : body.columns !== undefined || body.value === undefined))
                )
                    throw Error('Invalid flow change');
                const tail = Buffer.alloc(32);
                tail.writeBigUInt64BE(BigInt(field));
                exactLength(body.value ?? undefined).copy(tail, 8);
                // `column-balance` rides in the columns word: 1 on, 0 off; a length's typed
                // unit in its bits 8 to 15.
                tail.writeBigUInt64BE(
                    BigInt(field === 8 ? +body.balance : (body.columns ?? 0)) |
                        unitCode(body, field < 7 || (field > 8 && field < 13)),
                    24,
                );
                op = OP.flow_set;
                payload = Buffer.concat([producerId(body.flow), tail]);
            } else if (body.kind === 'page-tree' && route === 'command') {
                op = OP.page_tree;
                const subjects = treeSubjects(body);
                count = subjects.length;
                payload = treePayload(body, subjects);
            } else if (body.kind === 'frame-properties' && route === 'command') {
                if (
                    !Number.isInteger(body.columns) ||
                    body.columns < 1 ||
                    body.columns > MOST_COLUMNS ||
                    typeof body.columnBalance !== 'boolean'
                )
                    throw Error('Invalid frame properties');
                op = OP.frame_properties;
                const tail = Buffer.alloc(16);
                tail.writeBigUInt64BE(BigInt(body.columns));
                tail.writeBigUInt64BE(BigInt(+body.columnBalance), 8);
                payload = Buffer.concat([objectId(body.frame), tail]);
            } else if (body.kind === 'frame-geometry' && route === 'command') {
                const object = objectId(body.frame),
                    values = signedFrameLengths(body.values);
                if (!values.fields) throw Error('No frame fields selected');
                op = OP.frame_geometry;
                const fields = Buffer.alloc(8);
                // The fields in bits 0 to 15, and their typed unit above them.
                fields.writeBigUInt64BE(BigInt(values.fields) | (unitCode(body, true) << 8n));
                payload = Buffer.concat([object, fields, values.bytes]);
            } else if (body.kind === 'frame-thread' && route === 'command') {
                if (!Array.isArray(body.order)) throw Error('Invalid frame order');
                op = OP.frame_thread;
                count = body.order.length;
                payload = Buffer.concat([
                    objectId(body.story),
                    ...body.order.map((value) => objectId(value)),
                ]);
            } else if (body.kind === 'image-edit' && route === 'command') {
                op = OP.image_edit;
                payload = imagePayload(body);
            } else if (body.kind === 'graphic-edit' && route === 'command') {
                op = OP.graphic_edit;
                payload = graphicPayload(body);
            } else if (body.kind === 'owner-decorations' && route === 'command') {
                // A declared page or a flow, then its artworks in paint order.
                if (!Array.isArray(body.decorations)) throw Error('Invalid decorations');
                op = OP.owner_decorations;
                count = body.decorations.length;
                payload = Buffer.concat([
                    producerId(body.owner),
                    ...body.decorations.map((value) => objectId(value)),
                ]);
            } else if (body.kind === 'page-order' && route === 'command') {
                // Units: declared pages and declared flows, in page order.
                if (!Array.isArray(body.order) || !body.order.length)
                    throw Error('Invalid page order');
                op = OP.page_order;
                count = body.order.length;
                payload = Buffer.concat(body.order.map((value) => producerId(value)));
            } else if (body.kind === 'frame-create' && route === 'command') {
                const values = signedFrameLengths(body.values);
                if (
                    values.fields !== (1 << FRAME_FIELDS.length) - 1 ||
                    !Number.isInteger(body.columns) ||
                    body.columns < 1 ||
                    body.columns > MOST_COLUMNS
                )
                    throw Error('Invalid complete frame geometry');
                op = OP.frame_create;
                const tail = Buffer.alloc(8);
                // Columns in bits 0 to 31, and the lengths' typed unit in bits 32 to 39.
                tail.writeBigUInt64BE(BigInt(body.columns) | (unitCode(body, true) << 24n));
                payload = Buffer.concat([
                    Object.hasOwn(body, 'frame') ? objectId(body.frame) : wireName(''),
                    pageId(body.pageId),
                    objectId(body.story, true),
                    objectId(body.after, true),
                    values.bytes,
                    tail,
                ]);
            } else if (body.kind === 'page-create' && route === 'command') {
                op = OP.page_create;
                payload = pageId(body.pageId);
            } else if (
                (body.kind === 'text-style' || body.kind === 'paragraph-style') &&
                route === 'command'
            ) {
                if (!Array.isArray(body.target) || body.target.length !== 10)
                    throw Error('Invalid native style selection');
                op = body.kind === 'paragraph-style' ? OP.paragraph_style : OP.text_style;
                const target = Buffer.alloc(80);
                body.target.forEach((v, i) => target.writeBigUInt64BE(id(v), i * 8));
                payload = Buffer.concat([target, objectId(body.style)]);
            } else if (
                (body.kind === 'style-composition' ||
                    body.kind === 'paragraph-composition' ||
                    body.kind === 'story-composition') &&
                route === 'command'
            ) {
                // A style's `protrusion-amounts` list travels as its entries after the
                // field's words, its value word 0.
                const listed =
                    body.kind === 'style-composition' &&
                    body.field === 'protrusion-amounts' &&
                    Array.isArray(body.value);
                const field = compositionField(body.field),
                    wire =
                        body.inherit || listed ? 0 : compositionWireValue(body.field, body.value);
                if (
                    field < 0 ||
                    typeof body.inherit !== 'boolean' ||
                    (body.inherit ? body.value !== undefined : wire === null) ||
                    (listed && body.inherit)
                )
                    throw Error('Invalid style composition intention');
                const tail = Buffer.alloc(24);
                tail.writeBigUInt64BE(BigInt(field));
                tail.writeBigUInt64BE(body.inherit ? 1n : 0n, 8);
                tail.writeBigUInt64BE(compositionWord(wire), 16);
                if (body.kind === 'paragraph-composition') {
                    if (!Array.isArray(body.target) || body.target.length !== 10)
                        throw Error('Current paragraph target required');
                    const target = Buffer.alloc(80);
                    body.target.forEach((value, i) => target.writeBigUInt64BE(id(value), 8 * i));
                    op = OP.paragraph_composition;
                    payload = Buffer.concat([target, tail]);
                } else if (body.kind === 'story-composition') {
                    // The composition its text starts from: its wrapping \block's.
                    op = OP.story_composition;
                    payload = Buffer.concat([storyId(body.story), tail]);
                } else {
                    op = OP.style_composition;
                    payload = Buffer.concat([
                        styleId(body.style),
                        tail,
                        listed ? amountEntries(body.value) : Buffer.alloc(0),
                    ]);
                }
            } else if (body.kind === 'style-property' && route === 'command') {
                const { tail, text } = propertyChange(body);
                op = OP.style_property;
                payload = Buffer.concat([styleId(body.style), tail, text]);
            } else if (body.kind === 'paragraph-fields' && route === 'command') {
                // A paragraph's own fields (LANGUAGE §6) as one checked edit: one set or
                // removed, all removed, all moved into its style, or all moved into a new
                // style it takes. A set names a text property, a paragraph field, one of
                // its box's fill, corner, inset and box-width or a paint or width of its
                // stroke and of its top and bottom edges, the marker, marker gap or
                // numbering or label style of the list round it, the numbering, start, style
                // or label style of the numbered element round it, or the numbering,
                // reset-at, mark-style or label-style of that element's kind (in its `for:` style), or a caption's label-separator (in its `for: \caption` style), spelled as source writes it
                // ('' removes), or an option bound to a shared value: written as an
                // expression reading it.
                const action = [
                    'set',
                    'clear',
                    'update-style',
                    'new-style',
                    'remove-style',
                    'box-on',
                    'box-off',
                ].indexOf(body.action);
                const set = [
                    body.property,
                    body.paragraph,
                    body.box,
                    body.list,
                    body.counted,
                    body.countedKind,
                    body.bound,
                    body.amounts,
                ].filter((v) => v !== undefined);
                const owned = body.list ?? body.counted ?? body.countedKind;
                const option =
                    body.list !== undefined
                        ? PARAGRAPH_OPTIONS.list.indexOf(body.list.field)
                        : body.counted !== undefined
                          ? PARAGRAPH_OPTIONS.counted.indexOf(body.counted.field)
                          : body.countedKind !== undefined
                            ? PARAGRAPH_OPTIONS.counter.indexOf(body.countedKind.field)
                            : PARAGRAPH_OPTIONS.box.indexOf(body.box?.field);
                if (
                    !Array.isArray(body.target) ||
                    body.target.length !== 10 ||
                    action < 0 ||
                    set.length !== (action === 0 ? 1 : 0) ||
                    (action === 3) !== (body.style !== undefined) ||
                    (body.box !== undefined &&
                        (option < 0 ||
                            typeof body.box.value !== 'string' ||
                            body.box.value.includes('\0'))) ||
                    (owned !== undefined &&
                        (option < 0 ||
                            typeof owned.value !== 'string' ||
                            owned.value.includes('\0')))
                )
                    throw Error('Invalid paragraph fields intention');
                const target = Buffer.alloc(80);
                body.target.forEach((value, i) => target.writeBigUInt64BE(id(value), 8 * i));
                // The action, what a set writes (1 a text property, 2 a paragraph field, 3 a
                // box option, 4 a list option, 5 a numbered element's, 6 its kind's, 7 an
                // option bound to a shared value: its name, `:` and the value's, 8 its
                // `protrusion-amounts` list's entries) and which option.
                const head = Buffer.alloc(24);
                head.writeBigUInt64BE(BigInt(action));
                let tail = Buffer.alloc(40),
                    text = Buffer.alloc(0),
                    named = action === 3 ? objectId(body.style) : wireName('');
                if (body.property !== undefined) {
                    ({ tail, text } = propertyChange(body.property));
                    head.writeBigUInt64BE(1n, 8);
                } else if (body.paragraph !== undefined) {
                    const change = paragraphChange(body.paragraph);
                    tail = change.tail;
                    // A first line's style set names it where a new style's name goes.
                    if (change.lined && !body.paragraph.inherit)
                        named = styleId(body.paragraph.name);
                    head.writeBigUInt64BE(2n, 8);
                } else if (body.bound !== undefined) {
                    text = boundOption(body.bound);
                    head.writeBigUInt64BE(7n, 8);
                } else if (body.amounts !== undefined) {
                    text = amountEntries(body.amounts);
                    head.writeBigUInt64BE(8n, 8);
                } else if (body.box !== undefined || owned !== undefined) {
                    text = Buffer.from((body.box ?? owned).value, 'utf8');
                    head.writeBigUInt64BE(
                        body.box !== undefined
                            ? 3n
                            : body.list !== undefined
                              ? 4n
                              : body.counted !== undefined
                                ? 5n
                                : 6n,
                        8,
                    );
                    head.writeBigUInt64BE(BigInt(option), 16);
                }
                op = OP.paragraph_fields;
                payload = Buffer.concat([target, head, tail, named, text]);
            } else if (body.kind === 'style-paragraph' && route === 'command') {
                const { tail, lined } = paragraphChange(body);
                op = OP.style_paragraph;
                // The first line's style is named after the words, a style id of its own.
                payload = Buffer.concat(
                    lined && !body.inherit
                        ? [styleId(body.style), tail, styleId(body.name)]
                        : [styleId(body.style), tail],
                );
            } else if (body.kind === 'figure-set' && route === 'command') {
                const field = [
                    'width',
                    'height',
                    'alt',
                    'label',
                    'anchor',
                    'align',
                    'span',
                ].indexOf(body.field);
                if (
                    field < 0 ||
                    !Number.isInteger(body.figure) ||
                    body.figure < 0 ||
                    typeof body.value !== 'string'
                )
                    throw Error('Invalid figure change');
                const head = Buffer.alloc(16);
                head.writeBigUInt64BE(BigInt(body.figure));
                head.writeBigUInt64BE(BigInt(field), 8);
                op = OP.figure_set;
                payload = Buffer.concat([head, Buffer.from(body.value, 'utf8')]);
            } else if (body.kind === 'document-identity' && route === 'command') {
                // One field of the document's identity, or its CMYK profile, written into
                // \document.
                const field = [
                    'title',
                    'author',
                    'description',
                    'keywords',
                    'cmyk-profile',
                    'baseline-grid',
                    'baseline-grid-start',
                    'paper',
                    'slug',
                ].indexOf(body.field);
                if (field < 0 || typeof body.value !== 'string')
                    throw Error('Invalid document identity');
                const head = Buffer.alloc(8);
                head.writeBigUInt64BE(BigInt(field));
                op = OP.document_identity;
                payload = Buffer.concat([head, Buffer.from(body.value, 'utf8')]);
            } else if (body.kind === 'hyphenate-exceptions' && route === 'command') {
                // One language's hyphenation exceptions written into \document: field 9,
                // its tag, NUL, then its words as typed.
                if (
                    typeof body.language !== 'string' ||
                    !/^[A-Za-z][A-Za-z0-9-]{0,62}$/.test(body.language) ||
                    typeof body.words !== 'string'
                )
                    throw Error('Invalid hyphenation exceptions');
                const head = Buffer.alloc(8);
                head.writeBigUInt64BE(9n);
                op = OP.document_identity;
                payload = Buffer.concat([
                    head,
                    Buffer.from(`${body.language}\0${body.words}`, 'utf8'),
                ]);
            } else if (body.kind === 'non-printing' && route === 'command') {
                // Which document layers do not print, written into \document: each by its
                // index, bottom first from 0, however many.
                if (
                    !Array.isArray(body.layers) ||
                    !body.layers.every((k) => Number.isSafeInteger(k) && k >= 0)
                )
                    throw Error('Invalid non-printing layers');
                op = OP.non_printing;
                count = body.layers.length;
                payload = Buffer.alloc(8 * count);
                body.layers.forEach((k, i) => payload.writeBigUInt64BE(BigInt(k), 8 * i));
            } else if (body.kind === 'use-input' && route === 'command') {
                // One input of a use (LANGUAGE §3): its value's expression, empty for the
                // artwork's default.
                if (typeof body.expression !== 'string') throw Error('Invalid use input');
                op = OP.use_input;
                payload = Buffer.concat([
                    leafId(body.use),
                    objectId(body.input),
                    Buffer.from(body.expression, 'utf8'),
                ]);
            } else if (body.kind === 'free-move' && route === 'command') {
                // Its index among its story's figures, the grip dragged (0 its box; free_drag.ts
                // dragWord), the pointer's displacement across and down in a gesture's steps
                // (edits/geometry.ts STEPS), then its story's id.
                const step = (n) => Number.isSafeInteger(n) && Math.abs(n) <= LIMIT.steps * 1e6;
                if (
                    typeof body.story !== 'string' ||
                    !body.story ||
                    body.story.includes('\0') ||
                    !Number.isSafeInteger(body.figure) ||
                    body.figure < 0 ||
                    !Number.isInteger(body.grip) ||
                    body.grip < 0 ||
                    body.grip > 63 ||
                    !step(body.dx) ||
                    !step(body.dy)
                )
                    throw Error('Invalid free move');
                const head = Buffer.alloc(32);
                head.writeBigUInt64BE(BigInt(body.figure));
                head.writeBigUInt64BE(BigInt(body.grip), 8);
                head.writeBigInt64BE(BigInt(body.dx), 16);
                head.writeBigInt64BE(BigInt(body.dy), 24);
                op = OP.free_move;
                payload = Buffer.concat([head, Buffer.from(body.story, 'utf8')]);
            } else if (body.kind === 'text-object-move' && route === 'command') {
                // An object in text carried to a text position (EDITOR_APP "Objects in text"): its
                // index among its story's figures, the position as a collapsed visual target (ten
                // ids, as a visual edit's), then its story's id.
                if (
                    typeof body.story !== 'string' ||
                    !body.story ||
                    body.story.includes('\0') ||
                    !Number.isSafeInteger(body.figure) ||
                    body.figure < 0 ||
                    !Array.isArray(body.target) ||
                    body.target.length !== 10
                )
                    throw Error('Invalid move of an object in text');
                const head = Buffer.alloc(88);
                head.writeBigUInt64BE(BigInt(body.figure));
                body.target.forEach((v, i) => head.writeBigUInt64BE(id(v), 8 + i * 8));
                op = OP.text_object_move;
                payload = Buffer.concat([head, Buffer.from(body.story, 'utf8')]);
            } else if (body.kind === 'text-object-delete' && route === 'command') {
                // An object in text deleted (EDITOR_APP "Objects in text"): its index among its
                // story's figures, 1 when the last key chose it standing apart, its publication, then its story's
                // id.
                if (
                    typeof body.story !== 'string' ||
                    !body.story ||
                    body.story.includes('\0') ||
                    !Number.isSafeInteger(body.figure) ||
                    body.figure < 0 ||
                    !id(body.publication) ||
                    (body.taking !== undefined && body.taking !== true)
                )
                    throw Error('Invalid deletion of an object in text');
                const head = Buffer.alloc(24);
                head.writeBigUInt64BE(BigInt(body.figure));
                head.writeBigUInt64BE(id(body.publication), 16);
                head.writeBigUInt64BE(body.taking ? 1n : 0n, 8);
                op = OP.text_object_delete;
                payload = Buffer.concat([head, Buffer.from(body.story, 'utf8')]);
            } else if (body.kind === 'text-object-set' && route === 'command') {
                // Options of an object in text (EDITOR_APP "Objects in text"): its figure, its
                // story's id, then each option's name and spelling, NUL after each.
                const name = (text) => typeof text === 'string' && !text.includes('\0');
                if (
                    !name(body.story) ||
                    !body.story ||
                    !Number.isSafeInteger(body.figure) ||
                    body.figure < 0 ||
                    !Array.isArray(body.options) ||
                    !body.options.length ||
                    body.options.some(
                        (pair) =>
                            !Array.isArray(pair) ||
                            pair.length !== 2 ||
                            !name(pair[0]) ||
                            !pair[0] ||
                            !name(pair[1]),
                    )
                )
                    throw Error('Invalid object options');
                const head = Buffer.alloc(8);
                head.writeBigUInt64BE(BigInt(body.figure));
                op = OP.text_object_set;
                payload = Buffer.concat([
                    head,
                    Buffer.from(
                        [body.story, ...body.options.flat()].map((part) => part + '\0').join(''),
                        'utf8',
                    ),
                ]);
            } else if (body.kind === 'use-place' && route === 'command') {
                // A use of an artwork placed on a page (LANGUAGE §3), with the inputs it
                // gives: each its name and expression, NUL after each.
                if (
                    !Array.isArray(body.inputs) ||
                    body.inputs.some(
                        (pair) =>
                            !Array.isArray(pair) ||
                            pair.length !== 2 ||
                            pair.some(
                                (part) => typeof part !== 'string' || !part || part.includes('\0'),
                            ),
                    )
                )
                    throw Error('Invalid use placement');
                op = OP.use_place;
                payload = Buffer.concat([
                    objectId(body.artwork),
                    pageId(body.pageId),
                    ...body.inputs.flat().map((part) => Buffer.from(`${part}\0`, 'utf8')),
                ]);
            } else if (body.kind === 'value-set' && route === 'command') {
                if (typeof body.expression !== 'string') throw Error('Invalid shared value');
                const expression = Buffer.from(body.expression, 'utf8');
                if (!expression.length) throw Error('A shared value is not empty');
                op = OP.value_set;
                payload = Buffer.concat([objectId(body.value), expression]);
            } else if (body.kind === 'font-add' && route === 'command') {
                // Each face's held font file's project path, with `#` and its index for a
                // face of a collection, NUL after each: every one becomes a \font as its face
                // describes itself, in one edit.
                if (
                    !Array.isArray(body.paths) ||
                    !body.paths.length ||
                    body.paths.some((p) => typeof p !== 'string' || !p || p.includes('\0'))
                )
                    throw Error('Invalid font files');
                op = OP.font_add;
                payload = Buffer.from(body.paths.map((p) => p + '\0').join(''), 'utf8');
            } else if (body.kind === 'value-fix' && route === 'command') {
                const starts = [...body.starts].sort((a, b) => a - b);
                if (
                    !starts.length ||
                    starts.length > 16 ||
                    starts.some((n) => !Number.isSafeInteger(n) || n < 0)
                )
                    throw Error('Invalid field positions');
                op = OP.value_fix;
                payload = Buffer.alloc(8 * starts.length);
                starts.forEach((n, i) => payload.writeBigUInt64BE(BigInt(n), i * 8));
            } else if (body.kind === 'graphic-paint' && route === 'command') {
                // A shape's fill, or a line's stroke, from a swatch: a named colour
                // (LANGUAGE §5).
                op = OP.graphic_paint;
                payload = Buffer.concat([leafId(body.graphic), objectId(body.color)]);
            } else if (body.kind === 'graphic-line' && route === 'command') {
                // One part of a shape's stroke, by its word, its overprint, or its paint as
                // CMYK, four shares in percent (LANGUAGE §5).
                const part = [
                    'width',
                    'dash',
                    'cap',
                    'join',
                    'position',
                    'start',
                    'end',
                    'overprint',
                    'cmyk',
                ].indexOf(body.part);
                if (
                    part < 0 ||
                    typeof body.value !== 'string' ||
                    !(
                        body.part === 'cmyk'
                            ? /^(?:\d{1,3}(?:\.\d{1,2})? ){3}\d{1,3}(?:\.\d{1,2})?$/
                            : /^[a-z0-9.-]{1,31}$/
                    ).test(body.value)
                )
                    throw Error('Invalid stroke part');
                const head = Buffer.alloc(8);
                head.writeBigUInt64BE(BigInt(part + 1));
                op = OP.graphic_line;
                payload = Buffer.concat([
                    leafId(body.graphic),
                    head,
                    Buffer.from(body.value, 'utf8'),
                ]);
            } else if (body.kind === 'box-edit' && route === 'command') {
                // One option of a frame's own paint, or a frame's or rectangle's corner
                // (LANGUAGE §5), or one edge's paint or width (§12): a colour's name or
                // none, or a length in points. With `style`, the box is a style's paragraph
                // box (§6), sixteen fields on, its inset and box-width among them.
                const edge = ['top', 'right', 'bottom', 'left'].indexOf(body.edge);
                const style = body.style === true;
                if (body.style !== undefined && body.style !== true)
                    throw Error('Invalid box option');
                const own =
                    body.field === 'vertical-align' ||
                    body.field === 'first-baseline' ||
                    body.field === 'column-rule'
                        ? body.edge !== undefined || style
                            ? -1
                            : body.field === 'vertical-align'
                              ? 30
                              : body.field === 'first-baseline'
                                ? 31
                                : 32
                        : body.field === 'shape' ||
                            body.field === 'path-side' ||
                            body.field === 'path-align' ||
                            body.field === 'path-effect'
                          ? body.edge !== undefined || style
                              ? -1
                              : ['shape', 'path-side', 'path-align', 'path-effect'].indexOf(
                                    body.field,
                                ) + 12
                          : body.field === 'edge-paint' || body.field === 'edge-width'
                            ? edge < 0
                                ? -1
                                : (body.field === 'edge-paint' ? 4 : 8) + edge
                            : body.edge !== undefined
                              ? -1
                              : [
                                    'fill',
                                    'stroke',
                                    'stroke-width',
                                    'corner',
                                    ...(style ? Array(8).fill(null) : []),
                                    ...(style ? ['inset', 'box-width'] : []),
                                ].indexOf(body.field);
                // One corner: 33 + k of a frame or rectangle, 37 + k of a
                // style's box, k clockwise from the top left; 41 + k side k of a style's box
                // inset, top, right, bottom, left.
                const corner = ['top-left', 'top-right', 'bottom-right', 'bottom-left'].indexOf(
                    body.corner,
                );
                const field =
                    body.corner !== undefined
                        ? body.field !== 'corner' || corner < 0 || body.edge !== undefined
                            ? -1
                            : (style ? 37 : 33) + corner
                        : INSET_SIDES.includes(body.field)
                          ? style && body.edge === undefined
                              ? 41 + INSET_SIDES.indexOf(body.field)
                              : -1
                          : own < 0
                            ? -1
                            : style
                              ? own + 16
                              : own;
                if (
                    field < 0 ||
                    typeof body.value !== 'string' ||
                    // A frame's shape may be `along:` a declared outline (text on a path);
                    // empty takes the box's own part away.
                    !/^(?:along:[A-Za-z_][A-Za-z0-9_-]{0,56}|[A-Za-z_][A-Za-z0-9_-]{0,62}|[0-9]{1,4}(?:\.[0-9]{1,4})?)?$/.test(
                        body.value,
                    )
                )
                    throw Error('Invalid box option');
                const head = Buffer.alloc(8);
                head.writeBigUInt64BE(BigInt(field));
                op = OP.box_edit;
                payload = Buffer.concat([leafId(body.box), head, Buffer.from(body.value, 'utf8')]);
            } else if (body.kind === 'counter-style' && route === 'command') {
                // A numbered kind's counter option in its `for:` style (LANGUAGE §8).
                const element = COUNTED.indexOf(body.element) + 1;
                const field = PARAGRAPH_OPTIONS.counter.indexOf(body.field ?? 'numbering');
                const kind = body.figureKind ?? '';
                if (
                    !element ||
                    field < 0 ||
                    !Number.isInteger(body.level) ||
                    body.level < 0 ||
                    body.level > 6 ||
                    typeof kind !== 'string' ||
                    kind.includes('\0') ||
                    typeof body.value !== 'string'
                )
                    throw Error('Invalid counter style');
                const head = Buffer.alloc(24);
                head.writeBigUInt64BE(BigInt(element));
                head.writeBigUInt64BE(BigInt(body.level), 8);
                head.writeBigUInt64BE(BigInt(field), 16);
                op = OP.counter_style;
                payload = Buffer.concat([head, wireName(kind), Buffer.from(body.value, 'utf8')]);
            } else if (body.kind === 'page-numbering' && route === 'command') {
                // A page producer's numbering: or start: (LANGUAGE §7).
                const field = ['numbering', 'start'].indexOf(body.field);
                if (field < 0 || typeof body.value !== 'string')
                    throw Error('Invalid page numbering');
                const head = Buffer.alloc(8);
                head.writeBigUInt64BE(BigInt(field));
                op = OP.page_numbering;
                payload = Buffer.concat([
                    producerId(body.owner),
                    head,
                    Buffer.from(body.value, 'utf8'),
                ]);
            } else if (body.kind === 'margin-text' && route === 'command') {
                // A header or footer (LANGUAGE "Headers and footers") of a page, a paginate or,
                // with no owner, the document: by slot (the value, then first, left, right and
                // rest), each null, 'none' or its text.
                const field = ['header', 'footer'].indexOf(body.field);
                const slots = body.slots;
                if (
                    field < 0 ||
                    !Array.isArray(slots) ||
                    slots.length !== 5 ||
                    slots.some((s) => !(s === null || s === 'none' || typeof s?.text === 'string'))
                )
                    throw Error('Invalid header or footer');
                let kinds = 0;
                const texts = [];
                slots.forEach((slot, k) => {
                    const kind = slot === null ? 0 : slot === 'none' ? 1 : 2;
                    const text = kind === 2 ? String(slot.text) : '';
                    if (text.includes('\0')) throw Error('Invalid header or footer');
                    kinds |= kind << (2 * k);
                    texts.push(text);
                });
                const head = Buffer.alloc(16);
                head.writeBigUInt64BE(BigInt(field));
                head.writeBigUInt64BE(BigInt(kinds), 8);
                op = OP.margin_text;
                payload = Buffer.concat([
                    body.owner ? producerId(body.owner) : wireName(''),
                    head,
                    Buffer.from(texts.join('\0'), 'utf8'),
                ]);
            } else if (body.kind === 'margin-typed' && route === 'command') {
                // Text typed on a page whose header or footer shows none or nothing: the field,
                // the page's index, then the text.
                const field = ['header', 'footer'].indexOf(body.field);
                if (
                    field < 0 ||
                    !Number.isSafeInteger(body.index) ||
                    body.index < 0 ||
                    typeof body.text !== 'string' ||
                    !body.text
                )
                    throw Error('Invalid typed header or footer');
                const head = Buffer.alloc(16);
                head.writeBigUInt64BE(BigInt(field));
                head.writeBigUInt64BE(BigInt(body.index), 8);
                op = OP.margin_typed;
                payload = Buffer.concat([head, Buffer.from(body.text, 'utf8')]);
            } else if (body.kind === 'decoration-field' && route === 'command') {
                // A running head or the page count at the end of an artwork frame's text
                // (LANGUAGE §8): its heading level (0 any), which and what it shows.
                const field = ['running-head', 'page-count'].indexOf(body.field);
                const which = ['', 'first', 'last'].indexOf(body.which ?? '');
                const show = ['label', 'number', 'title', 'label-title'].indexOf(
                    body.show ?? 'label',
                );
                const level = body.level ?? 0;
                if (
                    field < 0 ||
                    which < 0 ||
                    show < 0 ||
                    !Number.isInteger(level) ||
                    level < 0 ||
                    level > 6 ||
                    (field === 1 && (level || which || show))
                )
                    throw Error('Invalid decoration field');
                const head = Buffer.alloc(32);
                [field, level, which, show].forEach((value, i) =>
                    head.writeBigUInt64BE(BigInt(value), i * 8),
                );
                op = OP.decoration_field;
                // The artwork's text frame (none: its first) is the rest of the payload.
                const frame = objectId(body.frame ?? '', true);
                payload = Buffer.concat([
                    objectId(body.artwork),
                    head,
                    frame.subarray(8, 8 + Number(frame.readBigUInt64BE())),
                ]);
            } else if (body.kind === 'label-rename' && route === 'command') {
                op = OP.label_rename;
                payload = Buffer.concat([objectId(body.from), objectId(body.to)]);
            } else if (body.kind === 'story-style' && route === 'command') {
                op = OP.story_style;
                payload = Buffer.concat([storyId(body.story), objectId(body.style, true)]);
            } else if (body.kind === 'language' && route === 'command') {
                if (typeof body.value !== 'string') throw Error('Invalid language intention');
                const tag = Buffer.from(body.value, 'utf8');
                if (!tag.length) throw Error('Invalid language intention');
                if (
                    body.target !== undefined &&
                    (!Array.isArray(body.target) || body.target.length !== 10)
                )
                    throw Error('Invalid settings bookmark');
                op = OP.set_language;
                const prefix = Buffer.alloc(body.target ? 88 : 8);
                prefix.writeBigUInt64BE(body.target ? 1n : 0n);
                body.target?.forEach((v, i) => prefix.writeBigUInt64BE(id(v), 8 + i * 8));
                payload = Buffer.concat([prefix, tag]);
            } else if (body.kind === 'composition' && route === 'command') {
                const field = compositionField(body.field),
                    wire = compositionWireValue(body.field, body.value);
                if (field < 0 || wire === null) throw Error('Invalid composition intention');
                if (
                    body.target !== undefined &&
                    (!Array.isArray(body.target) || body.target.length !== 10)
                )
                    throw Error('Invalid settings bookmark');
                op = OP.set_composition;
                payload = Buffer.alloc(body.target ? 96 : 16);
                payload.writeBigUInt64BE(BigInt(field));
                payload.writeBigUInt64BE(compositionWord(wire), 8);
                body.target?.forEach((v, i) => payload.writeBigUInt64BE(id(v), 16 + i * 8));
            } else if (body.kind === 'composition-record' && route === 'command') {
                // The document style's composition record: these fields, or none to remove it.
                const fields = compositionPairs(body.fields);
                if (
                    body.target !== undefined &&
                    (!Array.isArray(body.target) || body.target.length !== 10)
                )
                    throw Error('Invalid settings bookmark');
                const head = Buffer.alloc(8),
                    target = Buffer.alloc(body.target ? 80 : 0);
                head.writeBigUInt64BE(BigInt(fields.length / 16));
                body.target?.forEach((v, i) => target.writeBigUInt64BE(id(v), i * 8));
                op = OP.composition_record;
                payload = Buffer.concat([head, fields, target]);
            } else if (body.kind === 'format') {
                op =
                    route === 'reveal'
                        ? body.component === true
                            ? OP.reveal_component
                            : OP.reveal_source
                        : route === 'format-state'
                          ? OP.format_state
                          : OP.set_format;
                // A question asks about each of its wrappers, a command or a reveal names one.
                const wrappers = route === 'format-state' ? body.wrappers : [body.wrapper];
                if (
                    !Array.isArray(wrappers) ||
                    !wrappers.length ||
                    wrappers.some((w) => !Number.isInteger(w) || w < 0 || w >= WRAPPERS.length) ||
                    new Set(wrappers).size !== wrappers.length ||
                    ![0, 1].includes(body.state)
                )
                    throw Error('Invalid formatting intention');
                asked = wrappers.map((wrapper) =>
                    selectionPayload(body, 120, 'formatting intention', wrapper, body.state),
                );
                payload = asked[0];
            } else if (body.kind === 'paragraph-kind' && route === 'command') {
                // Every paragraph the selection touches made a heading of `level` or body text, or
                // all of them one list, numbered list or quote: a format's selection, then the kind
                // in bits 0 to 7 and a heading's level in bits 8 to 15.
                const kind = PARAGRAPH_KINDS.indexOf(body.paragraph);
                if (
                    kind < 0 ||
                    (kind === 0
                        ? !Number.isInteger(body.level) || body.level < 1 || body.level > 6
                        : body.level !== undefined)
                )
                    throw Error('Invalid paragraph kind intention');
                op = OP.paragraph_kind;
                payload = selectionPayload(body, 128, 'paragraph kind intention');
                payload.writeBigUInt64BE(BigInt(kind) | (BigInt(body.level ?? 0) << 8n), 120);
            } else if (body.kind === 'paragraph-level' && route === 'command') {
                // List items or headings at the selection one level in or out: a format's selection,
                // then which of them by its number in bits 0 to 7, and bit 8 for in.
                const of = LEVELS_OF.indexOf(body.of);
                if (of < 0 || typeof body.deeper !== 'boolean')
                    throw Error('Invalid level command');
                op = OP.paragraph_level;
                payload = selectionPayload(body, 128, 'level command');
                payload.writeBigUInt64BE(BigInt(of) | (body.deeper ? 256n : 0n), 120);
            } else if (body.kind === 'table-edit' && route === 'command') {
                // A table command on the table the selection stands in: a format's selection, then
                // the operation by its number.
                const operation = TABLE_OPERATIONS.indexOf(body.operation);
                if (operation < 0) throw Error('Invalid table command');
                op = OP.table_edit;
                payload = selectionPayload(body, 128, 'table command');
                payload.writeBigUInt64BE(BigInt(operation), 120);
            } else if (body.kind === 'element-style' && route === 'command') {
                op = OP.element_style;
                payload = Buffer.concat([
                    selectionPayload(body, 120, 'element style'),
                    objectId(body.style, true),
                ]);
            } else if (body.kind === 'link-edit' && route === 'command') {
                // The links of the selection's text: a format's selection, then 1 to take them away,
                // else 0 and the target they take.
                if (
                    body.link !== null &&
                    !(typeof body.link === 'string' && body.link.isWellFormed())
                )
                    throw Error('Invalid link command');
                op = OP.link_edit;
                const head = selectionPayload(body, 128, 'link command');
                head.writeBigUInt64BE(body.link === null ? 1n : 0n, 120);
                payload = Buffer.concat([head, Buffer.from(body.link ?? '', 'utf8')]);
            } else if (body.kind === 'reference' && route === 'command') {
                if (body.call !== null && (!Array.isArray(body.call) || body.call.length !== 2))
                    throw Error('Invalid reference target');
                const [from, to] = body.call ?? [0, 0];
                const show = REFERENCE_SHOWS.indexOf(body.show);
                if (
                    !Number.isSafeInteger(from) ||
                    from < 0 ||
                    !Number.isSafeInteger(to) ||
                    (body.call && from >= to) ||
                    show < 0
                )
                    throw Error('Invalid reference target');
                op = OP.reference;
                const head = selectionPayload(body, 144, 'reference');
                head.writeBigUInt64BE(BigInt(from), 120);
                head.writeBigUInt64BE(BigInt(to), 128);
                head.writeBigUInt64BE(BigInt(show), 136);
                payload = Buffer.concat([head, objectId(body.name)]);
            } else if (body.kind === 'insert' && route === 'command') {
                // Source the editor spelled put at the selection: a format's selection, then where
                // it goes by its number and the source. Code takes literal text at a caret.
                const place = INSERT_PLACES.indexOf(body.place);
                if (
                    place < 0 ||
                    typeof body.text !== 'string' ||
                    (!body.text && body.place !== 'code') ||
                    !body.text.isWellFormed()
                )
                    throw Error('Invalid insert command');
                op = OP.insert;
                const head = insertSelection(body, 'insert command');
                payload = Buffer.concat([head, Buffer.from(body.text, 'utf8')]);
            } else if (body.kind === 'paragraph-leave' && route === 'command') {
                // Where the caret or selection now is, as a format's selection; without one, in no
                // text.
                op = OP.paragraph_leave;
                if (body.visual !== undefined) payload = selectionPayload(body, 120, 'caret');
            } else if (route === 'format-state') throw Error('Invalid command query');
            else if (body.kind === 'source') {
                op = OP.source_edit;
                payload = encodeChanges(body.changes, body.places);
                count = body.changes.length;
            } else if (body.kind === 'undo') op = OP.undo;
            else if (body.kind === 'redo') op = OP.redo;
            else if (body.kind === 'trust') op = OP.trust;
            else if (body.kind === 'export') op = OP.export_snapshot;
            else if (body.kind === 'mark') {
                op = OP.mark_snapshot;
                payload = Buffer.alloc(16);
                payload.writeBigUInt64BE(id(body.snapshot));
                if (typeof body.saved !== 'boolean') throw Error('Invalid checkpoint kind');
                payload.writeBigUInt64BE(body.saved ? 1n : 0n, 8);
            } else if (body.kind === 'visual') {
                op = OP.visual_edit;
                if (
                    !Array.isArray(body.target) ||
                    body.target.length !== 10 ||
                    !Number.isInteger(body.action) ||
                    body.action < 0 ||
                    body.action > 3 ||
                    !validFollowing(body) ||
                    typeof body.text !== 'string' ||
                    !body.text.isWellFormed() ||
                    (body.formats !== undefined && (body.action !== 0 || body.text === '')) ||
                    (body.taking !== undefined &&
                        (body.taking !== true ||
                            body.formats !== undefined ||
                            body.action === 1 ||
                            (body.action === 0 && body.text !== ''))) ||
                    (body.source !== undefined &&
                        (typeof body.source !== 'string' ||
                            !body.source.isWellFormed() ||
                            !body.source.length ||
                            body.action !== 0 ||
                            body.typing !== undefined))
                )
                    throw Error('Invalid visual intention');
                const text = Buffer.from(body.text, 'utf8');
                if (body.source !== undefined) pasted = Buffer.from(body.source, 'utf8');
                // How many formats, chosen at the caret for the text, stand before it, in the
                // action's word above it; bit 16, a deletion taking what the last key selected.
                const formats = typingFormats(body.formats);
                const action = String(
                    (pasted ? 4 : body.action) +
                        256 * formats.count +
                        (body.taking ? 65536 : 0) +
                        2 ** 24 * (body.following?.count ?? 0),
                );
                const head = Buffer.alloc(88);
                [...body.target, action].forEach((v, i) => head.writeBigUInt64BE(id(v), i * 8));
                payload = Buffer.concat([
                    head,
                    formats.records,
                    ...visualText(text, pasted, body.following?.inputs),
                ]);
            } else throw Error('Unknown application command');
            if (
                body.sourceFormat !== undefined &&
                body.sourceFormat !== 'readable' &&
                body.sourceFormat !== 'compact'
            )
                throw Error('Invalid generated source format');
            // A typed source edit, inserted text or a deletion names its typing run, whose
            // insertions, and whose deletions, share Undo steps (EDITOR_APP "Typing and
            // Undo"). Nothing else is typed (Enter is action 1).
            if (
                body.typing !== undefined &&
                (!Number.isSafeInteger(body.typing) ||
                    body.typing < 1 ||
                    !(body.kind === 'source' || (body.kind === 'visual' && body.action !== 1)))
            )
                throw Error('Invalid typing run');
            // How a gesture came by its lengths (EDITING "Written source"): typed ones say nothing.
            const given = [undefined, 'dragged', 'nudged', 'reached'].indexOf(body.given);
            if (given < 0 || (given && !POINTED.includes(op))) throw Error('Invalid gesture');
            const request = (bytes) =>
                worker.request(
                    op,
                    document,
                    sequence,
                    revision,
                    bytes,
                    count,
                    // Asked of every change; the operations that write declarations take it.
                    body.sourceFormat === 'compact' && FORMATTED.includes(op) ? 1 : 0,
                    body.typing ?? 0,
                    given,
                );
            // Each wrapper's state in the order asked, with the worker's status for it: one
            // refused leaves the others answered.
            if (route === 'format-state') {
                const formats = [];
                let read;
                for (const bytes of asked) {
                    read = await request(bytes);
                    formats.push({ status: read.status, ...read.format });
                }
                return answer(read, { formats });
            }
            const reply = await request(payload);
            if (route === 'reveal')
                return answer(reply, {
                    status: reply.status,
                    reveal: reply.reveal,
                    postSelection: reply.postSelection,
                    ...(reply.revealPage !== null ? { revealPage: reply.revealPage } : {}),
                });
            if (route !== 'command') {
                const read = answer(reply, {
                    status: reply.status,
                    composition: reply.composition,
                    ...(route === 'paragraph-settings'
                        ? {
                              // The page's target a source selection maps to.
                              reveal: reply.reveal,
                              ...(!reply.status ? paragraphScopes(reply.json) : {}),
                          }
                        : {}),
                });
                // The story asked about besides, with its own status whatever the paragraph's.
                if (story) {
                    const told = await worker.request(
                        OP.story_settings,
                        document,
                        sequence,
                        revision,
                        story,
                    );
                    read.story = { status: told.status, composition: told.composition };
                }
                return read;
            }
            // What of the pasted source is why it is not in the document, by its text.
            const { paste } = reply;
            if (paste) {
                if (!pasted || paste.to > pasted.length) throw Error('Invalid paste');
                reply.paste = {
                    reason: paste.reason,
                    problem: paste.problem,
                    name: pasted.subarray(paste.from, paste.to).toString('utf8'),
                };
            }
            adopt(reply);
        } else if (route === 'project-snapshot') {
            if (!portable) throw Error(projectError);
            if (
                id(body.revision) !== BigInt(current.revision) ||
                body.snapshot !== current.snapshot ||
                current.snapshot === '0'
            )
                throw Error('Project checkpoint changed before capture');
            const libraries = await usedLibraries();
            const { assets, warnings, release } = await usedAssets();
            const own = await portable.files();
            const carried = await portable.release(release);
            const project = await writeProjectEntries({
                source: current[SOURCE_PIECES].bytes.whole(),
                profile: portable.profile,
                fonts: own.fonts,
                licenses: [...own.licenses, ...carried.licenses],
                libraries,
                assets,
                catalogue: carried.catalogue,
            });
            return answer(current, {
                snapshot: current.snapshot,
                project: base64Encode(await encodeProject(project)),
                projectWarnings: warnings,
            });
        } else if (route === 'recovery-files') {
            if (id(body.revision) !== BigInt(current.revision))
                throw Error('Stale recovery source');
            return answer(current, {
                filesGeneration: current.filesGeneration,
                recoveryFiles: await projectFiles(),
            });
        } else if (route === 'preflight' || route === 'proof-export') {
            const svg = route === 'proof-export' && body.format === 'svg';
            // PDF/X-4 is dated by the editor's clock, whole seconds.
            const pdfx = route === 'proof-export' && body.format === 'pdfx';
            // Reflowable output (OUTPUT "HTML and EPUB"): dated alike, titled by the document's
            // name where it has no title of its own.
            const reflowable =
                route === 'proof-export' && (body.format === 'epub' || body.format === 'html');
            const title = reflowable ? Buffer.from(String(body.title ?? ''), 'utf8') : null;
            if (
                route === 'proof-export' &&
                ((body.format !== 'pdf' && !svg && !pdfx && !reflowable) ||
                    (svg
                        ? !Number.isSafeInteger(body.proofPage) || body.proofPage < 0
                        : body.proofPage !== undefined) ||
                    (reflowable
                        ? typeof body.title !== 'string' ||
                          !title.length ||
                          title.length > 255 ||
                          title.includes(0)
                        : body.title !== undefined) ||
                    (pdfx || reflowable
                        ? !Number.isSafeInteger(body.time) ||
                          body.time < 0 ||
                          body.time > 253402300799
                        : body.time !== undefined) ||
                    (body.problems !== undefined && body.problems !== true))
            )
                throw Error('Invalid proof format/page');
            // Export, then, last, whether a document with problems is written as
            // it composes (`problems: true`, the user's Export anyway) or refused.
            const words = route === 'preflight' ? 1 : svg || pdfx || reflowable ? 3 : 2;
            const payload = Buffer.alloc(words * 8 + (title?.length ?? 0));
            payload.writeBigUInt64BE(id(body.publication));
            if (svg) payload.writeBigUInt64BE(BigInt(body.proofPage), 8);
            if (pdfx || reflowable) payload.writeBigUInt64BE(BigInt(body.time), 8);
            if (words > 1) payload.writeBigUInt64BE(body.problems ? 1n : 0n, (words - 1) * 8);
            // The title follows the words.
            if (title) title.copy(payload, words * 8);
            const reply = await worker.request(
                route === 'preflight'
                    ? OP.preflight
                    : svg
                      ? OP.proof_svg
                      : pdfx
                        ? OP.proof_pdfx
                        : reflowable
                          ? body.format === 'epub'
                              ? OP.proof_epub
                              : OP.proof_html
                          : OP.proof_pdf,
                document,
                0,
                id(body.revision),
                payload,
            );
            return answer(reply, {
                status: reply.status,
                preflight: reply.preflight,
                proof: reply.proof,
                proofRefusal: reply.proofRefusal,
                pdfxWarnings: reply.pdfxWarnings,
                picturesAsText: reply.picturesAsText,
                proofPublication: reply.publication,
            });
        } else if (route === 'layout-facts') {
            const payload = Buffer.alloc(8);
            payload.writeBigUInt64BE(id(body.publication));
            const reply = await worker.request(
                OP.layout_facts,
                document,
                0,
                id(body.revision),
                payload,
            );
            return answer(reply, {
                status: reply.status,
                facts: reply.facts,
                factsPublication: reply.publication,
            });
        } else if (route === 'library-state') {
            if (id(body.revision) !== BigInt(current.revision))
                throw Error('Stale dependency query');
            return answer(current, { dependencies: await libraryState(body.drawn === true) });
        } else if (route === 'library-read') {
            const { files, assets } = JSON.parse(await libraryState());
            const named = [...files, ...assets.map((asset) => asset.path)];
            const index = named.indexOf(String(body.path));
            if (index < 0) throw Error('No such project file');
            return answer(current, {
                resource: {
                    sha256: '0'.repeat(64),
                    bytes: base64Encode(await libraryFile(index)),
                },
            });
        } else if (route === 'library-supply') {
            if (typeof body.path !== 'string' || typeof body.bytes !== 'string')
                throw Error('Invalid library file');
            const bytes = base64Decode(body.bytes);
            if (!bytes) throw Error('Noncanonical library');
            const reply = await supplyLibrary(body.path, bytes);
            // A refused image file names its problem; nothing else changes.
            if (reply.status && reply.refusalProblem)
                return {
                    ...commandState(),
                    status: reply.status,
                    refusalProblem: reply.refusalProblem,
                };
            if (reply.status) throw Error('Library file refused');
            previewCurrent = false;
            libraryGeneration++;
            adopt(reply);
            return commandState();
        } else if (route === 'language') {
            // A request `litryn lsp` answers too (EDITOR_APP "Operations"): the method and
            // its parameters go as they are, and so does the result.
            const { method, params } = body;
            if (typeof method !== 'string' || !params || typeof params !== 'object')
                throw Error('Invalid language request');
            const payload = Buffer.from(JSON.stringify({ method, params }));
            const reply = await worker.request(
                OP.language,
                document,
                0,
                id(body.revision),
                payload,
            );
            return answer(reply, { status: reply.status, answered: reply.json });
        } else if (route === 'explain') {
            if (
                body.target !== undefined &&
                (!Array.isArray(body.target) || body.target.length !== 10)
            )
                throw Error('Invalid explanation target');
            const payload = Buffer.alloc(body.target ? 88 : 8);
            payload.writeBigUInt64BE(id(body.publication));
            body.target?.forEach((v, i) => payload.writeBigUInt64BE(id(v), 8 + i * 8));
            const reply = await worker.request(OP.explain, document, 0, id(body.revision), payload);
            return answer(reply, { status: reply.status, explanation: reply.json });
        } else if (route === 'value-given') {
            // Each field's value start: the value an expression there gives,
            // as a fixed value writes it, with its UTF-16 range, or null.
            const starts = body.starts;
            if (
                !Array.isArray(starts) ||
                !starts.length ||
                starts.some((n) => !Number.isSafeInteger(n) || n < 0)
            )
                throw Error('Invalid value starts');
            const payload = Buffer.alloc(8 * starts.length);
            starts.forEach((n, i) => payload.writeBigUInt64BE(BigInt(n), 8 * i));
            const reply = await worker.request(
                OP.value_given,
                document,
                0,
                id(body.revision),
                payload,
            );
            const given = reply.status ? null : JSON.parse(reply.json).given;
            const entry = (g) =>
                g === null ||
                (Array.isArray(g) &&
                    g.length === 3 &&
                    typeof g[0] === 'string' &&
                    Number.isSafeInteger(g[1]) &&
                    Number.isSafeInteger(g[2]) &&
                    g[1] >= 0 &&
                    g[2] >= g[1]);
            if (
                given &&
                (!Array.isArray(given) || given.length !== starts.length || !given.every(entry))
            )
                throw Error('Invalid value-given reply');
            return answer(reply, { status: reply.status, ...(given ? { given } : {}) });
        } else if (route === 'find') {
            // Find's matches (EDITOR_APP "Find"): each one's UTF-16 from and to, in order.
            const ranges = body.ranges;
            if (
                !Array.isArray(ranges) ||
                !ranges.length ||
                ranges.length > FIND_MATCHES ||
                ranges.some(
                    (r, i) =>
                        !Array.isArray(r) ||
                        r.length !== 2 ||
                        !r.every((n) => Number.isSafeInteger(n) && n >= 0) ||
                        r[0] >= r[1] ||
                        (i && r[0] < ranges[i - 1][1]),
                )
            )
                throw Error('Invalid find ranges');
            const payload = Buffer.alloc(16 * ranges.length);
            ranges.forEach(([from, to], i) => {
                payload.writeBigUInt64BE(BigInt(from), 16 * i);
                payload.writeBigUInt64BE(BigInt(to), 16 * i + 8);
            });
            const reply = await worker.request(OP.find, document, 0, id(body.revision), payload);
            const found = reply.status ? null : JSON.parse(reply.json);
            return answer(reply, { status: reply.status, ...(found ? { found } : {}) });
        } else if (route === 'text-objects') {
            const reply = await worker.request(OP.text_objects, document, 0, id(body.revision));
            return answer(reply, { status: reply.status, objects: reply.json });
        } else if (route === 'outline') {
            const reply = await worker.request(OP.outline, document, 0, id(body.revision));
            return answer(reply, { status: reply.status, outline: reply.json });
        } else if (route === 'extract-text') {
            if (!Array.isArray(body.target) || body.target.length !== 10)
                throw Error('Invalid clipboard selection');
            const payload = Buffer.alloc(80);
            body.target.forEach((value, i) => payload.writeBigUInt64BE(id(value), i * 8));
            const reply = await worker.request(
                OP.extract_text,
                document,
                0,
                id(body.revision),
                payload,
            );
            return answer(reply, {
                status: reply.status,
                clipboard: reply.clipboard,
                clipboardSource: reply.clipboardSource,
            });
        } else if (route === 'publishing-state') {
            const reply = await worker.request(OP.publishing_state, document, 0, id(body.revision));
            return answer(reply, {
                status: reply.status,
                ...graphAnswer(reply.publishing, body.held),
            });
        } else if (route === 'render') {
            sectionsOf(body);
            // Completing the shown publication (PUBLISHING "Pending pages"): the pages near where
            // the page looks; only a whole publication's sections have any.
            if (
                body.complete !== undefined &&
                (body.complete !== true ||
                    body.sections !== true ||
                    updateMode !== 'sections' ||
                    (body.story !== undefined ? body.story : selectedStory))
            )
                throw Error('Invalid completion request');
            if (id(body.revision) !== BigInt(current.revision)) throw Error('Stale render request');
            if (body.context !== undefined || body.region !== undefined)
                throw Error('Regional inspection is unsupported');
            if (
                body.story !== undefined &&
                body.story !== null &&
                (typeof body.story !== 'string' ||
                    // A frame's own text is the story `@` and the frame's id.
                    !/^@?[A-Za-z_][A-Za-z_0-9-]*$|^@@(?:frame|paginate)[1-9][0-9]*$/.test(
                        body.story,
                    ) ||
                    body.story.includes('--') ||
                    ['none', 'auto', 'true', 'false'].includes(body.story))
            )
                throw Error('Invalid story identity');
            // The artifact shown stays current while a render of its own selection is made (a
            // completion's, a page asked for): it shows the revision still. Another story's is
            // not current until it comes.
            if (body.story !== undefined && body.story !== selectedStory) previewCurrent = false;
            if (body.story !== undefined) selectedStory = body.story;
            await prepare(sectionsOf(body), body.complete !== undefined);
        } else throw Error('Unknown operation');
        return commandState();
    }
    return {
        snapshot,
        post,
        serve,
        inspection,
        get artifact() {
            return artifact;
        },
        get current() {
            return current;
        },
        // The current source's bytes, never encoded for the asking.
        get source() {
            return current[SOURCE_PIECES].bytes.whole();
        },
        get template() {
            return template;
        },
    };
}
