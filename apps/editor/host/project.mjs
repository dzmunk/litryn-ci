// Source-first project bytes. This module performs no I/O, evaluation or layout.
// The unpacked entries are canonical; JSON/base64 is only their uncompressed
// single-file transport. There are no archive paths, links or implicit lookups.
import { Buffer } from 'buffer';
import { IDENTITY } from './protocol_constants.mjs';

// No size or count ceiling (ROADMAP D11): bytes and entries are bounded only by safe integers and
// the memory that holds them. Libraries follow the library system's own count.
export const PROJECT_LIMIT = Number.MAX_SAFE_INTEGER;
export const PROJECT_ENTRY_LIMIT = Number.MAX_SAFE_INTEGER;
export const PROJECT_ENTRY_COUNT = Number.MAX_SAFE_INTEGER;
export const PROJECT_ASSET_COUNT = Number.MAX_SAFE_INTEGER;
export const PROJECT_LIBRARY_COUNT = Number.MAX_SAFE_INTEGER;
const HASH = /^[0-9a-f]{64}$/;
const PATH =
    /^(?:source\.litryn|profile\.json|project\.json|(?:fonts\/[0-9a-f]{64}\.ttf|licenses\/[0-9a-f]{64}\.txt|libraries\/[0-9a-f]{64}\.litryn|assets\/[0-9a-f]{64}\.(?:png|jpg|jpeg|tif|tiff|pdf|svg|ttf|otf|icc|icm)))$/;
// A library keeps the project-relative path its documents name in \use; the entry itself is
// named by digest like every other. litryn_library_path_valid owns this same rule natively.
const LIBRARY_PATH = /^[A-Za-z0-9._-]+(?:\/[A-Za-z0-9._-]+)*\.litryn$/;
export const projectLibraryPathAllowed = (path) =>
    typeof path === 'string' &&
    path.length < 256 &&
    LIBRARY_PATH.test(path) &&
    !path.split('/').some((segment) => segment === '.' || segment === '..');
// A file an \\image or \\font locates keeps that path; its entry is named by digest, with the
// extension the path has. litryn_resource_path_valid and litryn_font_path_valid own this rule.
const ASSET_PATH =
    /^[A-Za-z0-9._-]+(?:\/[A-Za-z0-9._-]+)*\.(?:png|jpg|jpeg|tif|tiff|pdf|svg|ttf|otf|icc|icm)$/;
export const projectAssetPathAllowed = (path) =>
    typeof path === 'string' &&
    path.length < 256 &&
    ASSET_PATH.test(path) &&
    !path.split('/').some((segment) => segment === '.' || segment === '..');
// Canonical base64 text: whole quanta of the alphabet, `=` only as one quantum's padding. Checked
// without a pattern that backtracks per quantum, which overflows the regular expression stack on
// a file of a few megabytes.
export const base64Text = (value) => {
    const body = value.endsWith('==')
        ? value.slice(0, -2)
        : value.endsWith('=')
          ? value.slice(0, -1)
          : value;
    return value.length % 4 === 0 && !/[^A-Za-z0-9+/]/.test(body);
};
export const projectEntryAllowed = (name) => typeof name === 'string' && PATH.test(name);
const jsonBytes = (value) => Buffer.from(JSON.stringify(value, null, 2) + '\n');
const fail = (message) => {
    throw Error('Project: ' + message);
};
const keys = (value, names) => {
    if (
        !value ||
        typeof value !== 'object' ||
        Array.isArray(value) ||
        Object.keys(value).join() !== names.join()
    )
        fail('unexpected fields');
};
export const projectDigest = async (bytes) =>
    Buffer.from(await crypto.subtle.digest('SHA-256', bytes)).toString('hex');
const readJson = (bytes, cap) => {
    if (!(bytes instanceof Uint8Array) || bytes.length > cap) fail('JSON size limit');
    return JSON.parse(new TextDecoder('utf-8', { fatal: true, ignoreBOM: true }).decode(bytes));
};
const descriptor = (value, path, located = false) => {
    keys(value, located ? ['path', 'sha256', 'size', 'source'] : ['path', 'sha256', 'size']);
    if (
        !projectEntryAllowed(value.path) ||
        (path && value.path !== path) ||
        typeof value.sha256 !== 'string' ||
        !HASH.test(value.sha256) ||
        !Number.isSafeInteger(value.size) ||
        value.size < 0 ||
        value.size > PROJECT_ENTRY_LIMIT
    )
        fail('invalid entry descriptor');
};
const sameCanonical = (bytes, value) => {
    if (!Buffer.from(bytes).equals(jsonBytes(value))) fail('noncanonical or duplicate JSON fields');
};

