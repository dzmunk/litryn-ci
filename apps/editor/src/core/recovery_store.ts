// The browser's store of recovery copies and the writer that keeps this tab's copy current.
import { Refusal, fault, refusal, say, shown } from '../messages/say';
import {
    type RecoveryDependencyInput,
    type RecoveryEntry,
    type RecoveryRecord,
    type RecoveryStore,
    checkpointDependencies,
    recordVersions,
    recoveryRecordLimit,
    recoverySourceLimit,
    sourceDigest,
} from './recovery_records';
import { base64Bytes } from '../edits/base64';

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
                    fail: (reason: Error) => void,
                ) => void,
            ): Promise<T> {
                return new Promise((ok, no) => {
                    const tx = db.transaction('checkpoints', mode, { durability: 'strict' });
                    let result: T,
                        failure: Error | null = null;
                    tx.oncomplete = () => ok(result);
                    tx.onabort = () =>
                        no(failure || tx.error || Error('Recovery transaction interrupted.'));
                    const fail = (reason: Error) => {
                        failure = reason;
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
                        failure =
                            error instanceof Error
                                ? error
                                : Error('Recovery failed', { cause: error });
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
                                fail(refusal('recovery.full'));
                                return;
                            }
                            rows.push({ id: String(c.key), value: c.value });
                            c.continue();
                        };
                    }),
                write: (record, expected) => {
                    if (record.bytes.length > recoverySourceLimit)
                        return Promise.reject(refusal('recovery.too-large'));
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
                                fail(refusal('recovery.copy-gone'));
                                return;
                            }
                            const put = () => {
                                try {
                                    store.put(record);
                                    done(undefined);
                                } catch (error) {
                                    fail(
                                        error instanceof Error
                                            ? error
                                            : Error('Recovery failed', { cause: error }),
                                    );
                                }
                            };
                            if (expected === null) {
                                const count = store.count();
                                count.onsuccess = () =>
                                    count.result >= recoveryRecordLimit
                                        ? fail(refusal('recovery.full'))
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
                                fail(refusal('recovery.copy-changed'));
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

/** What a report of the writer says beside its text: a copy was kept, or writing failed and
 * stopped. */
type RecoveryState = 'kept' | 'failed';

type AcknowledgedSource = {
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
    private report: (message: string, state?: RecoveryState) => void;
    constructor(store: RecoveryStore, report: (message: string, state?: RecoveryState) => void) {
        this.store = store;
        this.report = report;
    }
    enable(value: boolean) {
        this.enabled = value;
        this.pending = null;
        this.record = null;
        this.key = '';
        this.epoch++;
        this.report(say(value ? 'recovery.on' : 'recovery.off'));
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
                throw refusal('recovery.too-large');
            const bytes = base64Bytes(next.snapshot.source);
            if (bytes.length > recoverySourceLimit) throw refusal('recovery.too-large');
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
                    say(
                        dependencies && (!dependencies.profile || dependencies.files === null)
                            ? 'recovery.kept-source'
                            : 'recovery.kept',
                    ),
                    'kept',
                );
        } catch (error) {
            if (epoch === this.epoch) {
                this.enabled = false;
                this.pending = null;
                fault(error);
                this.report(
                    error instanceof Refusal
                        ? say('recovery.failed-because', { reason: shown(error) })
                        : say('recovery.failed'),
                    'failed',
                );
            }
        } finally {
            this.active = false;
            void this.pump();
        }
    }
}
