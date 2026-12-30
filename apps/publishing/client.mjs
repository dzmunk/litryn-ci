// Experimental SDK v1. The transport is private; source, receipts, composition
// and edit authority stay in the existing engine session. No automatic retries.
import { Buffer } from 'buffer';
import {
    base64Encode,
    decodeProject,
    requireProjectProfile,
    PROJECT_LIMIT,
} from '../editor/host/project.mjs';
import { COMPOSITION_FIELD } from '../editor/host/protocol_constants.mjs';
import { compositionWireValue } from '../editor/host/composition_values.mjs';
export const SDK_VERSION = 1;
// No byte, offset or count ceiling (DEVELOPMENT "No artificial limits"): shapes are checked, sizes only for safe integers.
const MAX = Number.MAX_SAFE_INTEGER;
const identity = (value) =>
    typeof value === 'string' &&
    /^(0|[1-9][0-9]{0,19})$/.test(value) &&
    BigInt(value) <= (1n << 64n) - 1n;
function expected(value, command = false) {
    const names = command ? ['document', 'revision', 'sequence'] : ['document', 'revision'];
    if (
        !value ||
        Object.keys(value).length !== names.length ||
        names.some((k) => !identity(value[k]))
    )
        throw Error('Expected exact SDK document/revision' + (command ? '/sequence' : ''));
    return { ...value };
}
function bytes(value, cap) {
    if (!(value instanceof Uint8Array) || value.byteLength > cap)
        throw Error('SDK byte limit or type');
    return Buffer.from(value);
}
// The session's state from a command's reply, or the whole state; `profile` the host's project
// profile, which the lease's reply gave.
function state(reply, profile, query = false) {
    return {
        version: SDK_VERSION,
        document: reply.document,
        revision: reply.revision,
        highWater: reply.highWater,
        source: Buffer.from(reply.source, 'base64'),
        projection: reply.projection,
        trusted: reply.trusted,
        authorized: reply.authorized,
        name: reply.name,
        history: {
            steps: reply.steps,
            cursor: reply.cursor,
            truncated: reply.truncated,
        },
        result: {
            status: reply.status,
            committed: query ? false : reply.committed,
            derivedStatus: reply.derivedStatus,
            replayed: query ? false : reply.replayed,
            // Only the page tree action reports one; null means it was accepted.
            ...(reply.treeRefusal ? { treeRefusal: reply.treeRefusal } : {}),
            // Only a refused openProject names one: the path of the file the engine refused.
            ...(reply.refusedFile ? { refusedFile: reply.refusedFile } : {}),
            // With it, when that file is an image the engine refused: its problem's code.
            ...(reply.refusalProblem ? { refusalProblem: reply.refusalProblem } : {}),
            // Only openProject states them: which of the project's `layout`, `resources` and
            // `build` are not this build's, and the families whose faces it carries from another
            // release, set with this release's. Either way its pages may be set differently.
            ...(reply.differs
                ? { differs: reply.differs, releaseDiffers: reply.releaseDiffers ?? [] }
                : {}),
            // Only Fit and Extend report one: ready with no compositions means none ran.
            ...(reply.fit && (reply.fit.probes || reply.fit.outcome !== 'ready')
                ? { fit: { ...reply.fit } }
                : {}),
        },
        layout: {
            state: reply.preview,
            status: reply.renderStatus,
            phase: reply.phase,
            diagnostic: reply.diagnostic,
            problems: structuredClone(reply.problems),
            publication:
                reply.preview === 'current' && reply.artifact
                    ? { ...reply.artifact, document: reply.document }
                    : null,
        },
        profile: profile ? Buffer.from(profile, 'base64') : null,
    };
}
// What a query's result names, as the host's answer does (EDITOR_APP "Replies"): the document and
// revision it describes, and whether the engine answered (0) or refused.
const answered = (reply) => ({
    document: reply.document,
    revision: reply.revision,
    status: reply.status,
});
const commandFields = {
    source: ['changes'],
    undo: [],
    redo: [],
    trust: [],
    'frame-geometry': ['frame', 'values'],
    'frame-properties': ['frame', 'columns', 'columnBalance'],
    'page-tree': (value) =>
        ['action', 'ids', 'target', 'before', 'name', 'dx', 'dy', 'field', 'value'].filter(
            (key) => key === 'action' || key === 'ids' || Object.hasOwn(value, key),
        ),
    'frame-thread': ['story', 'order'],
    'frame-create': (value) => [
        ...(Object.hasOwn(value, 'frame') ? ['frame'] : []),
        'pageId',
        'story',
        'after',
        'values',
        'columns',
    ],
    'page-create': ['pageId'],
    'story-composition': ['story', 'field', 'inherit', 'value'],
    'style-create': ['style', 'settings', 'composition'],
    'paragraph-style': ['style', 'target'],
    'paragraph-composition': ['target', 'field', 'inherit', 'value'],
    'style-composition': ['style', 'field', 'inherit', 'value'],
    'page-order': ['order'],
    'owner-decorations': ['owner', 'decorations'],
    'frame-fit': ['frame', 'action'],
    'value-set': ['value', 'expression'],
    'value-fix': ['starts'],
    'font-add': ['paths'],
    'story-style': ['story', 'style'],
    // Shapes are checked natively.
    'graphic-edit': ['operation', 'graphicId', 'pageId', 'shape', 'lengths', 'rgb'],
    'non-printing': ['layers'],
    // Create and update place the image; fit-once, crop and fit edit the group holding it.
    'image-edit': (value) =>
        value.operation === 'fit-once'
            ? ['operation', 'imageId']
            : value.operation === 'crop'
              ? ['operation', 'imageId', 'window', 'placed']
              : value.operation === 'fit'
                ? [
                      'operation',
                      'imageId',
                      'fit',
                      ...(Object.hasOwn(value, 'contentAlign') ? ['contentAlign'] : []),
                  ]
                : [
                      'operation',
                      'imageId',
                      'pageId',
                      'digest',
                      'lengths',
                      ...(Object.hasOwn(value, 'png') ? ['png'] : []),
                  ],
};
const fieldsOf = (value) => {
    const fields = commandFields[value.kind];
    return typeof fields === 'function' ? fields(value) : fields;
};
const record = (value, fields) =>
    value &&
    typeof value === 'object' &&
    !Array.isArray(value) &&
    Object.keys(value).length === fields.length &&
    fields.every((key) => Object.hasOwn(value, key));
