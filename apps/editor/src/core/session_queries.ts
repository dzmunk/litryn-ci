// The session's queries: each reads declared data at the acknowledged revision in the one host
// slot, serialized with source commands; none writes source or erases an action's refusal.
import { refusal } from '../messages/say';
import type { Snapshot } from '../protocol';
import { adopt } from './session_adopt';
import { pump, scheduleRender } from './session_queue';
import { type ReadAt, finishQuery, inSlot, stillAt } from './session_slot';
import { type Session, phase, waitQuery, waitTurn } from './session_state';
import { problemText as named } from './problem_names';
import { base64Bytes } from '../edits/base64';

/** Holds the slot for `run`; the slot passes on when it settles. A query made while a request is
 * in flight waits its turn behind it (a source edit, a render or completion, another read): the
 * host serves one request at a time. It takes the slot in the same turn as its last check that
 * the slot is free; a read of a revision (`at`) replaced meanwhile refuses then, unsent. */
async function asking<T>(s: Session, run: () => Promise<T>, at?: ReadAt): Promise<T> {
    while (s.state.querying || s.state.busy) await (s.state.querying ? waitQuery(s) : waitTurn(s));
    stillAt(s, at);
    s.state.querying = true;
    try {
        return await run();
    } finally {
        finishQuery(s);
    }
}

const atRevision = (s: Session, document: string, revision: string) =>
    !!s.state.current &&
    phase(s) === 'idle' &&
    s.state.current.document === document &&
    s.state.current.revision === revision;

/** Holds the session busy for a read that must see idle source; the queue resumes after. */
async function holding<T>(s: Session, run: () => Promise<T>): Promise<T> {
    s.state.busy = true;
    try {
        return await run();
    } finally {
        s.state.busy = false;
        s.deps.status();
        void pump(s);
    }
}

export async function queryRecoveryFiles(s: Session, document: string, revision: string) {
    // Background persistence never interrupts source input or queues an edit: it waits out the
    // read or exchange in flight (an edit's snapshots are adopted while its exchange still holds
    // the session, and no later one need follow), then reads if the source is still that revision.
    // Once the source has moved on the newer acknowledgement asks again (never shown).
    while (s.state.querying || s.state.busy) await (s.state.querying ? waitQuery(s) : waitTurn(s));
    if (!atRevision(s, document, revision))
        throw Error('Recovery files are waiting for current idle source.');
    return holding(s, async () => {
        const result = await s.deps.post('recovery-files', { document, revision });
        const { current } = s.state;
        if (
            current!.document !== document ||
            current!.revision !== revision ||
            result.document !== document ||
            result.revision !== revision ||
            result.status
        )
            throw refusal('editor.changed-meanwhile');
        return result;
    });
}

export async function captureProject(
    s: Session,
    document: string,
    revision: string,
    snapshot: string,
) {
    // Export adoption refreshes selection and configuration queries: wait for that owner, then
    // recheck source identity and admission. command(export)'s finally can start a newer queued
    // source operation before its caller resumes; only this owner may admit capture.
    if (s.state.querying) await waitQuery(s);
    if (!atRevision(s, document, revision) || s.state.current!.snapshot !== snapshot)
        throw refusal('editor.changed-meanwhile');
    return holding(s, async () => {
        s.deps.status();
        const result = await s.deps.post('project-snapshot', { document, revision, snapshot });
        if (s.state.current!.document !== document || s.state.current!.revision !== revision)
            throw refusal('editor.changed-meanwhile');
        return result;
    });
}

export async function queryTypography(
    s: Session,
    request: { style: string } | { target: string[] } | { story: string },
    document: string,
    revision: string,
): Promise<Snapshot> {
    if (!atRevision(s, document, revision)) throw refusal('editor.still-updating');
    const route =
        'style' in request
            ? 'style-settings'
            : 'story' in request
              ? 'story-settings'
              : 'paragraph-settings';
    return asking(
        s,
        async () => {
            const result = await s.deps.post(route, { document, revision, ...request });
            const { current } = s.state;
            if (
                current?.document !== document ||
                current.revision !== revision ||
                s.state.pending.length
            )
                throw refusal('editor.changed-meanwhile');
            return result;
        },
        { document, revision },
    );
}

export async function queryPublishing(s: Session): Promise<Snapshot> {
    if (!s.state.current || phase(s) !== 'idle') throw refusal('editor.still-updating');
    const { document, revision } = s.state.current;
    return asking(
        s,
        async () => {
            const result = await s.deps.post('publishing-state', { document, revision });
            const { current } = s.state;
            if (
                current?.document !== document ||
                current.revision !== revision ||
                s.state.pending.length
            )
                throw refusal('editor.changed-meanwhile');
            return result;
        },
        { document, revision },
    );
}

// Declared data at the acknowledged revision, serialized with source commands.
export const queryExplanation = (
    s: Session,
    target: string[] | null,
    document: string,
    revision: string,
    publication: string,
): Promise<Snapshot> =>
    asking(
        s,
        () =>
            s.deps.post('explain', {
                document,
                revision,
                publication,
                ...(target ? { target } : {}),
            }),
        { document, revision },
    );

