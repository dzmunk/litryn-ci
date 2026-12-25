// Local recovery: opt-in checkpoints of the acknowledged source, with the project's files and
// profile when the session can read them, kept in this browser apart from history, trust and
// Save; and the explicit, untrusted Restore of a kept copy (EDITOR_APP "Local recovery").
import { fault, refusal, say } from '../messages/say';
import type { Snapshot } from '../protocol';
import type { Answers, HostFixed } from '../replies';
import {
    type RecoveryEntry,
    type RecoveryRecord,
    type RecoveryStore,
    checkedRecovery,
    recoverySourceLimit,
} from './recovery_records';
import { RecoveryWriter } from './recovery_store';
import { base64Encode } from '../edits/base64';

interface RecoveryDeps {
    readonly session: {
        current(): Snapshot | null;
        /** The lease's fixed part (core/session.ts `host`): the profile the session runs with. */
        host(): HostFixed | null;
        queryRecoveryFiles(document: string, revision: string): Promise<Answers['recovery-files']>;
    };
    /** Opens a document in place of the current one; the refusal it showed, or null. */
    replaceDocument(route: string, extra: Record<string, unknown>): Promise<Snapshot | null>;
    download(bytes: Uint8Array, name: string): void;
    storage(): Promise<RecoveryStore>;
    /** The state line. */
    report(text: string): void;
    /** Persistence turned itself on or off, or the kept copies changed. */
    changed(): void;
    confirm(question: string): boolean;
}

/** One kept copy as the list shows it. */
interface RecoveryCopy {
    readonly id: string;
    readonly label: string;
    readonly restorable: boolean;
    readonly downloadable: boolean;
    readonly entry: RecoveryEntry;
}

export interface RecoveryService {
    /** Persistence is on in this tab. */
    readonly enabled: boolean;
    /** Keeps the acknowledged snapshot, reading its files once per files generation. */
    checkpoint(snapshot: Snapshot): void;
    enable(on: boolean): void;
    /** Reads the current document's files again. */
    retry(): void;
    copies(): Promise<RecoveryCopy[]>;
    restore(copy: RecoveryCopy): Promise<void>;
    download(copy: RecoveryCopy): void;
    discard(copy: RecoveryCopy): Promise<void>;
}

interface Recovery {
    readonly deps: RecoveryDeps;
    readonly store: Promise<RecoveryStore>;
    writer: RecoveryWriter | null;
    enabled: boolean;
    // Each enable, disable and discard starts an epoch; a late answer of an earlier one is dropped.
    epoch: number;
    active: boolean;
    attempted: string;
    inventory: { document: string; generation: number; files: FileInventory } | null;
}
type FileInventory = { path: string; bytes: string }[] | null;

const encode = base64Encode;

/** Whether a copy holds its files and the profile the session runs with. */
function complete(r: Recovery, record: RecoveryRecord) {
    const d = record.dependencies;
    return (
        !!d?.profile &&
        d.files !== null &&
        encode(d.profile) === r.deps.session.host()?.projectProfile
    );
}

function checkpoint(r: Recovery, snapshot: Snapshot) {
    if (!r.enabled || !r.writer) return;
    // The files are read again whenever the session's files change: supplied, replaced or
    // acquired by the image tool. A session that never had a file has none to keep.
    const generation = snapshot.filesGeneration ?? 0;
    if (r.inventory?.document !== snapshot.document || r.inventory.generation !== generation)
        r.inventory = null;
    r.writer.observe(snapshot, {
        generation,
        profile: r.deps.session.host()?.projectProfile ?? null,
        files: generation === 0 ? [] : (r.inventory?.files ?? null),
        // A file of a book keeps its book: restored, it opens within it again.
        book: snapshot.book ?? null,
    });
    const key = JSON.stringify([r.epoch, snapshot.document, snapshot.revision, generation]);
    if (!generation || r.inventory || r.active || key === r.attempted) return;
    r.active = true;
    // Adoption runs inside the session owner. Defer observation until its finally
    // releases the command; the query itself still checks actual admission.
    queueMicrotask(() => readFiles(r, snapshot, generation, key));
}

function readFiles(r: Recovery, snapshot: Snapshot, generation: number, key: string) {
    const epoch = r.epoch,
        { session } = r.deps;
    r.attempted = key;
    void session
        .queryRecoveryFiles(snapshot.document, snapshot.revision)
        .then((result) => {
            const current = session.current();
            if (
                epoch !== r.epoch ||
                !r.enabled ||
                current?.document !== snapshot.document ||
                current.filesGeneration !== generation ||
                result.filesGeneration !== generation
            )
                return;
            const files = result.recoveryFiles;
            r.inventory = { document: snapshot.document, generation, files };
            checkpoint(r, current);
        })
        .catch((error) => {
            // Refused once the source moved on or waits on input: the next acknowledged
            // snapshot asks again.
            if (r.attempted === key) r.attempted = '';
            if (/waiting for current idle source/.test((error as Error)?.message)) return;
            fault(error);
            if (epoch === r.epoch && r.enabled && session.current()?.document === snapshot.document)
                r.deps.report(say('recovery.files-unread'));
        })
        .finally(() => {
            r.active = false;
            const current = session.current();
            if (
                current &&
                r.enabled &&
                (epoch !== r.epoch ||
                    current.document !== snapshot.document ||
                    current.revision !== snapshot.revision ||
                    // Files supplied while the query ran (a library edited through
                    // Dependencies changes no revision): read them again.
                    (current.filesGeneration ?? 0) !== generation)
            )
                checkpoint(r, current);
        });
}