const objectId = (value, empty = false) =>
    typeof value === 'string' &&
    ((empty && value === '') || /^(?=.{1,63}$)[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*$/.test(value));
function command(value) {
    const fail = () => {
        throw Error('SDK command shape or byte limit');
    };
    if (
        !value ||
        !Object.hasOwn(commandFields, value.kind) ||
        !record(value, ['kind', ...fieldsOf(value)])
    )
        fail();
    if (value.kind === 'frame-fit' && !['fit', 'extend'].includes(value.action)) fail();
    if (
        (value.kind === 'graphic-edit' || value.kind === 'image-edit') &&
        ![
            'create',
            'update',
            ...(value.kind === 'image-edit' ? ['fit-once', 'crop', 'fit'] : []),
        ].includes(value.operation)
    )
        fail();
    // Document layers by index, bottom first from 0, however many (LANGUAGE §7); native admission
    // checks each exists and is named once.
    if (
        value.kind === 'non-printing' &&
        (!Array.isArray(value.layers) ||
            !value.layers.every((k) => Number.isSafeInteger(k) && k >= 0))
    )
        fail();
    // A drawn shape or an image has no id: a new one has no key, an existing one is `#N`.
    const leaf = (key) =>
        value.operation === 'create'
            ? key === ''
            : typeof key === 'string' && /^#[0-9]{1,6}$/.test(key);
    if (value.kind === 'graphic-edit' && !leaf(value.graphicId)) fail();
    if (
        value.kind === 'image-edit' &&
        (value.operation === 'create'
            ? value.imageId !== ''
            : typeof value.imageId !== 'string' || !/^#[0-9]{1,6}$/.test(value.imageId))
    )
        fail();
    // A new style's values and composition fields; the native owner checks each one.
    if (
        value.kind === 'style-create' &&
        (!value.settings ||
            typeof value.settings !== 'object' ||
            Array.isArray(value.settings) ||
            !Array.isArray(value.composition))
    )
        fail();
    if (
        ['paragraph-style', 'paragraph-composition'].includes(value.kind) &&
        (!Array.isArray(value.target) ||
            value.target.length !== 10 ||
            value.target.some((v) => !identity(v)))
    )
        fail();
    if (
        value.kind === 'style-composition' ||
        value.kind === 'paragraph-composition' ||
        value.kind === 'story-composition'
    ) {
        // Fields are value-matrix paths ('scoring.auto-hyphen-penalty', 'word-spacing.min');
        // numbers refuse, and a range's part is its exact source value ('75%', '-0.4%').
        const field =
            typeof value.field === 'string' &&
            Object.hasOwn(COMPOSITION_FIELD, value.field) &&
            !['word-spacing', 'glyph-scaling', 'letter-spacing', 'scoring'].includes(value.field)
                ? COMPOSITION_FIELD[value.field]
                : -1;
        // A style's `protrusion-amounts` list is its entries, each its characters and a left
        // and a right Ratio ('70%', '50.5%'), one or both; the native host spells it.
        const entry = (e) =>
            e &&
            typeof e === 'object' &&
            Object.keys(e).every((key) => ['characters', 'left', 'right'].includes(key)) &&
            typeof e.characters === 'string' &&
            e.characters !== '' &&
            (e.left !== undefined || e.right !== undefined) &&
            [e.left, e.right].every((r) => r === undefined || /^\d{1,3}(?:\.\d)?%$/.test(r));
        const listed =
            value.kind === 'style-composition' &&
            value.field === 'protrusion-amounts' &&
            Array.isArray(value.value);
        if (
            field < 0 ||
            typeof value.inherit !== 'boolean' ||
            (value.inherit
                ? value.value !== null
                : listed
                  ? !value.value.length || !value.value.every(entry)
                  : compositionWireValue(value.field, value.value) === null)
        )
            fail();
    }
    if (value.kind === 'source') {
        if (!Array.isArray(value.changes)) fail();
        let size = value.changes.length * 24;
        for (const change of value.changes) {
            if (
                !record(change, ['from', 'to', 'text']) ||
                !Number.isSafeInteger(change.from) ||
                !Number.isSafeInteger(change.to) ||
                change.from < 0 ||
                change.to < change.from ||
                change.to > MAX ||
                typeof change.text !== 'string' ||
                change.text.length > MAX ||
                !change.text.isWellFormed()
            )
                fail();
            size += Buffer.byteLength(change.text);
            if (size > MAX) fail();
        }
    }
    for (const key of ['frame', 'story', 'pageId', 'after', 'object', 'style'])
        if (
            Object.hasOwn(value, key) &&
            !objectId(
                value[key],
                key === 'after' ||
                    (key === 'style' && value.kind === 'story-style') ||
                    (key === 'story' && value.kind === 'frame-create'),
            )
        )
            fail();
    if (
        Object.hasOwn(value, 'order') &&
        (!Array.isArray(value.order) || value.order.some((id) => !objectId(id)))
    )
        fail();
    // A declared page's or a flow's decorations: artwork names in paint order.
    if (
        value.kind === 'owner-decorations' &&
        (!objectId(value.owner) ||
            !Array.isArray(value.decorations) ||
            value.decorations.some((id) => !objectId(id)))
    )
        fail();
    if (Object.hasOwn(value, 'values')) {
        if (!value.values || typeof value.values !== 'object' || Array.isArray(value.values))
            fail();
        const names = Object.keys(value.values);
        if (
            !names.length ||
            names.some((k) => !['x', 'y', 'width', 'height', 'inset', 'gutter'].includes(k))
        )
            fail();
        for (const key of names) {
            const length = value.values[key];
            // A frame's x and y may carry their sign.
            const signed =
                ['frame-geometry', 'frame-create'].includes(value.kind) &&
                (key === 'x' || key === 'y') &&
                record(length, ['numerator', 'denominator', 'negative']) &&
                typeof length.negative === 'boolean';
            if (
                (!signed && !record(length, ['numerator', 'denominator'])) ||
                !identity(length.numerator) ||
                !identity(length.denominator)
            )
                fail();
        }
    }
    if (
        (value.kind === 'frame-create' || value.kind === 'frame-properties') &&
        (!Number.isInteger(value.columns) || value.columns < 1 || value.columns > 4294967294)
    )
        fail();
    if (value.kind === 'frame-properties' && typeof value.columnBalance !== 'boolean') fail();
    if (
        value.kind === 'page-tree' &&
        (![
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
            'mask',
            'page-copy',
            'detach',
        ].includes(value.action) ||
            !Array.isArray(value.ids) ||
            value.ids.some((id) => typeof id !== 'string' || id.length > 63))
    )
        fail();
    // Finite shapes/counts/strings are checked before copying. Native admission
    // still owns canonical rationals, source association and semantic validity.
    const copy = structuredClone(value);
    if (
        ['style-composition', 'paragraph-composition', 'story-composition'].includes(copy.kind) &&
        copy.inherit
    )
        delete copy.value;
    return copy;
}
export function nextCommand(snapshot) {
    if (
        snapshot?.version !== SDK_VERSION ||
        !identity(snapshot.document) ||
        !identity(snapshot.revision) ||
        !identity(snapshot.highWater) ||
        BigInt(snapshot.highWater) === (1n << 64n) - 1n
    )
        throw Error('Invalid or exhausted SDK snapshot');
    return {
        document: snapshot.document,
        revision: snapshot.revision,
        sequence: String(BigInt(snapshot.highWater) + 1n),
    };
}
// Internal adapter constructor. Each adapter owns a separate engine, never an
// existing editor tab. It supplies private state/post/close, not model semantics.
export async function connectPublishing(adapter) {
    const owner = { writer: crypto.randomUUID(), page: crypto.randomUUID() };
    let closed = false,
        busy = false;
    const post = (route, body) => adapter.post(route, { ...body, ...owner });
    const run = async (fn) => {
        if (closed) throw Error('Publishing engine closed');
        if (busy) throw Error('Publishing operation already in flight');
        busy = true;
        try {
            const result = await fn();
            if (closed)
                throw Error('Publishing engine closed during operation; outcome not delivered');
            return result;
        } finally {
            busy = false;
        }
    };
    // The lease's reply holds what is fixed for the host's life: its project profile, or why it
    // has none.
    let leased;
    try {
        leased = await post('lease', {});
    } catch (error) {
        adapter.close();
        throw error;
    }
    const { projectProfile: profile = null, projectError: profileError = '' } = leased;
    return Object.freeze({
        version: SDK_VERSION,
        snapshot: () => run(async () => state(await adapter.state(), profile, true)),
        mutate: (association, intention) => {
            const token = expected(association, true),
                action = command(intention);
            return run(async () => state(await post('command', { ...action, ...token }), profile));
        },
        openSource: (association, source, name = 'Document.litryn') => {
            const token = expected(association, true),
                captured = bytes(source, MAX);
            if (typeof name !== 'string' || name.length > 128) throw Error('Invalid SDK filename');
            return run(async () =>
                state(
                    await post('open', {
                        ...token,
                        bytes: captured.toString('base64'),
                        name,
                    }),
                    profile,
                ),
            );
        },
        openProject: (association, source, name = 'Document.litryn') => {
            const token = expected(association, true),
                captured = bytes(source, PROJECT_LIMIT);
            if (typeof name !== 'string' || name.length > 128) throw Error('Invalid SDK filename');
            return run(async () => {
                const project = await decodeProject(captured);
                if (!profile) throw Error(profileError || 'Project profile unavailable');
                const { differs } = requireProjectProfile(project, Buffer.from(profile, 'base64'));
                // A project's bytes are Uint8Arrays in a page: each is sent as base64 by base64Encode.
                const reply = await post('open', {
                    ...token,
                    bytes: base64Encode(project.entries.get('source.litryn')),
                    libraries: project.libraries.map(({ path, bytes: file }) => ({
                        path,
                        bytes: base64Encode(file),
                    })),
                    // The files images and fonts name, at their paths.
                    assets: project.assets.map(({ path, bytes: file }) => ({
                        path,
                        bytes: base64Encode(file),
                    })),
                    // The release's faces it carries, each with its family and version.
                    catalogue: project.catalogue.map(({ path, family, version, bytes: file }) => ({
                        path,
                        family,
                        version,
                        bytes: base64Encode(file),
                    })),
                    profile,
                    name,
                });
                return state({ ...reply, differs }, profile);
            });
        },
        graph: (association) => {
            const token = expected(association);
            return run(async () => {
                const reply = await post('publishing-state', token);
                return { ...answered(reply), graph: structuredClone(reply.publishing) };
            });
        },
        selection: (association, range) => {
            const token = expected(association);
            if (
                !record(range, ['from', 'to']) ||
                !Number.isSafeInteger(range.from) ||
                !Number.isSafeInteger(range.to) ||
                range.from < 0 ||
                range.to < range.from ||
                range.to > MAX
            )
                throw Error('Expected a bounded source projection range');
            const captured = { ...range };
            return run(async () => {
                const reply = await post('reveal', {
                    ...token,
                    kind: 'format',
                    visual: false,
                    wrapper: 0,
                    state: 0,
                    ...captured,
                    target: Array(10).fill('0'),
                });
                return {
                    ...answered(reply),
                    target: reply.status || !reply.reveal ? null : [...reply.reveal],
                };
            });
        },
        typography: (association, scope) => {
            const token = expected(association);
            if (
                !(record(scope, ['style']) && objectId(scope.style)) &&
                !(record(scope, ['story']) && objectId(scope.story)) &&
                !(
                    record(scope, ['target']) &&
                    Array.isArray(scope.target) &&
                    scope.target.length === 10 &&
                    scope.target.every(identity)
                )
            )
                throw Error('Expected a declared style, a story or current native selection');
            const captured = structuredClone(scope);
            return run(async () => {
                const reply = await post(
                    'style' in captured
                        ? 'style-settings'
                        : 'story' in captured
                          ? 'story-settings'
                          : 'paragraph-settings',
                    { ...token, ...captured },
                );
                return {
                    ...answered(reply),
                    settings: reply.status ? null : structuredClone(reply.composition),
                };
            });
        },
        // The restricted fonts the caller holds an embedding licence for, by their files'
        // SHA-256s (LANGUAGE "Fonts"): the whole list, replacing the last, for every document of
        // this connection; never written into source or a project. --embedding-licensed's peer.
        embeddingLicensed: (digests) => {
            if (
                !Array.isArray(digests) ||
                digests.some((d) => typeof d !== 'string' || !/^[0-9a-fA-F]{64}$/.test(d))
            )
                throw Error("Expected font files' SHA-256s, 64 hexadecimal digits each");
            const captured = digests.map((d) => d.toLowerCase());
            return run(async () =>
                state(await post('embedding-licensed', { digests: captured }), profile, true),
            );
        },
        compose: (association) => {
            const token = expected(association);
            return run(async () =>
                state(await post('render', { ...token, story: null, sections: true }), profile),
            );
        },
        facts: (association, publication) => {
            const token = expected(association);
            if (!identity(publication) || publication === '0')
                throw Error('Expected current publication');
            return run(async () => {
                const reply = await post('layout-facts', { ...token, publication });
                return {
                    ...answered(reply),
                    publication: reply.factsPublication,
                    bytes: reply.status ? null : Buffer.from(reply.facts, 'base64'),
                };
            });
        },
        preflight: (association, publication) => {
            const token = expected(association);
            if (!identity(publication) || publication === '0')
                throw Error('Expected current publication');
            return run(async () => {
                const reply = await post('preflight', { ...token, publication });
                return {
                    ...answered(reply),
                    publication: reply.proofPublication,
                    report: reply.status ? null : structuredClone(reply.preflight),
                };
            });
        },
        proof: (association, publication, options) => {
            const token = expected(association);
            if (!identity(publication) || publication === '0')
                throw Error('Expected current publication');
            // `problems: true` writes a document with problems as it composes, each standing in
            // (LANGUAGE "Problems and their stand-ins"); without it such a document is refused.
            const problems = options && typeof options === 'object' ? options.problems : undefined;
            if (problems !== undefined && problems !== true)
                throw Error('Expected PDF or zero-based SVG page options');
            const { problems: _, ...form } = options ?? {};
            if (
                !(record(form, ['format']) && form.format === 'pdf') &&
                !(
                    record(form, ['format', 'page']) &&
                    form.format === 'svg' &&
                    Number.isSafeInteger(form.page) &&
                    form.page >= 0
                )
            )
                throw Error('Expected PDF or zero-based SVG page options');
            const captured = {
                ...token,
                publication,
                format: form.format,
                ...(form.format === 'svg' ? { proofPage: form.page } : {}),
                ...(problems ? { problems: true } : {}),
            };
            return run(async () => {
                const reply = await post('proof-export', captured);
                // A refused output has no bytes and its located reasons (proofRefusal).
                return {
                    ...answered(reply),
                    publication: reply.proofPublication,
                    bytes: reply.status || !reply.proof ? null : Buffer.from(reply.proof, 'base64'),
                    refusal: reply.proofRefusal ?? null,
                };
            });
        },
        saveProject: (association) => {
            const token = expected(association, true);
            return run(async () => {
                const checkpoint = await post('command', { ...token, kind: 'export' });
                if (checkpoint.status) return { state: state(checkpoint, profile), bytes: null };
                const reply = await post('project-snapshot', {
                    document: checkpoint.document,
                    revision: checkpoint.revision,
                    snapshot: checkpoint.snapshot,
                });
                // warnings: 4065 at each carried font licensed for preview and print only. The
                // state is the checkpoint's, which the capture leaves as it was.
                return {
                    state: state(checkpoint, profile),
                    bytes: Buffer.from(reply.project, 'base64'),
                    warnings: reply.projectWarnings ?? [],
                };
            });
        },
        close: () => {
            if (!closed) {
                closed = true;
                adapter.close();
            }
        },
    });
}
