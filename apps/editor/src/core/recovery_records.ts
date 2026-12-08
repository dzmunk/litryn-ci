// Exact source checkpoints, independent of native history, trust and file saves.
// No fixed allowance (DEVELOPMENT "No artificial limits"): the browser's storage quota refuses a write it cannot hold.
import { base64Decode } from '../edits/base64';
export const recoverySourceLimit = Number.MAX_SAFE_INTEGER;
export const recoveryRecordLimit = 8;
// A recovery copy keeps the project's files with their paths: libraries, and the files images and
// fonts name, the image tool's acquisitions included. Two paths may hold the same bytes.
type RecoveryFile = { path: string; sha256: string; bytes: Uint8Array };
// The book a file of one was opened within (LANGUAGE §7): the main file's project path, one
// of the kept files, and this file's. Restored, the file opens within its book again.
type RecoveryBook = { main: string; path: string };
type RecoveryDependencies = {
    profile: Uint8Array | null;
    profileSha256: string | null;
    files: RecoveryFile[] | null;
    book?: RecoveryBook | null;
};
export type RecoveryDependencyInput = {
    // The session's files generation these files were read at: a new one reads them again.
    generation: number;
    profile: string | null;
    files: { path: string; bytes: string }[] | null;
    book?: RecoveryBook | null;
};
export type RecoveryRecord = {
    id: string;
    token: string;
    // 1 holds source alone; 3 also the profile and the project's files. A record of an earlier
    // version is read for its source alone.
    version: 1 | 2 | 3;
    dependencies?: RecoveryDependencies;
    generation: number;
    owner: string;
    name: string;
    bytes: Uint8Array;
    sha256: string;
};
export type RecoveryEntry = { id: string; value: unknown };
export interface RecoveryStore {
    list(): Promise<RecoveryEntry[]>;
    write(record: RecoveryRecord, expected: string | null): Promise<void>;
    discard(id: string, token: unknown): Promise<void>;
}
export async function sourceDigest(bytes: Uint8Array) {
    return Array.from(
        new Uint8Array(await crypto.subtle.digest('SHA-256', new Uint8Array(bytes))),
        (b) => b.toString(16).padStart(2, '0'),
    ).join('');
}
const validHash = (value: unknown): value is string =>
    typeof value === 'string' && /^[0-9a-f]{64}$/.test(value);
const validPath = (value: unknown): value is string =>
    typeof value === 'string' && value.length > 0 && value.length < 256;
const projectPath = (value: unknown): value is string =>
    typeof value === 'string' &&
    value.length < 256 &&
    /^[A-Za-z0-9._-]+(?:\/[A-Za-z0-9._-]+)*\.litryn$/.test(value) &&
    !value.split('/').some((part) => part === '.' || part === '..');
