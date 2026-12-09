import { $, encoder } from './dom';
import { decodeProject, requireProjectProfile } from '../host/project.mjs';
import type { EditorPorts } from './editor_ports';
import type { Snapshot } from './protocol';

// Owns saving, renaming.
// Foreign access is restricted to these explicit application ports.
export function createFileOperations(
    ports: Pick<
        EditorPorts,
        | 'checkpoint'
        | 'problemNames'
        | 'current'
        | 'busy'
        | 'pending'
        | 'sourceComposition'
        | 'message'
        | 'continuation'
        | 'status'
        | 'post'
        | 'adopt'
        | 'retire'
        | 'pendingBytes'
        | 'scheduleRender'
        | 'pump'
        | 'compositionStart'
        | 'view'
        | 'sourceBarrier'
        | 'command'
        | 'captureProject'
    >,
): Pick<
    EditorPorts,
    | 'saving'
    | 'replaceDocument'
    | 'bytes'
    | 'download'
    | 'recovery'
    | 'renaming'
    | 'renameDocument'
    | 'filenameInput'
    | 'save'
> {
    let saving = false;
    // Open with files is one transaction: a refusal, a file's included, leaves this document as
    // it was. Returns the refusal, or null when the document was replaced or nothing was sent.
    async function replaceDocument(
        route: string,
        extra: Record<string, unknown> = {},
    ): Promise<Snapshot | null> {
        if (!ports.current || ports.busy || ports.pending.length || ports.sourceComposition) {
            ports.message('Finish pending input before changing documents.');
            return null;
        }
        if (
            (ports.continuation.recovery ||
                ports.continuation.recoveryActions.length ||
                (!ports.current.saved && !ports.current.exported)) &&
            !confirm('Discard unsaved / unexported changes in this document?')
        )
            return null;
        ports.busy = true;
        ports.status();
        try {
            const next = await ports.post(route, {
                document: ports.current.document,
                sequence: String(BigInt(ports.current.highWater) + 1n),
                revision: ports.current.revision,
                ...extra,
            });
            if (next.status) {
                ports.adopt(next);
                ports.message(
                    next.refusedFile && next.imageRefusal
                        ? `Open refused: the file ${next.refusedFile}: ${ports.problemNames[next.imageRefusal] ?? `problem ${next.imageRefusal}`}. The current document is unchanged.`
                        : next.refusedFile
                          ? `Open refused: the file ${next.refusedFile} could not be used (bytes that are not its kind of file, or past the session's storage). The current document is unchanged.`
                          : 'Open refused: the source or one of its files could not be used. The current document is unchanged.',
                );
                return next;
            }
            ports.retire();
            ports.pending = [];
            ports.pendingBytes = 0;
            ports.continuation.recovery = '';
            ports.continuation.recoveryActions = [];
            ports.adopt(next, true);
            ports.scheduleRender();
        } catch (error) {
            ports.message(String(error));
        } finally {
            ports.busy = false;
            ports.status();
            void ports.pump();
        }
        return null;
    }
    function bytes(value: string) {
        return Uint8Array.from(atob(value), (c) => c.charCodeAt(0));
    }
    function download(bytes: Uint8Array, name: string) {
        const url = URL.createObjectURL(
            new Blob([new Uint8Array(bytes)], { type: 'application/octet-stream' }),
        );
        const a = document.createElement('a');
        a.href = url;
        a.download = name;
        a.click();
        setTimeout(() => URL.revokeObjectURL(url), 60000);
    }
    function recovery() {
        if (!ports.current) return;
        const draft =
            ports.sourceComposition && ports.compositionStart
                ? ports.compositionStart.doc.toString()
                : ports.view.state.doc.toString();
        const details = {
            document: ports.current.document,
            revision: ports.current.revision,
            acknowledgedSource: {
                name: ports.current.name,
                encoding: 'base64',
                bytes: ports.current.source,
            },
            committed: false,
            projectedSourceDraft: draft,
            pendingSource: ports.pending.map((p) => p.changes),
            unsentVisualText: ports.continuation.recovery,
            unsentVisualIntentions: ports.continuation.recoveryActions,
        };
        download(
            encoder.encode(JSON.stringify(details, null, 2)),
            `${ports.current.name}.recovery.json`,
        );
        ports.message(
            'Recovery bundle download requested: exact acknowledged source bytes (base64) and separate uncommitted draft/intentions. This is not a saved-file acknowledgement.',
        );
    }
    let renaming = false;
    async function renameDocument(value: string) {
        if (!ports.current || renaming) return;
        renaming = true;
        const documentId = ports.current.document;
        try {
            await ports.sourceBarrier();
            if (ports.current.document !== documentId)
                throw Error('Document changed before renaming.');
            const name = value.trim().endsWith('.litryn') ? value.trim() : value.trim() + '.litryn';
            if (!value.trim()) throw Error('Enter a document filename.');
            if (name === ports.current.name) return;
            const next = await ports.post('rename', {
                document: documentId,
                revision: ports.current.revision,
                nameVersion: ports.current.nameVersion,
                name,
            });
            if (ports.current.document !== documentId) return;
            // Metadata acknowledgement cannot replace a newer source presentation.
            ports.current.name = next.name;
            ports.current.nameVersion = next.nameVersion;
            ports.checkpoint(ports.current);
            $<HTMLInputElement>('document-name').value = ports.current.name;
            ports.status();
            ports.message('Document name updated. Existing files have not been renamed.');
        } catch (error) {
            ports.message(String(error));
        } finally {
            renaming = false;
        }
    }
    const filenameInput = $<HTMLInputElement>('document-name');
    filenameInput.addEventListener('change', () => void renameDocument(filenameInput.value));
    filenameInput.addEventListener('keydown', (event) => {
        if (event.isComposing) return;
        if (event.key === 'Escape') {
            event.preventDefault();
            filenameInput.value = ports.current?.name || '';
            filenameInput.blur();
        }
        if (event.key === 'Enter') {
            event.preventDefault();
            void renameDocument(filenameInput.value);
            filenameInput.blur();
        }
    });
    async function save(downloadOnly = false, project = false) {
        if (!ports.current || saving || ports.sourceComposition) {
            ports.message('Finish composition or the current save first.');
            return;
        }
        const documentId = ports.current.document;
        saving = true;
        // Acquire browser activation now; snapshot only after the pending source barrier.
        try {
            const picker = downloadOnly
                ? null
                : window.showSaveFilePicker?.({
                      suggestedName: project ? ports.current.name + '-project' : ports.current.name,
                      types: project
                          ? [
                                {
                                    description: 'Litryn project',
                                    accept: { 'application/octet-stream': ['.litryn-project'] },
                                },
                            ]
                          : [
                                {
                                    description: 'Litryn source',
                                    accept: { 'text/plain': ['.litryn'] },
                                },
                            ],
                  });
            const handle = picker ? await picker : null;
            await ports.sourceBarrier();
            if (ports.current.document !== documentId)
                throw Error('Document changed while choosing a destination.');
            const snapshot = await ports.command('export');
            if (!snapshot || snapshot.status || snapshot.snapshot === '0')
                throw Error('Native export snapshot unavailable.');
            let savedBytes = bytes(snapshot.source);
            const filename = project ? snapshot.name + '-project' : snapshot.name;
            if (project) {
                const captured = await ports.captureProject(
                    documentId,
                    snapshot.revision,
                    snapshot.snapshot,
                );
                if (
                    captured.status ||
                    !captured.project ||
                    captured.document !== documentId ||
                    captured.revision !== snapshot.revision ||
                    captured.source !== snapshot.source ||
                    captured.snapshot !== snapshot.snapshot
                )
                    throw Error('Project source/resource checkpoint unavailable.');
                savedBytes = bytes(captured.project);
            }
            if (handle) {
                const writable = await handle.createWritable();
                await writable.write(savedBytes);
                await writable.close();
            } else download(savedBytes, filename);
            await ports.sourceBarrier();
            if (ports.current.document !== documentId)
                throw Error(
                    'Earlier document copy completed; current document checkpoint is unchanged.',
                );
            const marked = await ports.command('mark', {
                snapshot: snapshot.snapshot,
                saved: !!handle,
            });
            if (!marked || marked.status)
                throw Error('Copy completed but its checkpoint could not be acknowledged.');
            if (
                !project &&
                handle?.name &&
                ports.current.document === documentId &&
                ports.current.name === snapshot.name
            )
                await renameDocument(handle.name);
            ports.message(
                handle
                    ? marked.saved
                        ? project
                            ? 'Project file saved.'
                            : 'Source file saved.'
                        : 'Saved earlier revision; newer changes remain unsaved.'
                    : marked.exported
                      ? project
                          ? 'Project download requested: exact source, fonts and resources; no linked file.'
                          : 'Download requested. Exported copy; no linked file.'
                      : 'Earlier revision download requested; newer changes remain unexported.',
            );
            ports.status();
        } catch (error) {
            ports.message(`Save did not complete: ${String(error)}`);
        } finally {
            saving = false;
        }
    }
    let openAttempt = 0;
    let extraction: { bytes: Uint8Array; name: string } | null = null;
    const extract = $('project-extract-source');
    extract.addEventListener('click', () => {
        if (extraction) download(extraction.bytes, extraction.name);
    });
    $<HTMLInputElement>('open-file').addEventListener('change', (event) => {
        void (async () => {
            const input = event.target as HTMLInputElement,
                file = input.files?.[0];
            input.value = '';
            if (!file) return;
            const attempt = ++openAttempt,
                before = ports.current;
            const current = () =>
                attempt === openAttempt &&
                before?.document === ports.current?.document &&
                before?.revision === ports.current?.revision;
            extraction = null;
            extract.hidden = true;
            const project = file.name.endsWith('.litryn-project');
            try {
                const raw = new Uint8Array(await file.arrayBuffer());
                if (!current())
                    throw Error(
                        'Document changed while reading the selected file. Choose Open again.',
                    );
                const base64 = (bytes: Uint8Array) => {
                    let binary = '';
                    for (const byte of bytes) binary += String.fromCharCode(byte);
                    return btoa(binary);
                };
                if (project) {
                    const parsed = await decodeProject(raw);
                    if (!current())
                        throw Error(
                            'Document changed while validating the project. Choose Open again.',
                        );
                    const source = parsed.entries.get('source.litryn')!;
                    const name = file.name.slice(0, -8);
                    extraction = { bytes: source, name };
                    extract.hidden = false;
                    if (!ports.current?.projectProfile)
                        throw Error(
                            ports.current?.projectError ||
                                'Current host has no portable layout profile.',
                        );
                    // An unsupported source language refuses and exact source extraction
                    // remains available; another build's layout or resources are stated.
                    const identities = requireProjectProfile(
                        parsed,
                        bytes(ports.current.projectProfile),
                    );
                    await replaceDocument('open', {
                        bytes: base64(source),
                        name,
                        profile: base64(parsed.entries.get('profile.json')!),
                        libraries: parsed.libraries.map((library) => ({
                            path: library.path,
                            bytes: base64(library.bytes!),
                        })),
                        assets: parsed.assets.map((asset) => ({
                            path: asset.path,
                            bytes: base64(asset.bytes!),
                        })),
                    });
                    if (ports.current?.document !== before?.document) {
                        extraction = null;
                        extract.hidden = true;
                        if (identities.differs.length)
                            ports.message(
                                `Opened: source unchanged. This project's ${identities.differs.join(', ')} identity differs from this build, so pages may compose differently and exact proof reproduction cannot be claimed.`,
                            );
                    }
                } else await replaceDocument('open', { bytes: base64(raw), name: file.name });
            } catch (error) {
                if (attempt === openAttempt && before?.document === ports.current?.document)
                    ports.message('Open refused: ' + String(error));
            }
        })();
    });
    return {
        get saving() {
            return saving;
        },
        set saving(value) {
            saving = value;
        },
        replaceDocument,
        bytes,
        download,
        recovery,
        get renaming() {
            return renaming;
        },
        set renaming(value) {
            renaming = value;
        },
        renameDocument,
        filenameInput,
        save,
    };
}
