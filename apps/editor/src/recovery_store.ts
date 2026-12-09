// Exact source checkpoints, independent of native history, trust and file saves.
// No fixed allowance (ROADMAP D11): the browser's storage quota refuses a write it cannot hold.
export const recoverySourceLimit = Number.MAX_SAFE_INTEGER;
export const recoveryRecordLimit = 8;
// A recovery copy keeps the project's files with their paths: libraries, and the files images and
// fonts name, the image tool's acquisitions included. Two paths may hold the same bytes.
export type RecoveryFile = { path: string; sha256: string; bytes: Uint8Array };
// The book a file of one was opened within (LANGUAGE_12 §7): the main file's project path, one
// of the kept files, and this file's. Restored, the file opens within its book again.
export type RecoveryBook = { main: string; path: string };
export type RecoveryDependencies = {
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
const recordVersions = [1, 2, 3];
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
async function checkpointDependencies(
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
        const binary = atob(text);
        if (btoa(binary) !== text) throw Error('Noncanonical recovery bytes.');
        return Uint8Array.from(binary, (c) => c.charCodeAt(0));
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
export function openRecoveryStore(factory: IDBFactory = indexedDB): Promise<RecoveryStore> {
    return new Promise((resolve, reject) => {
        const request = factory.open('litryn-source-recovery', 1);
        let blocked = false;
        request.onupgradeneeded = (event) => {
            if (event.oldVersion !== 0) {
                request.transaction!.abort();
                return;
            }
            request.result.createObjectStore('checkpoints', { keyPath: 'id' });
        };
        request.onerror = () => reject(request.error);
        request.onblocked = () => {
            blocked = true;
            reject(Error('Recovery storage is blocked by another connection.'));
        };
        request.onsuccess = () => {
            const db = request.result;
            if (blocked) {
                db.close();
                return;
            }
            db.onversionchange = () => db.close();
            // Resolve writes only on transaction completion, never request success.
            function transaction<T>(
                mode: IDBTransactionMode,
                work: (
                    store: IDBObjectStore,
                    done: (value: T) => void,
                    fail: (reason: string) => void,
                ) => void,
            ): Promise<T> {
                return new Promise((ok, no) => {
                    const tx = db.transaction('checkpoints', mode, { durability: 'strict' });
                    let result: T,
                        failure: Error | null = null;
                    tx.oncomplete = () => ok(result);
                    tx.onabort = () =>
                        no(failure || tx.error || Error('Recovery transaction interrupted.'));
                    const fail = (reason: string) => {
                        failure = Error(reason);
                        tx.abort();
                    };
                    try {
                        work(
                            tx.objectStore('checkpoints'),
                            (value) => {
                                result = value;
                            },
                            fail,
                        );
                    } catch (error) {
                        failure = error instanceof Error ? error : Error(String(error));
                        tx.abort();
                    }
                });
            }
            resolve({
                list: () =>
                    transaction('readonly', (store, done, fail) => {
                        const rows: RecoveryEntry[] = [],
                            cursor = store.openCursor();
                        cursor.onsuccess = () => {
                            const c = cursor.result;
                            if (!c) {
                                done(rows);
                                return;
                            }
                            if (rows.length >= recoveryRecordLimit) {
                                fail('Recovery record limit exceeded; storage left unchanged.');
                                return;
                            }
                            rows.push({ id: String(c.key), value: c.value });
                            c.continue();
                        };
                    }),
                write: (record, expected) => {
                    if (record.bytes.length > recoverySourceLimit)
                        return Promise.reject(Error('Recovery source limit exceeded.'));
                    return transaction('readwrite', (store, done, fail) => {
                        const get = store.get(record.id);
                        get.onsuccess = () => {
                            const old = get.result as RecoveryRecord | undefined;
                            if (
                                expected === null
                                    ? old !== undefined
                                    : !old ||
                                      !recordVersions.includes(old.version) ||
                                      old.token !== expected ||
                                      old.owner !== record.owner ||
                                      record.generation !== old.generation + 1
                            ) {
                                fail(
                                    'Recovery copy changed or was discarded; choose persistence again to create a new copy.',
                                );
                                return;
                            }
                            const put = () => {
                                try {
                                    store.put(record);
                                    done(undefined);
                                } catch (error) {
                                    fail(String(error));
                                }
                            };
                            if (expected === null) {
                                const count = store.count();
                                count.onsuccess = () =>
                                    count.result >= recoveryRecordLimit
                                        ? fail('Recovery is full; explicitly discard a copy first.')
                                        : put();
                            } else put();
                        };
                    });
                },
                discard: (id, token) =>
                    transaction('readwrite', (store, done, fail) => {
                        const get = store.get(id);
                        get.onsuccess = () => {
                            if (!get.result || get.result.token !== token) {
                                fail('Recovery copy changed; refresh before Discard.');
                                return;
                            }
                            store.delete(id);
                            done(undefined);
                        };
                    }),
            });
        };
    });
}

export type AcknowledgedSource = {
    document: string;
    revision: string;
    source: string;
    name: string;
};
// One active write and one newest pending snapshot. Each document/re-enable forks
// to a new random record; no tab can inherit an old writer merely by copying a URL.
export class RecoveryWriter {
    private enabled = false;
    private active = false;
    private pending: {
        snapshot: AcknowledgedSource;
        dependencies?: RecoveryDependencyInput;
        record: { id: string; token: string | null; generation: number; document: string };
    } | null = null;
    private record: {
        id: string;
        token: string | null;
        generation: number;
        document: string;
    } | null = null;
    private key = '';
    private epoch = 0;
    private readonly owner = crypto.randomUUID();
    private store: RecoveryStore;
    private report: (message: string) => void;
    constructor(store: RecoveryStore, report: (message: string) => void) {
        this.store = store;
        this.report = report;
    }
    enable(value: boolean) {
        this.enabled = value;
        this.pending = null;
        this.record = null;
        this.key = '';
        this.epoch++;
        this.report(
            value
                ? 'Recovery enabled; awaiting acknowledged source.'
                : 'Recovery off. Existing copies remain in this browser.',
        );
    }
    observe(snapshot: AcknowledgedSource, dependencies?: RecoveryDependencyInput) {
        if (!this.enabled) return;
        const key = JSON.stringify([
            snapshot.document,
            snapshot.revision,
            snapshot.name,
            dependencies?.generation,
            dependencies?.profile,
            dependencies?.files !== null && dependencies?.files !== undefined,
            dependencies?.book ?? null,
        ]);
        if (key === this.key) return;
        this.key = key;
        if (!this.record || this.record.document !== snapshot.document)
            this.record = {
                id: crypto.randomUUID(),
                token: null,
                generation: 0,
                document: snapshot.document,
            };
        this.pending = {
            snapshot: { ...snapshot },
            record: this.record,
            dependencies: dependencies
                ? {
                      ...dependencies,
                      files: Array.isArray(dependencies.files)
                          ? dependencies.files.map((f) => ({ ...f }))
                          : dependencies.files,
                  }
                : undefined,
        };
        this.report('Recovery pending; last completed checkpoint remains available.');
        void this.pump();
    }
    private async pump() {
        if (this.active || !this.pending || !this.enabled) return;
        const next = this.pending,
            epoch = this.epoch;
        this.pending = null;
        this.active = true;
        try {
            if (next.snapshot.source.length > 4 * Math.ceil(recoverySourceLimit / 3))
                throw Error('Recovery source limit exceeded.');
            const bytes = Uint8Array.from(atob(next.snapshot.source), (c) => c.charCodeAt(0));
            if (bytes.length > recoverySourceLimit) throw Error('Recovery source limit exceeded.');
            const dependencies = next.dependencies
                ? await checkpointDependencies(next.dependencies, bytes.length)
                : undefined;
            const sha256 = await sourceDigest(bytes);
            if (epoch !== this.epoch) return;
            const token = crypto.randomUUID(),
                generation = next.record.generation + 1;
            if (!Number.isSafeInteger(generation)) throw Error('Recovery generation exhausted.');
            const record: RecoveryRecord = {
                version: dependencies ? 3 : 1,
                ...(dependencies ? { dependencies } : {}),
                id: next.record.id,
                owner: this.owner,
                token,
                generation,
                bytes,
                sha256,
                name: next.snapshot.name,
            };
            if (epoch !== this.epoch) return;
            await this.store.write(record, next.record.token);
            next.record.token = token;
            next.record.generation = generation;
            if (epoch === this.epoch && next.record === this.record && !this.pending)
                this.report(
                    dependencies && (!dependencies.profile || dependencies.files === null)
                        ? 'Recovery checkpoint persisted locally: source only; profile/files incomplete. Not Saved to file.'
                        : 'Recovery checkpoint persisted locally. Not Saved to file.',
                );
        } catch (error) {
            if (epoch === this.epoch) {
                this.enabled = false;
                this.pending = null;
                this.report(
                    `Recovery failed: ${String(error)} Previous copies remain; editing is available.`,
                );
            }
        } finally {
            this.active = false;
            void this.pump();
        }
    }
}