/** The document's composition settings, as Properties › Composition shows them. */
export const queryComposition = (s: Session, document: string, revision: string) =>
    inSlot(s, () => s.deps.post('composition-state', { document, revision }), {
        document,
        revision,
    });

/** The typography of the page's text selection, as Properties for text shows it. */
export async function queryParagraph(
    s: Session,
    document: string,
    revision: string,
    target: readonly string[],
) {
    try {
        return await inSlot(
            s,
            () =>
                s.deps.post(
                    'paragraph-settings',
                    // A source selection is mapped by the worker to the page's target it holds.
                    target[0] === 'source'
                        ? { document, revision, source: { from: +target[1]!, to: +target[2]! } }
                        : { document, revision, target },
                ),
            { document, revision },
        );
    } finally {
        // The source caret's moves are read as they happen: a selection that changed meanwhile
        // skipped its format refresh, as during any query (finishQuery).
        if (!s.deps.input.active) void s.deps.input.refreshFormats();
    }
}

/** A named style's composition, as the Edit Style dialog shows it. */
export const queryStyle = (s: Session, document: string, revision: string, style: string) =>
    inSlot(s, () => s.deps.post('style-settings', { document, revision, style }), {
        document,
        revision,
    });

/** The value each field written as an expression gives, by where its value starts. */
export const queryGiven = (
    s: Session,
    document: string,
    revision: string,
    starts: readonly number[],
) =>
    inSlot(s, () => s.deps.post('value-given', { document, revision, starts: [...starts] }), {
        document,
        revision,
    });

export const queryOutline = (s: Session, document: string, revision: string) =>
    asking(s, () => s.deps.post('outline', { document, revision }), { document, revision });

/** The objects written in text, read from the last publication of `revision`. */
export const queryTextObjects = (s: Session, document: string, revision: string) =>
    asking(s, () => s.deps.post('text-objects', { document, revision }), { document, revision });

export async function querySourceAt(
    s: Session,
    target: string[],
    component: boolean,
    document: string,
    revision: string,
): Promise<Snapshot> {
    // A status refresh asks this as the page's selection moves: it waits its turn behind a
    // source edit, a render or another read (Copy, a format query). Its end refreshes the
    // formats of a selection that moved meanwhile (finishQuery).
    return asking(
        s,
        () =>
            s.deps.post('reveal', {
                document,
                revision,
                kind: 'format',
                visual: true,
                component,
                target,
                from: 0,
                to: 0,
                wrapper: 0,
                state: 0,
            }),
        { document, revision },
    );
}

export async function queryCommandSchema(s: Session): Promise<Snapshot> {
    if (!s.state.current || phase(s) !== 'idle') throw refusal('editor.still-updating');
    const { document, revision } = s.state.current;
    return asking(s, () => s.deps.post('command-schema', { document, revision }), {
        document,
        revision,
    });
}

// Library files have no source revision. Their bytes change only here, with a fresh prepare
// following, so dependents recompose and the schema refreshes.
async function libraryQuery<T>(
    s: Session,
    run: (document: string, revision: string) => Promise<T>,
) {
    const { state, deps } = s;
    // A publication, a source command or another query may still be finishing: these wait
    // their turn, however long a render takes, as Undo does. Composition and disconnection
    // refuse.
    while (
        state.current &&
        !state.disconnected &&
        !deps.source.composing &&
        (state.querying || state.busy || state.pending.length)
    )
        await waitTurn(s);
    if (!state.current || phase(s) !== 'idle') throw refusal('editor.still-updating');
    const { document, revision } = state.current;
    return asking(s, () => run(document, revision), { document, revision });
}

export const queryLibraries = (s: Session) =>
    libraryQuery(s, async (document, revision) => {
        const reply = await s.deps.post('library-state', { document, revision });
        return reply.commandSchema ?? '{"uses":[]}';
    });

export const readLibrary = (s: Session, path: string) =>
    libraryQuery(s, async (document, revision) => {
        const reply = await s.deps.post('library-read', { document, revision, path });
        return base64Bytes(reply.resource?.bytes ?? '');
    });

/** The problem a file or a value was refused with, by name. */
export const problemText = async (code: number | null | undefined) =>
    code ? named(code) : undefined;

export const supplyLibrary = (s: Session, path: string, bytes: string, mode?: 'copy') =>
    libraryQuery(s, async (document, revision) => {
        // Saving a generated copy never authorizes replacing a project file. Keep the
        // inventory check and supply in the same session turn, even across a slow read.
        if (mode === 'copy') {
            const state = await s.deps.post('library-state', { document, revision });
            if (state.status || !state.commandSchema) throw refusal('session.file-refused');
            const { assets } = JSON.parse(state.commandSchema) as { assets: { path: string }[] };
            if (assets.some((asset) => asset.path === path)) {
                const held = await s.deps.post('library-read', { document, revision, path });
                if (held.status || held.resource?.bytes !== bytes)
                    throw refusal('session.copy-occupied', { path });
                return;
            }
        }
        const next = await s.deps.post('library-supply', { document, revision, path, bytes });
        if (next.status) {
            const refused = await problemText(next.refusalProblem);
            throw refused
                ? refusal('session.file-refused-because', { problem: refused })
                : refusal('session.file-refused');
        }
        adopt(s, next);
        scheduleRender(s, true);
    });