// A kept book context names two project files, the main file among the kept files.
function copyBook(
    value: unknown,
    files: { path: string }[] | null,
): RecoveryBook | null | undefined {
    if (value === undefined || value === null) return value;
    const b = value as RecoveryBook;
    if (
        typeof b !== 'object' ||
        Object.keys(b).length !== 2 ||
        !projectPath(b.main) ||
        !projectPath(b.path) ||
        b.main === b.path ||
        (files !== null && !files.some((f) => f.path === b.main))
    )
        throw Error('Invalid recovery book.');
    return { main: b.main, path: b.path };
}
export const recordVersions = [1, 2, 3];
function copyDependencies(value: RecoveryDependencies, sourceLength: number): RecoveryDependencies {
    if (
        !value ||
        (value.profile !== null &&
            (!(value.profile instanceof Uint8Array) ||
                !value.profile.length ||
                !validHash(value.profileSha256))) ||
        (value.profile === null && value.profileSha256 !== null) ||
        (value.files !== null && !Array.isArray(value.files))
    )
        throw Error('Invalid recovery dependency inventory.');
    let total = sourceLength + (value.profile?.length ?? 0);
    const paths = new Set<string>();
    for (const file of value.files ?? []) {
        if (
            !file ||
            !validPath(file.path) ||
            paths.has(file.path) ||
            !validHash(file.sha256) ||
            !(file.bytes instanceof Uint8Array) ||
            !file.bytes.length
        )
            throw Error('Invalid recovery file.');
        paths.add(file.path);
        total += file.path.length + 32 + file.bytes.length;
    }
    if (total > recoverySourceLimit) throw Error('Recovery dependency allowance exceeded.');
    const book = copyBook(value.book, value.files);
    return {
        profile: value.profile === null ? null : new Uint8Array(value.profile),
        profileSha256: value.profileSha256,
        files:
            value.files === null
                ? null
                : value.files.map((f) => ({
                      path: f.path,
                      sha256: f.sha256,
                      bytes: new Uint8Array(f.bytes),
                  })),
        ...(book === undefined ? {} : { book }),
    };
}
export async function checkedRecovery(entry: RecoveryEntry): Promise<RecoveryRecord> {
    const r = entry.value as RecoveryRecord;
    if (
        !r ||
        !recordVersions.includes(r.version) ||
        r.id !== entry.id ||
        typeof r.token !== 'string' ||
        typeof r.owner !== 'string' ||
        !Number.isSafeInteger(r.generation) ||
        r.generation < 1 ||
        typeof r.name !== 'string' ||
        r.name.length > 255 ||
        !(r.bytes instanceof Uint8Array) ||
        r.bytes.length > recoverySourceLimit ||
        !validHash(r.sha256) ||
        (r.version === 1 && r.dependencies !== undefined)
    )
        throw Error('Incompatible or corrupt recovery record; preserved for download or Discard.');
    // Snapshot all borrowed bytes/metadata before the first asynchronous digest.
    const result: RecoveryRecord = {
        id: r.id,
        token: r.token,
        owner: r.owner,
        generation: r.generation,
        name: r.name,
        version: r.version,
        bytes: new Uint8Array(r.bytes),
        sha256: r.sha256,
    };
    if (r.version === 3) result.dependencies = copyDependencies(r.dependencies!, r.bytes.length);
    if ((await sourceDigest(result.bytes)) !== result.sha256)
        throw Error('Corrupt recovery source; preserved for download or Discard.');
    const dependencies = result.dependencies;
    if (
        dependencies?.profile &&
        (await sourceDigest(dependencies.profile)) !== dependencies.profileSha256
    )
        throw Error('Corrupt recovery profile; exact source remains downloadable.');
    for (const file of dependencies?.files ?? [])
        if ((await sourceDigest(file.bytes)) !== file.sha256)
            throw Error('Corrupt recovery file; exact source remains downloadable.');
    return result;
}
// Source always wins the allowance. Files or a profile too large become an explicitly
// incomplete source checkpoint; no file is truncated.
export async function checkpointDependencies(
    input: RecoveryDependencyInput,
    sourceLength: number,
): Promise<RecoveryDependencies> {
    if (
        !Number.isSafeInteger(input.generation) ||
        input.generation < 0 ||
        (input.profile !== null && typeof input.profile !== 'string') ||
        (input.files !== null && !Array.isArray(input.files))
    )
        throw Error('Invalid acknowledged dependency inventory.');
    const decode = (text: string) => {
        const bytes = base64Decode(text);
        if (!bytes) throw Error('Noncanonical recovery bytes.');
        return bytes;
    };
    let profile = input.profile === null ? null : decode(input.profile),
        files: RecoveryDependencies['files'] = null;
    if (profile && !profile.length) throw Error('Recovery profile size.');
    if (sourceLength + (profile?.length ?? 0) > recoverySourceLimit) profile = null;
    let total = sourceLength + (profile?.length ?? 0);
    const paths = new Set<string>();
    if (input.files !== null) {
        for (const file of input.files) {
            if (
                !file ||
                !validPath(file.path) ||
                paths.has(file.path) ||
                typeof file.bytes !== 'string' ||
                !file.bytes.length
            )
                throw Error('Invalid acknowledged recovery file.');
            paths.add(file.path);
            // Conservative preflight before decoding any file allocation.
            total += file.path.length + 32 + (file.bytes.length / 4) * 3;
        }
        if (total <= recoverySourceLimit) {
            files = [];
            for (const file of input.files) {
                const bytes = decode(file.bytes);
                files.push({ path: file.path, sha256: await sourceDigest(bytes), bytes });
            }
        }
    }
    const book = copyBook(input.book, files);
    return {
        profile,
        profileSha256: profile === null ? null : await sourceDigest(profile),
        files,
        ...(book === undefined ? {} : { book }),
    };
}