/** Persistence off in this tab; the kept copies stay. */
function stop(r: Recovery) {
    r.enabled = false;
    r.epoch++;
    r.deps.changed();
}

function enable(r: Recovery, on: boolean) {
    const epoch = ++r.epoch;
    r.enabled = on;
    r.inventory = null;
    r.attempted = '';
    void r.store
        .then((storage) => {
            if (r.enabled !== on || epoch !== r.epoch) return;
            r.writer ||= new RecoveryWriter(storage, (text, state) => {
                r.deps.report(text);
                if (state === 'failed') stop(r);
                if (state === 'kept') r.deps.changed();
            });
            r.writer.enable(on);
            const current = r.deps.session.current();
            if (on && current) checkpoint(r, current);
        })
        .catch((error) => {
            r.enabled = false;
            r.deps.changed();
            fault(error);
            r.deps.report(say('recovery.unavailable'));
        });
}

async function copies(r: Recovery): Promise<RecoveryCopy[]> {
    const storage = await r.store,
        list: RecoveryCopy[] = [];
    for (const entry of await storage.list()) {
        const value = entry.value as Partial<RecoveryRecord> | null;
        let checked: RecoveryRecord | null = null;
        try {
            checked = await checkedRecovery(entry);
        } catch {
            checked = null;
        }
        const name = typeof value?.name === 'string' ? value.name : say('recovery.unnamed');
        const state = !checked
            ? 'recovery.copy-damaged'
            : complete(r, checked)
              ? 'recovery.copy-complete'
              : 'recovery.copy-source';
        list.push({
            id: entry.id,
            label: say(state, { name }),
            restorable: !!checked,
            downloadable:
                value?.bytes instanceof Uint8Array && value.bytes.length <= recoverySourceLimit,
            entry,
        });
    }
    return list;
}

/** The copy as it is stored now, refused when it changed since it was listed. */
async function reread(r: Recovery, copy: RecoveryCopy) {
    const value = copy.entry.value as Partial<RecoveryRecord> | null;
    const now = (await (await r.store).list()).find((entry) => entry.id === copy.id);
    if (!now || (now.value as RecoveryRecord)?.token !== value?.token)
        throw refusal('recovery.copy-changed');
    return checkedRecovery(now).catch((error: unknown) => {
        fault(error);
        throw refusal('recovery.damaged');
    });
}

async function restore(r: Recovery, copy: RecoveryCopy) {
    const { deps } = r,
        documentId = deps.session.current()?.document;
    const restored = await reread(r, copy);
    if (deps.session.current()?.document !== documentId) throw refusal('editor.changed-meanwhile');
    const full = complete(r, restored);
    const sourceOnly = { bytes: encode(restored.bytes), name: restored.name };
    if (!full && !deps.confirm(say('recovery.source-only'))) return;
    if (!full) {
        await deps.replaceDocument('open', sourceOnly);
        return;
    }
    // One transaction: a file the session refuses refuses the Restore and keeps the current
    // document; the exact source alone may still return.
    const refused = await deps.replaceDocument('open', { ...sourceOnly, ...withFiles(restored) });
    if (!refused) return;
    const reason = refused.refusedFile
        ? say('recovery.restore-refused-file', { file: refused.refusedFile })
        : say('recovery.restore-refused');
    deps.report(reason);
    if (
        deps.session.current()?.document === documentId &&
        deps.confirm(say('recovery.source-only-after', { reason }))
    )
        await deps.replaceDocument('open', sourceOnly);
}

/** A complete copy's profile and files, at their paths: libraries as libraries, the rest as the
 * files images and fonts name; a file of a book within its book again. */
function withFiles(restored: RecoveryRecord) {
    const dependencies = restored.dependencies!;
    const files = dependencies.files!;
    const restoredAs = (library: boolean) =>
        files
            .filter((f) => f.path.endsWith('.litryn') === library)
            .map((f) => ({ path: f.path, bytes: encode(f.bytes) }));
    const book = dependencies.book;
    return {
        profile: encode(dependencies.profile!),
        libraries: restoredAs(true),
        assets: restoredAs(false),
        ...(book ? { book: book.main, bookPath: book.path } : {}),
    };
}

async function discard(r: Recovery, copy: RecoveryCopy) {
    if (!r.deps.confirm(say('recovery.discard'))) return;
    const value = copy.entry.value as Partial<RecoveryRecord> | null;
    r.enabled = false;
    r.epoch++;
    r.inventory = null;
    r.writer?.enable(false);
    await (await r.store).discard(copy.id, value?.token);
    r.deps.report(say('recovery.discarded'));
    r.deps.changed();
}

export function createRecoveryService(deps: RecoveryDeps): RecoveryService {
    const r: Recovery = {
        deps,
        store: deps.storage(),
        writer: null,
        enabled: false,
        epoch: 0,
        active: false,
        attempted: '',
        inventory: null,
    };
    return {
        get enabled() {
            return r.enabled;
        },
        checkpoint: (snapshot) => checkpoint(r, snapshot),
        enable: (on) => enable(r, on),
        retry() {
            r.attempted = '';
            const current = deps.session.current();
            if (current) checkpoint(r, current);
        },
        copies: () => copies(r),
        restore: (copy) => restore(r, copy),
        download(copy) {
            const value = copy.entry.value as Partial<RecoveryRecord>;
            if (copy.downloadable)
                deps.download(
                    value.bytes!,
                    typeof value.name === 'string' ? value.name : 'recovery.litryn',
                );
        },
        discard: (copy) => discard(r, copy),
    };
}
