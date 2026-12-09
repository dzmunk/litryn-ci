import { $ } from './dom';
import type { EditorPorts } from './editor_ports';
import {
    checkedRecovery,
    openRecoveryStore,
    RecoveryWriter,
    recoverySourceLimit,
} from './recovery_store';
import type { Snapshot } from './protocol';
import type { RecoveryDependencyInput, RecoveryRecord, RecoveryStore } from './recovery_store';

export function createLocalRecovery(
    ports: Pick<EditorPorts, 'current' | 'replaceDocument' | 'download' | 'queryRecoveryFiles'>,
    storageFactory: () => Promise<RecoveryStore> = openRecoveryStore,
): Pick<EditorPorts, 'checkpoint'> {
    if (document.documentElement.dataset.litrynBrowserOwned !== 'true')
        return { checkpoint: () => {} };
    const panel = $('local-recovery'),
        choice = $<HTMLInputElement>('recovery-enabled'),
        status = $('recovery-status'),
        rows = $('recovery-records');
    panel.hidden = false;
    let writer: RecoveryWriter | null = null,
        refreshGeneration = 0,
        epoch = 0,
        active = false,
        attempted = '',
        inventory: {
            document: string;
            generation: number;
            files: RecoveryDependencyInput['files'];
        } | null = null;
    const encode = (bytes: Uint8Array) => {
        let binary = '';
        for (const byte of bytes) binary += String.fromCharCode(byte);
        return btoa(binary);
    };
    function complete(record: RecoveryRecord) {
        const d = record.dependencies;
        return (
            !!d?.profile && d.files !== null && encode(d.profile) === ports.current?.projectProfile
        );
    }
    function checkpoint(snapshot: Snapshot) {
        if (!choice.checked || !writer) return;
        // The files are read again whenever the session's files change: supplied, replaced or
        // acquired by the image tool. A session that never had a file has none to keep.
        const generation = snapshot.filesGeneration ?? 0;
        if (inventory?.document !== snapshot.document || inventory.generation !== generation)
            inventory = null;
        writer.observe(snapshot, {
            generation,
            profile: snapshot.projectProfile ?? null,
            files: generation === 0 ? [] : (inventory?.files ?? null),
            // A file of a book keeps its book: restored, it opens within it again.
            book: snapshot.book ?? null,
        });
        const key = JSON.stringify([epoch, snapshot.document, snapshot.revision, generation]);
        if (!generation || inventory || active || key === attempted) return;
        active = true;
        const captureEpoch = epoch;
        // Adoption runs inside the session owner. Defer observation until its finally
        // releases the command; the query itself still checks actual admission.
        queueMicrotask(() => {
            attempted = key;
            void ports
                .queryRecoveryFiles(snapshot.document, snapshot.revision)
                .then((result) => {
                    if (
                        captureEpoch !== epoch ||
                        !choice.checked ||
                        ports.current?.document !== snapshot.document ||
                        ports.current.filesGeneration !== generation ||
                        result.filesGeneration !== generation
                    )
                        return;
                    inventory = {
                        document: snapshot.document,
                        generation,
                        files: result.recoveryFiles ?? null,
                    };
                    checkpoint(ports.current);
                })
                .catch((error) => {
                    if (
                        captureEpoch === epoch &&
                        choice.checked &&
                        ports.current?.document === snapshot.document
                    )
                        report(
                            `Recovery files unavailable: ${String(error)} Exact source checkpoint remains available; Refresh to try again.`,
                        );
                })
                .finally(() => {
                    active = false;
                    const current = ports.current;
                    if (
                        current &&
                        choice.checked &&
                        (captureEpoch !== epoch ||
                            current.document !== snapshot.document ||
                            current.revision !== snapshot.revision)
                    )
                        checkpoint(current);
                });
        });
    }
    const store = storageFactory();
    const report = (text: string) => {
        if (status.textContent !== text) status.textContent = text;
    };
    async function refresh() {
        const generation = ++refreshGeneration;
        try {
            const storage = await store,
                entries = await storage.list();
            if (generation !== refreshGeneration) return;
            rows.replaceChildren();
            for (const entry of entries) {
                const row = document.createElement('div'),
                    label = document.createElement('span');
                const value = entry.value as Partial<RecoveryRecord> | null;
                let valid = true,
                    checked: RecoveryRecord | null = null;
                try {
                    checked = await checkedRecovery(entry);
                } catch {
                    valid = false;
                }
                if (generation !== refreshGeneration) return;
                label.textContent = `${typeof value?.name === 'string' ? value.name.slice(0, 255) : 'Unknown document'} — ${valid ? (complete(checked!) ? 'checkpoint with files and matching profile' : 'source-only checkpoint; dependencies unavailable or profile differs') : 'incompatible or corrupt; preserved'}`;
                row.dataset.recoveryId = entry.id;
                row.append(label);
                const action = (name: string, run: () => Promise<void>, disabled = false) => {
                    const button = document.createElement('button');
                    button.textContent = name;
                    button.disabled = disabled;
                    button.addEventListener('click', () => {
                        button.disabled = true;
                        void run()
                            .catch((error) => report(String(error)))
                            .finally(() => {
                                button.disabled = disabled;
                            });
                    });
                    row.append(button);
                };
                action(
                    'Restore',
                    async () => {
                        const documentId = ports.current?.document;
                        const current = (await storage.list()).find((r) => r.id === entry.id);
                        if (!current || (current.value as RecoveryRecord)?.token !== value?.token)
                            throw Error('Recovery copy changed; Refresh before restoring.');
                        const restored = await checkedRecovery(current);
                        if (ports.current?.document !== documentId)
                            throw Error(
                                'Document changed before Restore; choose the recovery copy again.',
                            );
                        const full = complete(restored);
                        if (
                            !full &&
                            !confirm(
                                'Restore exact source only? Matching profile/files are unavailable. The source may not render until its dependencies are supplied.',
                            )
                        )
                            return;
                        // Files return at their paths: libraries as libraries, the rest as the
                        // files images and fonts name.
                        const files = full ? restored.dependencies!.files! : [];
                        const restoredAs = (library: boolean) =>
                            files
                                .filter((f) => f.path.endsWith('.litryn') === library)
                                .map((f) => ({ path: f.path, bytes: encode(f.bytes) }));
                        // One transaction: a file the session refuses refuses the Restore and
                        // keeps the current document; the exact source alone may still return.
                        const book = full ? restored.dependencies!.book : null;
                        const refused = await ports.replaceDocument('open', {
                            bytes: encode(restored.bytes),
                            name: restored.name,
                            ...(full
                                ? {
                                      profile: encode(restored.dependencies!.profile!),
                                      libraries: restoredAs(true),
                                      assets: restoredAs(false),
                                  }
                                : {}),
                            // Within its book again, its main file among the restored files.
                            ...(book ? { book: book.main, bookPath: book.path } : {}),
                        });
                        if (!full || !refused) return;
                        const reason = `Restore refused${refused.refusedFile ? `: the file ${refused.refusedFile} could not be used` : ''}. The current document is unchanged.`;
                        report(reason);
                        if (
                            ports.current?.document === documentId &&
                            confirm(
                                `${reason} Restore exact source only? The source may not render until its dependencies are supplied.`,
                            )
                        )
                            await ports.replaceDocument('open', {
                                bytes: encode(restored.bytes),
                                name: restored.name,
                            });
                    },
                    !valid,
                );
                const downloadable =
                    value?.bytes instanceof Uint8Array && value.bytes.length <= recoverySourceLimit;
                action(
                    'Download recovery copy',
                    async () => {
                        if (downloadable)
                            ports.download(
                                value!.bytes!,
                                typeof value?.name === 'string'
                                    ? value.name.slice(0, 255)
                                    : 'recovery.litryn',
                            );
                    },
                    !downloadable,
                );
                action('Discard', async () => {
                    if (!confirm('Discard this local recovery copy? This cannot be undone.'))
                        return;
                    choice.checked = false;
                    epoch++;
                    inventory = null;
                    writer?.enable(false);
                    await storage.discard(entry.id, value?.token);
                    report('Recovery copy discarded. Local persistence is off in this tab.');
                    await refresh();
                });
                rows.append(row);
            }
            if (!entries.length) rows.textContent = 'No local recovery copies.';
        } catch (error) {
            report(`Recovery unavailable: ${String(error)} Editing remains available.`);
        }
    }
    choice.addEventListener('change', () => {
        const selected = choice.checked,
            selectedEpoch = ++epoch;
        inventory = null;
        attempted = '';
        void store
            .then((storage) => {
                if (choice.checked !== selected || selectedEpoch !== epoch) return;
                writer ||= new RecoveryWriter(storage, (text) => {
                    report(text);
                    if (text.startsWith('Recovery failed')) {
                        choice.checked = false;
                        epoch++;
                    }
                    if (text.startsWith('Recovery checkpoint')) void refresh();
                });
                writer.enable(selected);
                if (selected && ports.current) checkpoint(ports.current);
            })
            .catch((error) => {
                choice.checked = false;
                report(`Recovery unavailable: ${String(error)}`);
            });
    });
    $('recovery-refresh').addEventListener('click', () => {
        attempted = '';
        if (ports.current) checkpoint(ports.current);
        void refresh();
    });
    void refresh();
    return { checkpoint };
}
