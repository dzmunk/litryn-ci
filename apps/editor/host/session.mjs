import { base64Text, writeProjectEntries, encodeProject } from './project.mjs';
import { compareProjectProfile } from './project.mjs';
import { projectProfile } from './project_profile.mjs';
import { VERSION, OP, COMPOSITION_FIELD } from './protocol_constants.mjs';
// Session metadata and request mapping shared by process and browser hosts.
// Source, history, command receipts and edit authority remain owned by C.
import { Buffer } from 'buffer';
import { shell, verifySections, snapshotVersion } from './sections.mjs';
import { encodeChanges } from './protocol.mjs';
import { compositionWireValue } from './composition_values.mjs';
const UINT64 = (1n << 64n) - 1n;
const id = (value) => {
    if (typeof value !== 'string' || !/^\d{1,20}$/.test(value) || BigInt(value) > UINT64)
        throw Error('Invalid integer identity');
    return BigInt(value);
};
const frameFields = ['x', 'y', 'width', 'height', 'inset', 'gutter'];
// Composition intentions name one settable source field; records are not values.
const COMPOSITION_RECORDS = ['word-spacing', 'glyph-scaling', 'letter-spacing', 'scoring'];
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
const objectId = (value, empty = false) => {
    if (
        typeof value !== 'string' ||
        // One optional qualifier names a library's style; the native owner decides admission.
        (!(empty && value === '') &&
            (value.length > 63 ||
                !/^[A-Za-z_][A-Za-z0-9_-]*(?:\.[A-Za-z_][A-Za-z0-9_-]*)?$/.test(value)))
    )
        throw Error('Invalid publication object ID');
    const bytes = Buffer.alloc(64);
    bytes.write(value, 'ascii');
    return bytes;
};
// A style a declaration command edits: a name, or the `#N` (`library.#N`) of a `for:` style
// with no name of its own. A story's style is always a name.
const styleId = (value) => {
    if (typeof value === 'string' && /^(?:[A-Za-z_][A-Za-z0-9_-]*\.)?#[0-9]{1,6}$/.test(value)) {
        const bytes = Buffer.alloc(64);
        bytes.write(value, 'ascii');
        return bytes;
    }
    return objectId(value);
};
// A drawn shape or an image: `#N` for node N of this revision (neither has an id); a new one has
// none.
const leafId = (value, create = false) => {
    if (typeof value !== 'string' || (create ? value !== '' : !/^#[0-9]{1,6}$/.test(value)))
        throw Error('Invalid publication object key');
    const bytes = Buffer.alloc(64);
    bytes.write(value, 'ascii');
    return bytes;
};
// A page or a paginate: its id, or `@pageN` or `@paginateN` when it has none (a name no source
// can spell; the native owner resolves it in the request's revision).
const producerId = (value) =>
    typeof value === 'string' && /^@(?:page|paginate)[1-9][0-9]{0,5}$/.test(value)
        ? Buffer.concat([Buffer.from(value, 'ascii'), Buffer.alloc(64 - value.length)])
        : objectId(value);
// A paginate's text: its id, or `@@paginateN` for a paginate without one.
const storyId = (value) =>
    typeof value === 'string' && /^@@paginate[1-9][0-9]{0,5}$/.test(value)
        ? Buffer.concat([Buffer.from(value, 'ascii'), Buffer.alloc(64 - value.length)])
        : objectId(value);
// Pages also include generated occurrences: @flow/N (derived, never source), an id-less flow's
// @@paginateN/N.
const pageId = (value) =>
    typeof value === 'string' &&
    /^@(?:@paginate[1-9][0-9]{0,5}|[A-Za-z_][A-Za-z0-9_-]{0,58})\/[1-9][0-9]{0,3}$/.test(value)
        ? Buffer.concat([Buffer.from(value, 'ascii'), Buffer.alloc(64 - value.length)])
        : producerId(value);
const frameLengths = (values) => {
    if (
        !values ||
        typeof values !== 'object' ||
        Array.isArray(values) ||
        Object.keys(values).some((key) => !frameFields.includes(key))
    )
        throw Error('Invalid frame fields');
    let fields = 0;
    const bytes = Buffer.alloc(96);
    frameFields.forEach((key, i) => {
        const value = values[key];
        let numerator = 0n,
            denominator = 1n;
        if (value !== undefined) {
            if (
                !value ||
                typeof value !== 'object' ||
                Array.isArray(value) ||
                Object.keys(value).some((key) => !['numerator', 'denominator'].includes(key))
            )
                throw Error('Invalid exact frame length');
            numerator = id(value.numerator);
            denominator = id(value.denominator);
            let a = numerator,
                b = denominator;
            while (b) {
                const remainder = a % b;
                a = b;
                b = remainder;
            }
            if (!denominator || a !== 1n)
                throw Error('Frame lengths must be reduced nonnegative inches');
            fields |= 1 << i;
        }
        bytes.writeBigUInt64BE(numerator, i * 16);
        bytes.writeBigUInt64BE(denominator, i * 16 + 8);
    });
    return { fields, bytes };
};
// Linear in the text: a repeated group overflowed V8's regex stack on a file of a few megabytes.
const BASE64 = { test: (text) => text.length % 4 === 0 && /^[A-Za-z0-9+/]*={0,2}$/.test(text) };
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
            Buffer.byteLength(file.path) > 255 ||
            typeof file.bytes !== 'string' ||
            !BASE64.test(file.bytes)
        )
            throw Error('Invalid project file');
        if (paths.has(file.path)) throw Error('Project file named twice: ' + file.path);
        paths.add(file.path);
        const bytes = Buffer.from(file.bytes, 'base64');
        if (bytes.toString('base64') !== file.bytes) throw Error('Noncanonical project file bytes');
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
// The image request (protocol 62): id 0, page 64, operation 128, digest 136, x y width height 168,
// specified 264, fit 272, content-align 280, window 288, 384 bytes, then any PNG. Every field an
// operation does not use is its canonical zero: a length 0/1, an id or digest all zero.
const imageSize = 384;
const IMAGE_OPERATIONS = ['create', 'update', 'fit-once', 'crop', 'fit'];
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
    // An image has no id (LANGUAGE_12 §3): a new one is asked for with none, an existing one by
    // its node, `#N`.
    if (
        operation === 0
            ? body.imageId !== ''
            : typeof body.imageId !== 'string' || !/^#[0-9]{1,6}$/.test(body.imageId)
    )
        throw Error('Invalid image');
    leafId(body.imageId, operation === 0).copy(bytes);
    bytes.writeBigUInt64BE(BigInt(operation), 128);
    for (let i = 0; i < 4; ++i) {
        bytes.writeBigUInt64BE(1n, 176 + i * 24);
        bytes.writeBigUInt64BE(1n, 296 + i * 24);
    }
    if (body.operation === 'fit-once') return bytes;
    if (body.operation === 'crop') {
        // The window in crop space, and the image's x, y and width there.
        if (
            !Array.isArray(body.window) ||
            body.window.length !== 4 ||
            !Array.isArray(body.placed) ||
            body.placed.length !== 3
        )
            throw Error('Invalid image crop');
        body.window.forEach((q, i) => signedLength(q, bytes, 288 + i * 24, 'image crop'));
        body.placed.forEach((q, i) => signedLength(q, bytes, 168 + i * 24, 'image crop'));
        if (
            [body.window[2], body.window[3], body.placed[2]].some(
                (q) => q.negative || BigInt(q.numerator) === 0n,
            )
        )
            throw Error('Invalid image crop size');
        return bytes;
    }
    if (body.operation === 'fit') {
        // None clears the group's fit and content-align; a fit takes a position, centre by default.
        const fit = IMAGE_FITS.indexOf(body.fit);
        const align =
            body.contentAlign === undefined ? 4 : CONTENT_POSITIONS.indexOf(body.contentAlign);
        if (fit < 0 || align < 0 || (fit === 0 && body.contentAlign !== undefined))
            throw Error('Invalid image fit');
        bytes.writeBigUInt64BE(BigInt(fit), 272);
        if (fit) bytes.writeBigUInt64BE(BigInt(align), 280);
        return bytes;
    }
    pageId(body.pageId).copy(bytes, 64);
    if (
        typeof body.digest !== 'string' ||
        !/^[0-9a-f]{64}$/.test(body.digest) ||
        !Array.isArray(body.lengths) ||
        body.lengths.length !== 4
    )
        throw Error('Invalid image fields');
    Buffer.from(body.digest, 'hex').copy(bytes, 136);
    // At most one of width and height scales the image; neither is its natural size.
    let specified = 0;
    for (let i = 0; i < 4; ++i) {
        if (i >= 2 && body.lengths[i] === null) continue;
        if (i >= 2) {
            specified |= i === 2 ? 1 : 2;
            if (body.lengths[i]?.negative || body.lengths[i]?.numerator === '0')
                throw Error('Invalid image size');
        }
        signedLength(body.lengths[i], bytes, 168 + i * 24);
    }
    if (specified === 3) throw Error('An image takes width or height, not both');
    bytes.writeBigUInt64BE(BigInt(specified), 264);
    if (body.png === undefined) return bytes;
    if (typeof body.png !== 'string' || !body.png.length || !base64Text(body.png))
        throw Error('Invalid image bytes');
    const png = Buffer.from(body.png, 'base64');
    if (png.toString('base64') !== body.png) throw Error('Invalid image bytes');
    return Buffer.concat([bytes, png]);
};