// Source acceptance needs only the language identity: an unsupported version refuses
// with exact source extraction still available, and nothing migrates. A difference in
// layout, resources or build is returned for the caller to state, not refused. This
// infers nothing from a source SHA, cached publication, script output or filename.
const profileIdentity = (bytes, what) => {
    const profile = readJson(bytes, PROJECT_ENTRY_LIMIT);
    if (profile.format !== 'litryn-layout-profile' || profile.version !== 3)
        fail(`${what} has no supported identities; extract the exact source; nothing is migrated`);
    const version = profile.language?.version,
        fonts = profile.resources?.fonts;
    if (
        !Number.isInteger(version) ||
        !Array.isArray(fonts) ||
        fonts.length > 4 ||
        fonts.some((font) => !font || typeof font.sha256 !== 'string' || !HASH.test(font.sha256)) ||
        typeof profile.resources.fontLicense !== 'string' ||
        !HASH.test(profile.resources.fontLicense)
    )
        fail(`unsupported ${what}`);
    return profile;
};
export function compareProjectProfile(stored, expected) {
    const current = profileIdentity(expected, 'expected layout profile'),
        saved = profileIdentity(stored, 'project layout profile');
    if (
        saved.language.version > IDENTITY.languageVersion ||
        saved.language.version < IDENTITY.languageMinimum
    )
        fail(
            `source language version ${saved.language.version} is not supported by this build ` +
                `(it reads ${IDENTITY.languageMinimum} to ${IDENTITY.languageVersion}); extract the ` +
                'exact source; nothing is migrated',
        );
    return {
        saved,
        differs: ['layout', 'resources', 'build'].filter(
            (identity) => JSON.stringify(saved[identity]) !== JSON.stringify(current[identity]),
        ),
    };
}
export function requireProjectProfile(project, expected) {
    if (!(expected instanceof Uint8Array)) fail('unsupported expected layout profile');
    const stored = project.entries.get('profile.json');
    const { saved, differs } = compareProjectProfile(stored, expected);
    const fonts = [...new Set(saved.resources.fonts.map((font) => font.sha256))].sort();
    if (
        JSON.stringify(project.manifest.fonts.map((font) => font.sha256).sort()) !==
            JSON.stringify(fonts) ||
        project.manifest.licenses.length !== 1 ||
        project.manifest.licenses[0].sha256 !== saved.resources.fontLicense
    )
        fail('profile dependency inventory is missing or differs');
    if (project.missing.length) fail('missing required entries: ' + project.missing.join(', '));
    return { differs };
}

