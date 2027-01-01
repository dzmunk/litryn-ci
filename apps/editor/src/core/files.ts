// The files service: opening a file or a bundled document in place of the current one, saving
// and exporting, renaming, and the recovery bundle (EDITOR_APP "Application and files"). Open
// is one transaction: a refusal of the source or of one of its files leaves the current
// document as it was.
import { say } from '../messages/say';
import type { Snapshot } from '../protocol';
import {
    bytes,
    download,
    renameDocument,
    replaceDocument,
    type Files,
    type FilesDeps,
} from './files_document';
import { listenOpenFile } from './files_open';
import { save } from './files_save';

export type { FilesDeps };

export interface FilesService {
    /** A save is choosing its destination or writing. */
    readonly saving: boolean;
    /** Opens a file or a bundled document; returns the refusal, or null when it replaced the
     * current document or nothing was sent. */
    replaceDocument(route: string, extra?: Record<string, unknown>): Promise<Snapshot | null>;
    bytes(value: string): Uint8Array<ArrayBuffer>;
    download(bytes: Uint8Array, name: string): void;
    /** Downloads the exact acknowledged source with what is not yet committed, apart. */
    recovery(): void;
    renameDocument(value: string): Promise<void>;
    save(downloadOnly?: boolean, project?: boolean): Promise<void>;
}

function recovery({ deps }: Files) {
    const current = deps.session.current();
    if (!current) return;
    const details = {
        document: current.document,
        revision: current.revision,
        acknowledgedSource: { name: current.name, encoding: 'base64', bytes: current.source },
        committed: false,
        projectedSourceDraft: deps.draft(),
        pendingSource: deps.session.pending().map((p) => p.changes),
        unsentVisualText: deps.continuation.recovery,
        unsentVisualIntentions: deps.continuation.recoveryActions,
    };
    download(
        new TextEncoder().encode(JSON.stringify(details, null, 2)),
        `${current.name}.recovery.json`,
    );
    deps.message(say('files.bundle-downloaded'), 'confirmation');
}

/** The name field renames on a change or Enter; Escape restores the document's name. */
function listenName(f: Files) {
    const field = f.deps.hosts.name;
    field.addEventListener('change', () => void renameDocument(f, field.value));
    field.addEventListener('keydown', (event) => {
        if (event.isComposing) return;
        if (event.key === 'Escape') {
            event.preventDefault();
            field.value = f.deps.session.current()?.name || '';
            field.blur();
        }
        if (event.key === 'Enter') {
            event.preventDefault();
            void renameDocument(f, field.value);
            field.blur();
        }
    });
}

export function createFilesService(deps: FilesDeps): FilesService {
    const f: Files = { deps, saving: false, renaming: false };
    listenName(f);
    listenOpenFile(f);
    // Whatever the document's standing, a file begun is not left half made.
    window.addEventListener('beforeunload', (event) => {
        if (f.saving) event.preventDefault();
    });
    return {
        get saving() {
            return f.saving;
        },
        replaceDocument: (route, extra) => replaceDocument(f, route, extra),
        bytes,
        download,
        recovery: () => recovery(f),
        renameDocument: (value) => renameDocument(f, value),
        save: (downloadOnly, project) => save(f, downloadOnly, project),
    };
}
