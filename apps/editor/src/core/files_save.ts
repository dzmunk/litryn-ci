// Save, Save As and Download (EDITOR_APP "Application and files"): the destination is chosen
// while the person's activation lasts, the exported bytes are those of the session's export
// snapshot after the source barrier, and the copy is marked saved or exported only once it is
// written and the document is still the one copied.
import { Refusal, fault, refusal, say, shown } from '../messages/say';
import { base64Decode } from '../../host/project.mjs';
import type { Snapshot } from '../protocol';
import { bytes, download, renameDocument, type Files } from './files_document';
import { problemText } from './problem_names';

/** A save in progress: the document, its destination and whether it is a project. */
interface Copy {
    readonly documentId: string;
    readonly project: boolean;
    readonly handle: Awaited<ReturnType<NonNullable<Window['showSaveFilePicker']>>> | null;
}

/** The person's destination, asked for at the press; null downloads instead. */
function destination(name: string, downloadOnly: boolean, project: boolean) {
    if (downloadOnly) return null;
    return (
        window.showSaveFilePicker?.({
            suggestedName: project ? name + '-project' : name,
            types: project
                ? [
                      {
                          description: 'Litryn project',
                          accept: { 'application/octet-stream': ['.litryn-project'] },
                      },
                  ]
                : [{ description: 'Litryn source', accept: { 'text/plain': ['.litryn'] } }],
        }) ?? null
    );
}

/** The destination the person chose. Cancelling the choice (the picker's AbortError) is theirs,
 * not the editor's fault: the document is not saved, and nothing goes to the console. */
async function chosen(picker: ReturnType<typeof destination>) {
    try {
        return await picker;
    } catch (error) {
        if (error instanceof DOMException && error.name === 'AbortError')
            throw refusal('files.not-saved');
        throw error;
    }
}

/** The bytes to write: the export snapshot's source, or the project captured with it. */
async function copiedBytes({ deps }: Files, copy: Copy, snapshot: Snapshot) {
    if (!copy.project) return { data: bytes(snapshot.source), warnings: [] };
    const captured = await deps.session.captureProject(
        copy.documentId,
        snapshot.revision,
        snapshot.snapshot,
    );
    if (
        captured.status ||
        !captured.project ||
        captured.document !== copy.documentId ||
        captured.revision !== snapshot.revision ||
        captured.source !== snapshot.source ||
        captured.snapshot !== snapshot.snapshot
    )
        throw refusal('editor.changed-meanwhile');
    // Some megabytes of faces: decoded in the platform's own coder.
    const data = base64Decode(captured.project);
    if (!data) throw Error('The session gave the project in no readable form.');
    return { data, warnings: captured.projectWarnings ?? [] };
}

/** A project's warnings after its saved message: each preview-and-print font it carries (4065). */
async function warned(message: string, warnings: NonNullable<Snapshot['projectWarnings']>) {
    if (!warnings.length) return message;
    const fonts = warnings.map((w) => (w.family ? `${w.family} (${w.path})` : w.path));
    return `${message} ${fonts.join(', ')}: ${await problemText(4065)}.`;
}

async function write(copy: Copy, data: Uint8Array<ArrayBuffer>, name: string) {
    if (!copy.handle) return download(data, copy.project ? name + '-project' : name);
    const writable = await copy.handle.createWritable();
    await writable.write(data);
    await writable.close();
}

/** What was written: a file is not seen, so a confirmation says where it went. */
function savedMessage(copy: Copy, marked: Snapshot) {
    if (copy.handle) return say(marked.saved ? 'files.saved' : 'files.saved-earlier');
    if (!marked.exported) return say('files.downloaded-earlier');
    return say(copy.project ? 'files.downloaded-project' : 'files.downloaded');
}

/** Writes the copy and marks the document's checkpoint saved or exported. */
async function copyDocument(f: Files, copy: Copy) {
    const { session } = f.deps;
    await session.sourceBarrier();
    if (session.current()?.document !== copy.documentId) throw refusal('editor.other-document');
    const snapshot = await session.command('export');
    if (!snapshot || snapshot.status || snapshot.snapshot === '0')
        throw Error('The session gave no copy of the document.');
    const { data, warnings } = await copiedBytes(f, copy, snapshot);
    await write(copy, data, snapshot.name);
    await session.sourceBarrier();
    if (session.current()?.document !== copy.documentId)
        throw refusal('files.written-for-previous');
    const marked = await session.command('mark', {
        snapshot: snapshot.snapshot,
        saved: !!copy.handle,
    });
    if (!marked || marked.status) throw refusal('files.written-unmarked');
    // A source saved under a new file name takes that name.
    const current = session.current();
    if (
        !copy.project &&
        copy.handle?.name &&
        current?.document === copy.documentId &&
        current.name === snapshot.name
    )
        await renameDocument(f, copy.handle.name);
    return { marked, warnings };
}

export async function save(f: Files, downloadOnly = false, project = false) {
    const { deps } = f;
    const current = deps.session.current();
    if (!current || f.saving || deps.session.composing()) {
        deps.message(
            say(!current ? 'editor.no-document' : f.saving ? 'files.saving' : 'editor.composing'),
        );
        return;
    }
    f.saving = true;
    // Acquire browser activation now; snapshot only after the pending source barrier.
    try {
        const picker = destination(current.name, downloadOnly, project);
        const handle = picker ? await chosen(picker) : null;
        const copy: Copy = { documentId: current.document, project, handle };
        const { marked, warnings } = await copyDocument(f, copy);
        deps.message(await warned(savedMessage(copy, marked), warnings), 'confirmation');
        deps.status();
    } catch (error) {
        // A write the browser refused or the session's own failure: the document was not saved,
        // the detail in the console. A cancelled choice of file is a refusal (chosen).
        if (error instanceof Refusal) deps.message(shown(error));
        else {
            fault(error);
            deps.message(say('files.not-saved'));
        }
    } finally {
        f.saving = false;
    }
}