const graphicPayload = (body) => {
    const operation = ['create', 'update'].indexOf(body.operation);
    if (operation < 0) throw Error('Invalid graphic operation');
    const bytes = Buffer.alloc(288);
    leafId(body.graphicId, operation === 0).copy(bytes, 0);
    bytes.writeBigUInt64BE(BigInt(operation), 128);
    pageId(body.pageId).copy(bytes, 64);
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
    bytes.writeBigUInt64BE(BigInt(shape), 136);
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
        bytes.writeBigUInt64BE(n, 144 + 24 * j);
        bytes.writeBigUInt64BE(d, 152 + 24 * j);
        bytes.writeBigUInt64BE(q.negative ? 1n : 0n, 160 + 24 * j);
    });
    body.rgb.forEach((v, j) => {
        if (!Number.isInteger(v) || v < 0 || v > 255) throw Error('Invalid sRGB color');
        bytes.writeBigUInt64BE(BigInt(v), 264 + 8 * j);
    });
    return bytes;
};
// Tree subjects are authored ids, or #N for an unnamed position leaf of this revision.
const TREE_ACTIONS = [
    'move',
    'group',
    'ungroup',
    'rename',
    'translate',
    'delete',
    'front',
    'back',
    'set',
    'materialize',
    'copy',
    // The mask tool, a master page applied and a decoration detached (protocol 124).
    'mask',
    'page-copy',
    'detach',
];
const TREE_FIELDS = [
    'position',
    'rotation',
    'scale',
    'origin',
    'clip',
    'mask',
    'opacity',
    'matrix',
    'box',
    'fit',
    'content-align',
    'blend',
    'shadow',
    'glow',
    'feather',
    'wrap',
    'wrap-gap',
    'wrap-side',
    'skew',
    'arrange',
    'columns',
    'rows',
    'gap',
];
// A shadow's or a glow's parts (LANGUAGE_12 §5), as `specified` names them; `effect` is the option.
const SHADE_PARTS = ['paint', 'offset', 'blur', 'opacity', 'effect'];
const treeSubject = (value, optional = false) => {
    if (optional && (value === undefined || value === '')) return Buffer.alloc(64);
    if (
        typeof value !== 'string' ||
        !/^(?:#[0-9]{1,5}|@?[A-Za-z_@][A-Za-z_0-9/@-]{0,61})$/.test(value)
    )
        throw Error('Invalid page tree subject');
    const bytes = Buffer.alloc(64);
    bytes.write(value, 'latin1');
    return bytes;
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
// The 160 bytes after the three names: field, clear, two ratios, width, height, two reserved
// zero words, specified, rgb. `set` takes one field and its value, or null to remove the field;
// `specified` carries a shadow's or glow's part and `rgb` a paint given as { rgb }.
const treeExtra = (body) => {
    const extra = Buffer.alloc(160);
    extra.writeBigUInt64BE(1n, 24);
    extra.writeBigUInt64BE(1n, 48);
    extra.writeBigUInt64BE(1n, 72);
    extra.writeBigUInt64BE(1n, 96);
    const ratio = (slot, value) => signedLength(value, extra, 16 + slot * 24, 'page tree ratio');
    const length = (slot, value) => signedLength(value, extra, 64 + slot * 24, 'page tree length');
    if (body.action === 'set') {
        const field = TREE_FIELDS.indexOf(body.field);
        if (field < 0) throw Error('Invalid page tree field');
        extra.writeBigUInt64BE(BigInt(field));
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
        if (body.value === null) {
            extra.writeBigUInt64BE(1n, 8);
            return { extra };
        }
        const value = body.value;
        if (
            body.field === 'rotation' ||
            body.field === 'skew' ||
            body.field === 'opacity' ||
            body.field === 'columns' ||
            body.field === 'rows'
        )
            ratio(0, value);
        else if (body.field === 'scale') {
            if (!Array.isArray(value) || value.length !== 2) throw Error('Invalid page tree ratio');
            ratio(0, value[0]);
            ratio(1, value[1]);
        } else if (body.field === 'position' || body.field === 'origin') {
            if (!Array.isArray(value) || value.length !== 2) throw Error('Invalid page tree value');
            return { extra, dx: value[0], dy: value[1] };
        } else if (body.field === 'feather' || body.field === 'wrap-gap' || body.field === 'gap') {
            // A feather's length, a wrap's gap or an arrangement's, in the first length slot.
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
    // The mask tool: `name` the artwork, or null to take the mask away.
    if (body.action === 'mask' && body.value === null) extra.writeBigUInt64BE(1n, 8);
    return { extra };
};
export const treePayload = (body, subjects) => {
    const action = TREE_ACTIONS.indexOf(body.action);
    if (action < 0) throw Error('Invalid page tree action');
    const { extra, dx, dy, name } = treeExtra(body);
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
        treeSubject(body.before, true),
        objectId(body.name ?? name ?? '', true),
        extra,
        ...subjects,
    ]);
};
export const digest = async (bytes) =>
    [...new Uint8Array(await crypto.subtle.digest('SHA-256', bytes))]
        .map((n) => n.toString(16).padStart(2, '0'))
        .join('');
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
    updateMode = 'sections',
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
        busy = false,
        artifact = null,
        previewCurrent = false;
    let lastOpen = null,
        nameVersion = 0n,
        lastRename = null;
    let current = await worker.request(1, document, 0, 0, starter);
    if (current.status) {
        worker.close();
        throw Error('Starter source refused');
    }
    current = await worker.request(8, document, 1, current.revision);
    const initial = await worker.request(6, document, 0, current.revision, Buffer.alloc(0));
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
    const libraryState = async () => {
        const reply = await worker.request(OP.library_state, document, 0, current.revision);
        if (reply.status || !reply.commandSchema) throw Error('Dependencies unavailable');
        return reply.commandSchema;
    };
    const libraryFile = async (index) => {
        const payload = Buffer.alloc(8);
        payload.writeBigUInt64BE(BigInt(index));
        const reply = await worker.request(OP.library_get, document, 0, current.revision, payload);
        if (reply.status || !reply.resource) throw Error('Library file unavailable');
        return Buffer.from(reply.resource.bytes, 'base64');
    };
    // The files this document's \use declarations resolve to: its dependency closure.
    const usedLibraries = async () => {
        const state = JSON.parse(await libraryState());
        const used = new Set(state.uses.filter((u) => u.status === 'ready').map((u) => u.path));
        // A book's included files are its sources too (LANGUAGE_12 §7): a project carries them.
        for (const included of state.includes ?? [])
            if (included.status === 'ready') used.add(included.path);
        const out = [];
        for (const [index, path] of state.files.entries())
            if (used.has(path)) out.push({ path, bytes: await libraryFile(index) });
        return out;
    };
    // The files this document's declarations locate: the rest of its closure. They follow the
    // libraries in the native listing, in bank order.
    const usedAssets = async () => {
        const state = JSON.parse(await libraryState());
        const out = [];
        for (const [index, asset] of state.assets.entries())
            if (asset.used)
                out.push({
                    path: asset.path,
                    sha256: asset.sha256,
                    bytes: await libraryFile(state.files.length + index),
                });
        return out;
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
                'problems',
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
                publication: reply.publication,
                sections: reply.sectionView,
                sectionUnits: reply.sectionUnits,
                sectionRoot: reply.sectionRoot,
            };
            previewCurrent = true;
        }
        delete current.html;
        delete current.sections;
        delete current.sectionView;
        delete current.sectionUnits;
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
            out.push({ path, bytes: (await libraryFile(index)).toString('base64') });
        return out;
    };
    const snapshot = () => ({
        ...current,
        name,
        nameVersion: String(nameVersion),
        build: manifest.commit,
        buildDirty: manifest.dirty,
        workerBuild: manifest.workerSha256,
        policies: manifest.policies,
        fonts: fontIdentities,
        projectProfile: portable?.profile.toString('base64') ?? null,
        projectError,
        libraryGeneration,
        book: bookContext,
        selectedStory,
        compositionView: selectedStory ? `Story — ${selectedStory}` : 'Publication',
        publicationUpdate: updateMode,
        protocols: { app: 7, inspection: 16, abi: 13, worker: VERSION },
        artifact: artifact
            ? {
                  url: `artifact/${artifact.document}/${artifact.generation}/index.html`,
                  revision: artifact.revision,
                  publication: artifact.publication,
                  generation: artifact.generation,
                  sections: !!artifact.sections,
              }
            : null,
        preview:
            previewCurrent &&
            artifact?.revision === current.revision &&
            artifact?.document === current.document
                ? 'current'
                : current.authorized
                  ? 'outdated'
                  : 'untrusted',
    });

    async function post(route, body) {
        if (route === 'lease') {
            if (typeof body.writer !== 'string' || !/^[-a-zA-Z0-9]{20,80}$/.test(body.writer))
                throw Error('Invalid writer identity');
            if (typeof body.page !== 'string' || !/^[-a-zA-Z0-9]{20,80}$/.test(body.page))
                throw Error('Invalid page identity');
            if (busy) return refuse(409, 'Native work is finishing. Retry connection.');
            if (writerPage && writerPage !== body.page && body.takeover !== true)
                return refuse(
                    409,
                    'This document is already open for writing in another tab. Explicit takeover is required.',
                );
            writer = body.writer;
            writerPage = body.page;
            // A new page instance gets a fresh native publication, never the stops
            // retained by the page it replaced. Document consent remains session-owned; an
            // untrusted document composes too, each Lua call a needs-trust stand-in.
            {
                busy = true;
                try {
                    previewCurrent = false;
                    adopt(
                        await worker.request(
                            selectedStory ? OP.prepare_story : OP.prepare,
                            document,
                            0,
                            current.revision,
                            selectedStory ? storyPayload(selectedStory, false) : Buffer.alloc(0),
                        ),
                        true,
                    );
                } finally {
                    busy = false;
                }
            }
            return snapshot();
        }
        if (body.writer !== writer || body.page !== writerPage || !writer)
            return refuse(403, 'Writer lease revoked or required');
        if (route === 'release') {
            writer = null;
            writerPage = null;
            return { released: true };
        }
        if (busy) return refuse(409, 'A native command is in flight');
        const lifecycle = route === 'open' || route === 'new';
        if (
            id(body.document) !== document &&
            !(lifecycle && lastOpen?.from === body.document && lastOpen.sequence === body.sequence)
        )
            return refuse(409, 'Document changed');
        busy = true;
        try {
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
                    if (typeof body.bytes !== 'string' || !base64Text(body.bytes))
                        throw Error('Invalid uploaded bytes');
                    bytes = Buffer.from(body.bytes, 'base64');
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
                for (const group of ['libraries', 'assets'])
                    if (
                        body[group] !== undefined &&
                        (route !== 'open' || !Array.isArray(body[group]))
                    )
                        throw Error('Invalid project files');
                // Libraries first, then the files images and fonts name: the bank's order.
                const files = [...(body.libraries ?? []), ...(body.assets ?? [])];
                // One file of a book (LANGUAGE_12 §7): the main file is one of these files.
                if (
                    body.book !== undefined &&
                    (route !== 'open' ||
                        typeof body.book !== 'string' ||
                        typeof body.bookPath !== 'string' ||
                        body.bookPath === body.book ||
                        !/^[A-Za-z0-9._-]+(?:\/[A-Za-z0-9._-]+)*\.litryn$/.test(body.bookPath) ||
                        body.bookPath.split('/').some((part) => part === '.' || part === '..') ||
                        !(body.libraries ?? []).some((file) => file?.path === body.book))
                )
                    throw Error('Invalid book');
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
                            ]),
                        ),
                        payload,
                    ]),
                );
                const repeat =
                    lastOpen?.from === body.document && lastOpen.sequence === body.sequence;
                if (repeat && lastOpen.fingerprint !== fingerprint)
                    throw Error('Lifecycle identity reused with different contents');
                const target = repeat ? lastOpen.target : document + 1n;
                const candidate = await worker.request(
                    operation,
                    target,
                    sequence,
                    revision,
                    payload,
                );
                lastOpen = { from: body.document, sequence: body.sequence, target, fingerprint };
                if (candidate.status) {
                    // The current document is unchanged; a refused file is named.
                    adopt(candidate);
                    return {
                        ...snapshot(),
                        refusedFile:
                            candidate.refusedFile === null
                                ? null
                                : (files[candidate.refusedFile]?.path ?? null),
                        imageRefusal: candidate.imageRefusal,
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
                    bookContext = null;
                    if (body.book !== undefined) await joinBook();
                    if (route === 'new')
                        adopt(await worker.request(8, document, 1, current.revision));
                } else {
                    adopt(candidate);
                    // A repeated Open names the same book (the fingerprint holds it): joining
                    // again changes nothing natively.
                    if (body.book !== undefined) await joinBook();
                }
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
                    if (joined.status) throw Error('Book refused');
                    adopt(joined);
                    bookContext = { main: body.book, path: body.bookPath };
                }
            } else if (
                route === 'command' ||
                route === 'format-state' ||
                route === 'composition-state' ||
                route === 'paragraph-settings' ||
                route === 'style-settings' ||
                route === 'reveal'
            ) {
                const sequence = route === 'command' ? id(body.sequence) : 0n,
                    revision = id(body.revision);
                let op,
                    payload = Buffer.alloc(0),
                    count = 0;
                if (route === 'composition-state') op = 15;
                else if (route === 'paragraph-settings') {
                    if (!Array.isArray(body.target) || body.target.length !== 10)
                        throw Error('Missing native selection');
                    op = OP.paragraph_settings;
                    payload = Buffer.alloc(80);
                    body.target.forEach((v, i) => payload.writeBigUInt64BE(id(v), i * 8));
                } else if (route === 'style-settings') {
                    op = OP.style_settings;
                    payload = styleId(body.style);
                } else if (body.kind === 'style-preset' && route === 'command') {
                    if (!Number.isInteger(body.preset) || body.preset < 0 || body.preset > 2)
                        throw Error('Invalid named style preset');
                    const value = Buffer.alloc(8);
                    value.writeBigUInt64BE(BigInt(body.preset));
                    op = OP.style_preset;
                    payload = Buffer.concat([objectId(body.style), value]);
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
                        // `size:`: a named paper 1 to 8 (a3 … tabloid) or 0 for none, in the
                        // columns word (protocol 129).
                        (field === 13
                            ? !Number.isInteger(body.columns) ||
                              body.columns < 0 ||
                              body.columns > 8 ||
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
                                      body.columns > 16 ||
                                      body.value !== undefined
                                    : body.columns !== undefined || body.value === undefined))
                    )
                        throw Error('Invalid flow change');
                    const tail = Buffer.alloc(32);
                    tail.writeBigUInt64BE(BigInt(field));
                    frameLengths({ x: body.value ?? { numerator: '0', denominator: '1' } })
                        .bytes.subarray(0, 16)
                        .copy(tail, 8);
                    // `column-balance` rides in the columns word: 1 on, 0 off.
                    tail.writeBigUInt64BE(
                        BigInt(field === 8 ? +body.balance : (body.columns ?? 0)),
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
                        body.columns > 16 ||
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
                        values = frameLengths(body.values);
                    if (!values.fields) throw Error('No frame fields selected');
                    op = OP.frame_geometry;
                    const fields = Buffer.alloc(8);
                    fields.writeBigUInt64BE(BigInt(values.fields));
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
                    if (!Array.isArray(body.decorations) || body.decorations.length > 64)
                        throw Error('Invalid decorations');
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
                } else if (
                    (body.kind === 'frame-create' || body.kind === 'frame-auto') &&
                    route === 'command'
                ) {
                    const values = frameLengths(body.values);
                    if (
                        values.fields !== 63 ||
                        !Number.isInteger(body.columns) ||
                        body.columns < 1 ||
                        body.columns > 16
                    )
                        throw Error('Invalid complete frame geometry');
                    op = body.kind === 'frame-auto' ? OP.frame_auto : OP.frame_create;
                    const tail = Buffer.alloc(8);
                    tail.writeBigUInt64BE(BigInt(body.columns));
                    payload = Buffer.concat([
                        body.kind === 'frame-auto' ? Buffer.alloc(64) : objectId(body.frame),
                        pageId(body.pageId),
                        objectId(body.story, body.kind === 'frame-auto'),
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
                    (body.kind === 'style-composition' || body.kind === 'paragraph-composition') &&
                    route === 'command'
                ) {
                    const field = compositionField(body.field),
                        wire = body.inherit ? 0 : compositionWireValue(body.field, body.value);
                    if (
                        field < 0 ||
                        typeof body.inherit !== 'boolean' ||
                        (body.inherit ? body.value !== undefined : wire === null)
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
                        body.target.forEach((value, i) =>
                            target.writeBigUInt64BE(id(value), 8 * i),
                        );
                        op = OP.paragraph_composition;
                        payload = Buffer.concat([target, tail]);
                    } else {
                        op = OP.style_composition;
                        payload = Buffer.concat([styleId(body.style), tail]);
                    }
                } else if (body.kind === 'style-property' && route === 'command') {
                    const field = [
                        'font-family',
                        'font-size',
                        'language',
                        'font-weight',
                        'italic',
                        'underline',
                        'overline',
                        'color',
                        'caps',
                        'figures',
                        'figure-spacing',
                        'ligatures',
                        'discretionary-ligatures',
                        'kerning',
                        'fractions',
                        'ordinals',
                        'swash',
                        'stylistic-sets',
                        'tracking',
                        'math-font',
                        'strike',
                        'overprint',
                        'text-stroke',
                    ].indexOf(body.field);
                    // OpenType properties, tracking, math-font, strike, overprint and text-stroke
                    // travel as their spelling (LANGUAGE_12 §5, §6); a colour as 0xRRGGBB, or as
                    // a paint's spelling, a colour's or a gradient's name.
                    const named = field === 7 && body.text !== undefined,
                        textual = field === 0 || field === 2 || field >= 8 || named,
                        flag = field === 3 || field === 4 || field === 5 || field === 6,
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
                    if (
                        text.length > 255 ||
                        (!body.inherit && textual && !text.length) ||
                        text.toString('utf8') !== (body.text ?? '')
                    )
                        throw Error('Invalid style property text');
                    const length = frameLengths({
                        x: body.value ?? { numerator: '0', denominator: '1' },
                    }).bytes.subarray(0, 16);
                    const tail = Buffer.alloc(40);
                    tail.writeBigUInt64BE(BigInt(field));
                    tail.writeBigUInt64BE(body.inherit ? 1n : 0n, 8);
                    tail.writeBigUInt64BE(body.boolean ? 1n : 0n, 16);
                    length.copy(tail, 24);
                    op = OP.style_property;
                    payload = Buffer.concat([styleId(body.style), tail, text]);
                } else if (body.kind === 'style-paragraph' && route === 'command') {
                    const field = [
                        'leading',
                        'space-before',
                        'space-after',
                        'composer',
                        'break-before',
                        'keep-with-next',
                        'orphans',
                        'widows',
                        'start-indent',
                        'tab-size',
                        'tab-stops',
                        'drop-cap',
                        'drop-cap-letters',
                        'drop-cap-style',
                        'first-indent',
                        'end-indent',
                        'split',
                        'split-gutter',
                        'span',
                        'first-line-style',
                        'baseline-grid-align',
                    ].indexOf(body.field);
                    // Indents (LANGUAGE_12 §4) and the lanes' gutter are lengths; a first-line
                    // indent may be negative.
                    const indent = field === 8 || field === 14 || field === 15 || field === 17;
                    // A first line's style (LANGUAGE_12 §4) is a declared style's name.
                    const lined = field === 19;
                    const choices =
                        field === 3
                            ? ['paragraph', 'line']
                            : ['none', 'column', 'frame', 'page', 'left', 'right'];
                    const supplied =
                        field === 3
                            ? body.composer
                            : field === 4
                              ? body.breakBefore
                              : field === 5
                                ? body.keepWithNext
                                : body.count;
                    const choice =
                        field < 5
                            ? choices.indexOf(supplied)
                            : field === 5
                              ? typeof supplied === 'boolean'
                                  ? Number(supplied)
                                  : -1
                              : Number.isInteger(supplied)
                                ? supplied
                                : -1;
                    if (
                        lined &&
                        (typeof body.inherit !== 'boolean' ||
                            body.value !== undefined ||
                            body.count !== undefined ||
                            body.negative !== undefined ||
                            body.composer !== undefined ||
                            body.breakBefore !== undefined ||
                            body.keepWithNext !== undefined ||
                            (body.inherit
                                ? body.name !== undefined
                                : typeof body.name !== 'string' || !body.name))
                    )
                        throw Error('Invalid style paragraph intention');
                    if (
                        (!lined && body.name !== undefined) ||
                        field < 0 ||
                        (field > 7 &&
                            field !== 11 &&
                            field !== 16 &&
                            field !== 18 &&
                            field !== 20 &&
                            !indent &&
                            !lined) ||
                        typeof body.inherit !== 'boolean' ||
                        (body.negative !== undefined &&
                            (field !== 14 ||
                                body.inherit ||
                                typeof body.negative !== 'boolean' ||
                                body.value?.numerator === '0')) ||
                        (indent && body.count !== undefined) ||
                        (field !== 3 && body.composer !== undefined) ||
                        (field !== 4 && body.breakBefore !== undefined) ||
                        (field !== 5 && body.keepWithNext !== undefined) ||
                        ((field < 6 || field === 15) && body.count !== undefined) ||
                        (body.inherit && (body.value !== undefined || supplied !== undefined)) ||
                        (!body.inherit &&
                            field >= 3 &&
                            !indent &&
                            !lined &&
                            (body.value !== undefined ||
                                choice < 0 ||
                                choice >
                                    (field === 11
                                        ? 10
                                        : field === 16 || field === 18
                                          ? 16
                                          : field === 20
                                            ? 1
                                            : field >= 6
                                              ? 8
                                              : field === 4
                                                ? 3
                                                : 1) ||
                                (field === 11 && choice < 1) ||
                                (field === 16 && choice < 2) ||
                                // A span's count is its columns, zero for all of them.
                                (field === 18 && choice === 1))) ||
                        (!body.inherit && (field < 3 || indent) && body.value === undefined)
                    )
                        throw Error('Invalid style paragraph intention');
                    const length = frameLengths({
                        x: body.value ?? { numerator: '0', denominator: '1' },
                    }).bytes.subarray(0, 16);
                    const tail = Buffer.alloc(40);
                    tail.writeBigUInt64BE(BigInt(field));
                    tail.writeBigUInt64BE(body.inherit ? 1n : 0n, 8);
                    // An indent's choice is its sign, set only for a hanging first line.
                    tail.writeBigUInt64BE(
                        BigInt(
                            indent
                                ? Number(body.negative === true)
                                : !body.inherit && field >= 3 && !lined
                                  ? choice
                                  : 0,
                        ),
                        16,
                    );
                    length.copy(tail, 24);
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
                } else if (body.kind === 'non-printing' && route === 'command') {
                    // Which document layers do not print, written into \document: bit k for
                    // layer k.
                    if (!Number.isInteger(body.value) || body.value < 0 || body.value >= 1 << 16)
                        throw Error('Invalid non-printing layers');
                    op = OP.non_printing;
                    payload = Buffer.alloc(8);
                    payload.writeBigUInt64BE(BigInt(body.value));
                } else if (body.kind === 'use-input' && route === 'command') {
                    // One input of a use (LANGUAGE_12 §3): its value's expression, empty for the
                    // artwork's default.
                    if (typeof body.expression !== 'string') throw Error('Invalid use input');
                    op = OP.use_input;
                    payload = Buffer.concat([
                        leafId(body.use),
                        objectId(body.input),
                        Buffer.from(body.expression, 'utf8'),
                    ]);
                } else if (body.kind === 'value-set' && route === 'command') {
                    if (typeof body.expression !== 'string') throw Error('Invalid shared value');
                    const expression = Buffer.from(body.expression, 'utf8');
                    if (!expression.length) throw Error('A shared value is not empty');
                    op = OP.value_set;
                    payload = Buffer.concat([objectId(body.value), expression]);
                } else if (body.kind === 'font-add' && route === 'command') {
                    const face = ['regular', 'bold', 'italic', 'bold-italic'].indexOf(body.face);
                    if (
                        face < 0 ||
                        typeof body.path !== 'string' ||
                        typeof body.family !== 'string'
                    )
                        throw Error('Invalid font');
                    if (Buffer.byteLength(body.family) > 63) throw Error('Font family is too long');
                    const family = Buffer.alloc(64);
                    family.write(body.family, 'utf8');
                    const word = Buffer.alloc(8);
                    word.writeBigUInt64BE(BigInt(face));
                    op = OP.font_add;
                    payload = Buffer.concat([family, word, Buffer.from(body.path)]);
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
                    // (LANGUAGE_12 §5).
                    op = OP.graphic_paint;
                    payload = Buffer.concat([leafId(body.graphic), objectId(body.color)]);
                } else if (body.kind === 'graphic-line' && route === 'command') {
                    // One part of a shape's stroke, by its word, its overprint, or its paint as
                    // CMYK, four shares in percent (LANGUAGE_12 §5).
                    const part = [
                        'width',
                        'dash',
                        'cap',
                        'join',
                        'align',
                        'start',
                        'end',
                        'overprint',
                        'cmyk',
                        'wrap',
                        'wrap-gap',
                        'wrap-side',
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
                    // (LANGUAGE_12 §5), or one edge's paint or width (§12): a colour's name or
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
                    // One corner (protocol 126): 33 + k of a frame or rectangle, 37 + k of a
                    // style's box, k clockwise from the top left.
                    const corner = ['top-left', 'top-right', 'bottom-right', 'bottom-left'].indexOf(
                        body.corner,
                    );
                    const field =
                        body.corner !== undefined
                            ? body.field !== 'corner' || corner < 0 || body.edge !== undefined
                                ? -1
                                : (style ? 37 : 33) + corner
                            : own < 0
                              ? -1
                              : style
                                ? own + 16
                                : own;
                    if (
                        field < 0 ||
                        typeof body.value !== 'string' ||
                        // A frame's shape may be `along:` a declared outline (text on a path).
                        !/^(?:along:[A-Za-z_][A-Za-z0-9_-]{0,56}|[A-Za-z_][A-Za-z0-9_-]{0,62}|[0-9]{1,4}(?:\.[0-9]{1,4})?)$/.test(
                            body.value,
                        )
                    )
                        throw Error('Invalid box option');
                    const head = Buffer.alloc(8);
                    head.writeBigUInt64BE(BigInt(field));
                    op = OP.box_edit;
                    payload = Buffer.concat([
                        typeof body.box === 'string' && body.box.startsWith('#')
                            ? leafId(body.box)
                            : objectId(body.box),
                        head,
                        Buffer.from(body.value, 'utf8'),
                    ]);
                } else if (body.kind === 'counter-style' && route === 'command') {
                    // Numbering for headings of a level, figures or numbered lists (LANGUAGE_12 §8).
                    const element = ['heading', 'figure', 'list'].indexOf(body.element) + 1;
                    if (
                        !element ||
                        !Number.isInteger(body.level) ||
                        body.level < 0 ||
                        body.level > 6 ||
                        typeof body.value !== 'string'
                    )
                        throw Error('Invalid counter style');
                    const head = Buffer.alloc(16);
                    head.writeBigUInt64BE(BigInt(element));
                    head.writeBigUInt64BE(BigInt(body.level), 8);
                    op = OP.counter_style;
                    payload = Buffer.concat([head, Buffer.from(body.value, 'utf8')]);
                } else if (body.kind === 'page-numbering' && route === 'command') {
                    // A page producer's numbering: or start: (LANGUAGE_12 §7).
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
                } else if (body.kind === 'decoration-field' && route === 'command') {
                    // A running head or the page count at the end of an artwork frame's text
                    // (LANGUAGE_12 §8): its heading level (0 any), which and what it shows.
                    const field = ['running-head', 'page-count'].indexOf(body.field);
                    const which = ['', 'first', 'last'].indexOf(body.which ?? '');
                    const show = ['label', 'number', 'title'].indexOf(body.show ?? 'label');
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
                    payload = Buffer.concat([
                        objectId(body.artwork),
                        head,
                        objectId(body.frame ?? '', true).subarray(
                            0,
                            Buffer.byteLength(body.frame ?? ''),
                        ),
                    ]);
                } else if (body.kind === 'label-rename' && route === 'command') {
                    op = OP.label_rename;
                    payload = Buffer.concat([objectId(body.from), objectId(body.to)]);
                } else if (body.kind === 'story-style' && route === 'command') {
                    op = OP.story_style;
                    payload = Buffer.concat([storyId(body.story), objectId(body.style, true)]);
                } else if (body.kind === 'story-composer' && route === 'command') {
                    if (
                        typeof body.story !== 'string' ||
                        !/^[A-Za-z_][A-Za-z0-9_-]{0,62}$|^@@paginate[1-9][0-9]{0,5}$/.test(
                            body.story,
                        ) ||
                        !['paragraph', 'line'].includes(body.composer)
                    )
                        throw Error('Invalid story composer intention');
                    op = OP.story_composer;
                    const prefix = Buffer.alloc(8);
                    prefix.writeBigUInt64BE(body.composer === 'line' ? 1n : 0n);
                    payload = Buffer.concat([prefix, Buffer.from(body.story)]);
                } else if (body.kind === 'language' && route === 'command') {
                    if (typeof body.value !== 'string') throw Error('Invalid language intention');
                    const tag = Buffer.from(body.value, 'utf8');
                    if (!tag.length || tag.length > 255)
                        throw Error('Language setting exceeds limit');
                    if (
                        body.target !== undefined &&
                        (!Array.isArray(body.target) || body.target.length !== 10)
                    )
                        throw Error('Invalid settings bookmark');
                    op = 17;
                    const prefix = Buffer.alloc(body.target ? 88 : 8);
                    prefix.writeBigUInt64BE(body.target ? 1n : 0n);
                    body.target?.forEach((v, i) => prefix.writeBigUInt64BE(id(v), 8 + i * 8));
                    payload = Buffer.concat([prefix, tag]);
                } else if (
                    (body.kind === 'composition' || body.kind === 'composition-preset') &&
                    route === 'command'
                ) {
                    const preset = body.kind === 'composition-preset';
                    if (
                        preset &&
                        (body.field !== undefined || ![0, 1, 2, 3, 4].includes(body.value))
                    )
                        throw Error('Invalid composition preset');
                    const field = preset ? 0 : compositionField(body.field),
                        wire = preset ? body.value : compositionWireValue(body.field, body.value);
                    if (field < 0 || wire === null) throw Error('Invalid composition intention');
                    if (
                        body.target !== undefined &&
                        (!Array.isArray(body.target) || body.target.length !== 10)
                    )
                        throw Error('Invalid settings bookmark');
                    op = preset ? 18 : 16;
                    payload = Buffer.alloc(body.target ? 96 : 16);
                    payload.writeBigUInt64BE(BigInt(field));
                    payload.writeBigUInt64BE(compositionWord(wire), 8);
                    body.target?.forEach((v, i) => payload.writeBigUInt64BE(id(v), 16 + i * 8));
                } else if (body.kind === 'format') {
                    op =
                        route === 'reveal'
                            ? body.component === true
                                ? 14
                                : 13
                            : route === 'format-state'
                              ? 9
                              : 10;
                    if (
                        typeof body.visual !== 'boolean' ||
                        ![0, 1, 2, 3, 4].includes(body.wrapper) ||
                        ![0, 1].includes(body.state) ||
                        !Array.isArray(body.target) ||
                        body.target.length !== 10
                    )
                        throw Error('Invalid formatting intention');
                    const fields = [
                        body.visual ? 1 : 0,
                        body.wrapper,
                        body.state,
                        body.from,
                        body.to,
                        ...body.target,
                    ];
                    payload = Buffer.alloc(120);
                    fields.forEach((value, i) =>
                        payload.writeBigUInt64BE(id(String(value)), i * 8),
                    );
                } else if (route === 'format-state') throw Error('Invalid command query');
                else if (body.kind === 'source') {
                    op = 2;
                    payload = encodeChanges(body.changes);
                    count = body.changes.length;
                } else if (body.kind === 'undo') op = 4;
                else if (body.kind === 'redo') op = 5;
                else if (body.kind === 'trust') op = 8;
                else if (body.kind === 'export') op = 11;
                else if (body.kind === 'mark') {
                    op = 12;
                    payload = Buffer.alloc(16);
                    payload.writeBigUInt64BE(id(body.snapshot));
                    if (typeof body.saved !== 'boolean') throw Error('Invalid checkpoint kind');
                    payload.writeBigUInt64BE(body.saved ? 1n : 0n, 8);
                } else if (body.kind === 'visual') {
                    op = 3;
                    if (
                        !Array.isArray(body.target) ||
                        body.target.length !== 10 ||
                        !Number.isInteger(body.action) ||
                        body.action < 0 ||
                        body.action > 3 ||
                        typeof body.text !== 'string' ||
                        !body.text.isWellFormed()
                    )
                        throw Error('Invalid visual intention');
                    const bytes = Buffer.from(body.text, 'utf8');
                    payload = Buffer.alloc(88 + bytes.length);
                    [...body.target, String(body.action)].forEach((v, i) =>
                        payload.writeBigUInt64BE(id(v), i * 8),
                    );
                    bytes.copy(payload, 88);
                } else throw Error('Unknown application command');
                if (
                    body.sourceFormat !== undefined &&
                    body.sourceFormat !== 'readable' &&
                    body.sourceFormat !== 'compact'
                )
                    throw Error('Invalid generated source format');
                const reply = await worker.request(
                    op,
                    document,
                    sequence,
                    revision,
                    payload,
                    count,
                    body.sourceFormat === 'compact' ? 1 : 0,
                );
                if (route !== 'command') {
                    return {
                        ...snapshot(),
                        status: reply.status,
                        composition: reply.composition,
                        format: reply.format,
                        postSelection: reply.postSelection,
                        reveal: reply.reveal,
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
                const assets = await usedAssets();
                const project = await writeProjectEntries({
                    source: Buffer.from(current.source, 'base64'),
                    ...portable,
                    libraries,
                    assets,
                });
                return {
                    ...snapshot(),
                    project: (await encodeProject(project)).toString('base64'),
                };
            } else if (route === 'recovery-files') {
                if (id(body.revision) !== BigInt(current.revision))
                    throw Error('Stale recovery source');
                return { ...snapshot(), recoveryFiles: await projectFiles() };
            } else if (route === 'preflight' || route === 'proof-export') {
                const svg = route === 'proof-export' && body.format === 'svg';
                // PDF/X-4 (protocol 128) is dated by the editor's clock, whole seconds.
                const pdfx = route === 'proof-export' && body.format === 'pdfx';
                if (
                    route === 'proof-export' &&
                    ((body.format !== 'pdf' && !svg && !pdfx) ||
                        (svg
                            ? !Number.isSafeInteger(body.proofPage) || body.proofPage < 0
                            : body.proofPage !== undefined) ||
                        (pdfx
                            ? !Number.isSafeInteger(body.time) ||
                              body.time < 0 ||
                              body.time > 253402300799
                            : body.time !== undefined))
                )
                    throw Error('Invalid proof format/page');
                const payload = Buffer.alloc(svg || pdfx ? 16 : 8);
                payload.writeBigUInt64BE(id(body.publication));
                if (svg) payload.writeBigUInt64BE(BigInt(body.proofPage), 8);
                if (pdfx) payload.writeBigUInt64BE(BigInt(body.time), 8);
                const reply = await worker.request(
                    route === 'preflight'
                        ? OP.preflight
                        : svg
                          ? OP.proof_svg
                          : pdfx
                            ? OP.proof_pdfx
                            : OP.proof_pdf,
                    document,
                    0,
                    id(body.revision),
                    payload,
                );
                return {
                    ...snapshot(),
                    status: reply.status,
                    preflight: reply.preflight,
                    proof: reply.proof,
                    pdfxRefusal: reply.pdfxRefusal,
                    pdfxWarnings: reply.pdfxWarnings,
                    proofPublication: reply.publication,
                };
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
                return {
                    ...snapshot(),
                    status: reply.status,
                    facts: reply.facts,
                    factsPublication: reply.publication,
                };
            } else if (route === 'library-state') {
                if (id(body.revision) !== BigInt(current.revision))
                    throw Error('Stale dependency query');
                return { ...snapshot(), commandSchema: await libraryState() };
            } else if (route === 'library-read') {
                const { files, assets } = JSON.parse(await libraryState());
                const named = [...files, ...assets.map((asset) => asset.path)];
                const index = named.indexOf(String(body.path));
                if (index < 0) throw Error('No such project file');
                return {
                    ...snapshot(),
                    resource: {
                        sha256: '0'.repeat(64),
                        bytes: (await libraryFile(index)).toString('base64'),
                    },
                };
            } else if (route === 'library-supply') {
                if (typeof body.path !== 'string' || typeof body.bytes !== 'string')
                    throw Error('Invalid library file');
                const bytes = Buffer.from(body.bytes, 'base64');
                if (bytes.toString('base64') !== body.bytes) throw Error('Noncanonical library');
                const reply = await supplyLibrary(body.path, bytes);
                // A refused image file names its problem; nothing else changes.
                if (reply.status && reply.imageRefusal)
                    return {
                        ...snapshot(),
                        status: reply.status,
                        imageRefusal: reply.imageRefusal,
                    };
                if (reply.status) throw Error('Library file refused');
                previewCurrent = false;
                libraryGeneration++;
                adopt(reply);
                return snapshot();
            } else if (route === 'command-schema') {
                const reply = await worker.request(
                    OP.command_schema,
                    document,
                    0,
                    id(body.revision),
                );
                return { ...snapshot(), status: reply.status, commandSchema: reply.commandSchema };
            } else if (route === 'explain') {
                if (
                    body.target !== undefined &&
                    (!Array.isArray(body.target) || body.target.length !== 10)
                )
                    throw Error('Invalid explanation target');
                const payload = Buffer.alloc(body.target ? 88 : 8);
                payload.writeBigUInt64BE(id(body.publication));
                body.target?.forEach((v, i) => payload.writeBigUInt64BE(id(v), 8 + i * 8));
                const reply = await worker.request(
                    OP.explain,
                    document,
                    0,
                    id(body.revision),
                    payload,
                );
                return { ...snapshot(), status: reply.status, explanation: reply.commandSchema };
            } else if (route === 'outline') {
                const reply = await worker.request(OP.outline, document, 0, id(body.revision));
                return { ...snapshot(), status: reply.status, outline: reply.commandSchema };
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
                return { ...snapshot(), status: reply.status, clipboard: reply.clipboard };
            } else if (route === 'publishing-state') {
                const reply = await worker.request(
                    OP.publishing_state,
                    document,
                    0,
                    id(body.revision),
                );
                return { ...snapshot(), status: reply.status, publishing: reply.publishing };
            } else if (route === 'render') {
                if (body.sections !== undefined && typeof body.sections !== 'boolean')
                    throw Error('Invalid native update request');
                if (id(body.revision) !== BigInt(current.revision))
                    throw Error('Stale render request');
                if (body.context !== undefined || body.region !== undefined)
                    throw Error('Regional inspection is unsupported');
                if (
                    body.story !== undefined &&
                    body.story !== null &&
                    (typeof body.story !== 'string' ||
                        // A frame's own text is the story `@` and the frame's id.
                        !/^@?[A-Za-z_][A-Za-z_0-9-]{0,61}$|^[A-Za-z_][A-Za-z_0-9-]{62}$|^@@(?:frame|paginate)[1-9][0-9]{0,5}$/.test(
                            body.story,
                        ) ||
                        body.story.includes('--') ||
                        ['none', 'auto', 'true', 'false'].includes(body.story))
                )
                    throw Error('Invalid story identity');
                if (body.story !== undefined) selectedStory = body.story;
                const sections = body.sections === true && updateMode === 'sections';
                previewCurrent = false;
                adopt(
                    await worker.request(
                        selectedStory ? OP.prepare_story : sections ? 19 : 6,
                        document,
                        0,
                        current.revision,
                        selectedStory ? storyPayload(selectedStory, sections) : Buffer.alloc(0),
                    ),
                    true,
                );
            } else throw Error('Unknown operation');
            return snapshot();
        } finally {
            busy = false;
        }
    }
    return {
        snapshot,
        post,
        get artifact() {
            return artifact;
        },
        get current() {
            return current;
        },
        get template() {
            return template;
        },
    };
}