export async function readProjectEntries(input) {
    if (!(input instanceof Map) || input.size < 3 || input.size > PROJECT_ENTRY_COUNT)
        fail('entry count');
    const entries = new Map();
    let total = 0;
    // Copy only after all names/sizes pass. Case variants and traversal cannot
    // satisfy the closed lower-case paths; Map construction must not hide duplicates
    // from a transport/filesystem adapter (those adapters check before inserting).
    for (const [name, bytes] of input) {
        if (
            !projectEntryAllowed(name) ||
            !(bytes instanceof Uint8Array) ||
            bytes.length > PROJECT_ENTRY_LIMIT
        )
            fail('invalid entry name or size');
        total += bytes.length;
        if (total > PROJECT_LIMIT) fail('aggregate bytes limit');
    }
    for (const [name, bytes] of input) entries.set(name, Buffer.from(bytes));
    const manifestBytes = entries.get('project.json');
    const manifest = readJson(manifestBytes, PROJECT_ENTRY_LIMIT);
    keys(manifest, [
        'format',
        'version',
        'source',
        'profile',
        'fonts',
        'licenses',
        'libraries',
        'assets',
    ]);
    if (manifest.format !== 'litryn-project' || manifest.version !== 4) fail('unsupported format');
    descriptor(manifest.source, 'source.litryn');
    descriptor(manifest.profile, 'profile.json');
    const required = [manifest.source, manifest.profile];
    for (const [kind, extension, limit] of [
        ['fonts', 'ttf', 4],
        ['licenses', 'txt', 1],
        ['libraries', 'litryn', PROJECT_LIBRARY_COUNT],
        ['assets', null, PROJECT_ASSET_COUNT],
    ]) {
        if (!Array.isArray(manifest[kind]) || manifest[kind].length > limit)
            fail('invalid ' + kind);
        let previous = '';
        const library = kind === 'libraries',
            asset = kind === 'assets';
        for (const entry of manifest[kind]) {
            descriptor(entry, undefined, library || asset);
            if (library && !projectLibraryPathAllowed(entry.source)) fail('invalid library path');
            if (asset && !projectAssetPathAllowed(entry.source)) fail('invalid project file path');
            const kept = asset ? entry.source.split('.').pop() : extension;
            if (
                entry.path !== `${kind}/${entry.sha256}.${kept}` ||
                entry.path <= previous ||
                !entry.size
            )
                fail('unordered, duplicate or mismatched ' + kind);
            previous = entry.path;
            required.push(entry);
        }
    }
    sameCanonical(manifestBytes, manifest);
    if (!entries.has('source.litryn') || !entries.has('profile.json'))
        fail('source/profile absent');
    const names = new Set(['project.json', ...required.map((entry) => entry.path)]);
    for (const name of entries.keys()) if (!names.has(name)) fail('unlisted entry: ' + name);
    const missing = [];
    for (const entry of required) {
        const bytes = entries.get(entry.path);
        if (!bytes) {
            missing.push(entry.path);
            continue;
        }
        if (bytes.length !== entry.size || (await projectDigest(bytes)) !== entry.sha256)
            fail('entry identity mismatch: ' + entry.path);
    }
    if (new Set(manifest.libraries.map((entry) => entry.source)).size !== manifest.libraries.length)
        fail('duplicate library path');
    if (new Set(manifest.assets.map((entry) => entry.source)).size !== manifest.assets.length)
        fail('duplicate project file path');
    const assets = manifest.assets.map((entry) => ({
        path: entry.source,
        sha256: entry.sha256,
        bytes: entries.get(entry.path) ?? null,
    }));
    const libraries = manifest.libraries.map((entry) => ({
        path: entry.source,
        sha256: entry.sha256,
        bytes: entries.get(entry.path) ?? null,
    }));
    // A source can always be extracted independently.
    return { manifest, entries, missing, libraries, assets };
}

export async function writeProjectEntries({
    source,
    profile,
    fonts = [],
    licenses = [],
    libraries = [],
    assets = [],
}) {
    if (
        !(source instanceof Uint8Array) ||
        !(profile instanceof Uint8Array) ||
        source.length > PROJECT_ENTRY_LIMIT ||
        profile.length > PROJECT_ENTRY_LIMIT ||
        !profile.length
    )
        fail('source/profile bytes');
    const groups = [
        ['fonts', 'ttf', fonts, 4],
        ['licenses', 'txt', licenses, 1],
    ];
    if (!Array.isArray(libraries) || libraries.length > PROJECT_LIBRARY_COUNT)
        fail('invalid libraries');
    let total = source.length + profile.length;
    if (!Array.isArray(assets) || assets.length > PROJECT_ASSET_COUNT)
        fail('invalid project files');
    for (const asset of assets) {
        if (
            !projectAssetPathAllowed(asset?.path) ||
            !(asset.bytes instanceof Uint8Array) ||
            !asset.bytes.length ||
            asset.bytes.length > PROJECT_ENTRY_LIMIT
        )
            fail('invalid project file');
        total += asset.bytes.length;
        if (total > PROJECT_LIMIT) fail('aggregate bytes limit');
    }
    for (const library of libraries) {
        if (
            !projectLibraryPathAllowed(library?.path) ||
            !(library.bytes instanceof Uint8Array) ||
            !library.bytes.length ||
            library.bytes.length > PROJECT_ENTRY_LIMIT
        )
            fail('invalid library');
        total += library.bytes.length;
        if (total > PROJECT_LIMIT) fail('aggregate bytes limit');
    }
    for (const [kind, , list, limit] of groups) {
        if (!Array.isArray(list) || list.length > limit) fail('invalid ' + kind);
        for (const bytes of list) {
            if (
                !(bytes instanceof Uint8Array) ||
                !bytes.length ||
                bytes.length > PROJECT_ENTRY_LIMIT
            )
                fail('invalid ' + kind + ' bytes');
            total += bytes.length;
            if (total > PROJECT_LIMIT) fail('aggregate bytes limit');
        }
    }
    // Snapshot every caller-owned byte before the first asynchronous digest.
    // A caller changing a buffer while hashing cannot change the saved checkpoint.
    source = Buffer.from(source);
    profile = Buffer.from(profile);
    const copied = groups.map(([kind, extension, list]) => [
        kind,
        extension,
        list.map((bytes) => Buffer.from(bytes)),
    ]);
    const copiedLibraries = libraries.map(({ path, bytes }) => ({
        path,
        bytes: Buffer.from(bytes),
    }));
    const copiedAssets = assets.map(({ path, bytes }) => ({ path, bytes: Buffer.from(bytes) }));
    const entries = new Map([
        ['source.litryn', source],
        ['profile.json', profile],
    ]);
    const describe = async (path, bytes) => ({
        path,
        sha256: await projectDigest(bytes),
        size: bytes.length,
    });
    const manifest = {
        format: 'litryn-project',
        version: 4,
        source: await describe('source.litryn', source),
        profile: await describe('profile.json', profile),
        fonts: [],
        licenses: [],
        libraries: [],
        assets: [],
    };
    for (const { path, bytes } of copiedLibraries) {
        const sha256 = await projectDigest(bytes),
            entry = `libraries/${sha256}.litryn`;
        if (entries.has(entry)) fail('two library paths with identical bytes');
        entries.set(entry, bytes);
        manifest.libraries.push({ path: entry, sha256, size: bytes.length, source: path });
    }
    manifest.libraries.sort((a, b) => (a.path < b.path ? -1 : a.path > b.path ? 1 : 0));
    for (const { path, bytes } of copiedAssets) {
        const sha256 = await projectDigest(bytes),
            entry = `assets/${sha256}.${path.split('.').pop()}`;
        if (entries.has(entry)) fail('two project file paths with identical bytes');
        entries.set(entry, bytes);
        manifest.assets.push({ path: entry, sha256, size: bytes.length, source: path });
    }
    manifest.assets.sort((a, b) => (a.path < b.path ? -1 : a.path > b.path ? 1 : 0));
    for (const [kind, extension, list] of copied) {
        for (const bytes of list) {
            const sha256 = await projectDigest(bytes),
                path = `${kind}/${sha256}.${extension}`;
            if (entries.has(path)) fail('duplicate ' + kind + ' identity');
            entries.set(path, bytes);
            manifest[kind].push({ path, sha256, size: bytes.length });
        }
        manifest[kind].sort((a, b) => (a.path < b.path ? -1 : a.path > b.path ? 1 : 0));
    }
    entries.set('project.json', jsonBytes(manifest));
    return readProjectEntries(entries);
}

