// Save, Save As and Download (EDITOR_APP "Application and files"): the destination is chosen
// while the person's activation lasts, the exported bytes are those of the session's export
// snapshot after the source barrier, and the copy is marked saved or exported only once it is
// written and the document is still the one copied. When the session is lost or does not answer,
// the bytes are those of the text this page shows (core/kept_source.ts), and what they lack is
// named.
import { Refusal, fault, refusal, say, shown } from '../messages/say';
import { base64Decode } from '../edits/base64';
import type { Snapshot } from '../protocol';
import type { Answers } from '../replies';
import { bytes, download, renameDocument, type Files } from './files_document';
import { keptSource } from './kept_source';
import { problemText } from './problem_names';

/** How long, in milliseconds, Save waits for the session before it writes what the page holds. */
const PATIENCE = 10000;
/** As much for a project, which packs the document's faces and files. */
const PROJECT_PATIENCE = 120000;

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
async function copiedBytes(f: Files, copy: Copy, snapshot: Snapshot) {
    const { deps } = f;
    if (!copy.project) return { data: bytes(snapshot.source), warnings: [] };
    const capture = () =>
        deps.session.captureProject(copy.documentId, snapshot.revision, snapshot.snapshot);
    const captured = await answered(f, capture, PROJECT_PATIENCE);
    if (!captured) throw refusal('files.project-needs-engine');
    // A revision is one source: the answer for the checkpoint asked of it holds that source.
    if (
        !captured.project ||
        captured.document !== copy.documentId ||
        captured.revision !== snapshot.revision ||
        captured.snapshot !== snapshot.snapshot
    )
        throw refusal('editor.changed-meanwhile');
    // Some megabytes of faces: decoded in the platform's own coder.
    const data = base64Decode(captured.project);
    if (!data) throw Error('The session gave the project in no readable form.');
    return { data, warnings: captured.projectWarnings };
}

/** A project's warnings after its saved message: each preview-and-print font it carries (4065). */
async function warned(message: string, warnings: Answers['project-snapshot']['projectWarnings']) {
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

/** What `answer` gives; null when the session is lost, or has not answered within `patience`. */
async function answered<T>(
    { deps: { session } }: Files,
    answer: () => Promise<T>,
    patience: number,
) {
    let timer: ReturnType<typeof setTimeout> | undefined;
    const late = new Promise<null>((resolve) => {
        timer = setTimeout(() => resolve(null), patience);
    });
    // A session lost while it is asked refuses: what it was asked for is not to be had.
    const given = answer().catch((error: unknown) => {
        if (session.lost()) return null;
        throw error;
    });
    // One too late to be used may still fail.
    given.catch(() => {});
    return Promise.race([given, late]).finally(() => clearTimeout(timer));
}

/** How often Save looks again whether what was typed and given has been sent. */
const LOOK = 25;

/** Resolves once nothing typed on the page waits to be sent, nor anything given with the source
 * typed behind it, or after `patience`. */
async function typedSent({ deps: { continuation, session } }: Files, patience: number) {
    const until = performance.now() + patience;
    const typing = () => session.giving() || (continuation.active && continuation.pending > 0);
    while (typing() && !session.lost()) {
        if (performance.now() > until) return;
        await new Promise((resolve) => setTimeout(resolve, LOOK));
    }
}

/** The session's export snapshot after everything typed and queued is in it; null when it can give
 * none. Save never waits for that in the command: it waits here, as long as the session answers. */
const exported = (f: Files, copy: Copy) =>
    answered(
        f,
        async () => {
            const { session } = f.deps;
            await typedSent(f, PATIENCE);
            await session.sourceBarrier();
            if (session.current()?.document !== copy.documentId)
                throw refusal('editor.other-document');
            const snapshot = await session.command('export');
            return snapshot && !snapshot.status && snapshot.snapshot !== '0' ? snapshot : null;
        },
        PATIENCE,
    );

/** What was done and is not in the bytes this page holds, or may not be, each in words. */
function lacking({ deps: { session, continuation } }: Files) {
    const { text: waiting, keys } = continuation.unsent,
        sent = session.unanswered(),
        text = (sent?.text ?? '') + waiting;
    // An engine that may still answer keeps it in Problems until it lands.
    if (!session.lost()) continuation.leftOut({ text, keys }, session.current()!.document);
    return [
        ...(text ? [say('files.lacks-typed', { text })] : []),
        ...(keys ? [say('files.lacks-keys')] : []),
        ...(sent && !sent.text
            ? [say(session.unjoined() ? 'files.lacks-command' : 'files.may-lack-command')]
            : []),
    ];
}

/** Writes the text this page shows, with every edit the session has not acknowledged: what Save
 * does when the session cannot answer. The document is not marked saved. */
async function copyHeld(f: Files, copy: Copy) {
    const { session, draft, ahead } = f.deps;
    if (copy.project) throw refusal('files.project-needs-engine');
    const current = session.current()!;
    if (current.document !== copy.documentId) throw refusal('editor.other-document');
    const edits = session.pending().map(({ set }) => set),
        waits = ahead();
    const { data, exact } = keptSource({
        current: session.unjoined() ?? current,
        edits: waits ? [...edits, waits] : edits,
        text: draft(),
    });
    const said = [
        say(copy.handle ? 'files.saved-by-page' : 'files.downloaded-by-page'),
        ...lacking(f),
        ...(exact ? [] : [say('files.may-differ')]),
    ];
    await write(copy, data, current.name);
    return said.join(' ');
}

/** Writes the copy and marks the document's checkpoint saved or exported; what to say of it. */
async function copyDocument(f: Files, copy: Copy) {
    const { session } = f.deps;
    const snapshot = await exported(f, copy);
    if (!snapshot) return copyHeld(f, copy);
    const { data, warnings } = await copiedBytes(f, copy, snapshot);
    await write(copy, data, snapshot.name);
    const mark = async () => {
        await session.sourceBarrier();
        if (session.current()?.document !== copy.documentId)
            throw refusal('files.written-for-previous');
        return session.command('mark', { snapshot: snapshot.snapshot, saved: !!copy.handle });
    };
    const marked = await answered(f, mark, PATIENCE);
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
    return warned(savedMessage(copy, marked), warnings);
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
        const said = await copyDocument(f, copy);
        deps.message(said, 'confirmation');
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