export async function encodeProject(project) {
    const checked = await readProjectEntries(project.entries);
    // Account for JSON/base64 before allocating encoded strings. There is no
    // compression or attacker-controlled expanded length.
    if (
        [...checked.entries].reduce(
            (n, [path, bytes]) => n + path.length + 4 * Math.ceil(bytes.length / 3) + 64,
            128,
        ) > PROJECT_LIMIT
    )
        fail('transport size limit');
    const entries = [...checked.entries]
        .sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0))
        .map(([path, bytes]) => ({ path, bytes: bytes.toString('base64') }));
    const out = jsonBytes({ format: 'litryn-project-transfer', version: 1, entries });
    if (out.length > PROJECT_LIMIT) fail('transport size limit');
    return out;
}

export async function decodeProject(bytes) {
    const transfer = readJson(bytes, PROJECT_LIMIT);
    keys(transfer, ['format', 'version', 'entries']);
    if (
        transfer.format !== 'litryn-project-transfer' ||
        transfer.version !== 1 ||
        !Array.isArray(transfer.entries) ||
        transfer.entries.length < 3 ||
        transfer.entries.length > PROJECT_ENTRY_COUNT
    )
        fail('unsupported transfer');
    let previous = '',
        total = 0;
    for (const entry of transfer.entries) {
        keys(entry, ['path', 'bytes']);
        if (
            !projectEntryAllowed(entry.path) ||
            entry.path <= previous ||
            typeof entry.bytes !== 'string' ||
            entry.bytes.length > Math.ceil(PROJECT_ENTRY_LIMIT / 3) * 4 ||
            !base64Text(entry.bytes)
        )
            fail('invalid transfer entry');
        previous = entry.path;
        total += (entry.bytes.length / 4) * 3;
        if (total > PROJECT_LIMIT) fail('decoded aggregate limit');
    }
    sameCanonical(bytes, transfer);
    const entries = new Map();
    for (const entry of transfer.entries) {
        const value = Buffer.from(entry.bytes, 'base64');
        if (value.toString('base64') !== entry.bytes) fail('noncanonical base64');
        entries.set(entry.path, value);
    }
    return readProjectEntries(entries);
}
