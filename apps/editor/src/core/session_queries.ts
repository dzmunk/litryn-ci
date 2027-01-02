// The session's queries: each reads declared data at the acknowledged revision in the one host
// slot, serialized with source commands; none writes source or erases an action's refusal.
import { refusal } from '../messages/say';
import type { PlacedProblem, Problem } from '../protocol';
import type { Answers } from '../replies';
import type { CaretPlace } from '../state/slices';
import { wholeGraph } from './graph_tables';
import { asPlaces, detailsIn } from './problem_details';
import { asDiagnostics, fixesIn } from './problem_fixes';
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
    s.deps.status();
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
        const result = await s.deps.ask('recovery-files', { document, revision });
        const { current } = s.state;
        if (
            current!.document !== document ||
            current!.revision !== revision ||
            result.document !== document ||
            result.revision !== revision
        )
            throw refusal('editor.changed-meanwhile');
        return result;
    });
}

/** What a story's settings are read under: its document, revision and name. */
const storyKey = (document: string, revision: string, story: string) =>
    JSON.stringify([document, revision, story]);

/** Holds `answer` as the settings of the story `key` names until another is read; one never
 * asked or failed is let go. */
function storyRead(s: Session, key: string, answer: Promise<Answers['story-settings'] | null>) {
    const read = { key, answer: answer.catch(() => null) };
    s.state.storyRead = read;
    void read.answer.then((told) => {
        if (!told && s.state.storyRead === read) s.state.storyRead = null;
    });
}

export async function queryTypography(
    s: Session,
    request: { style: string } | { target: string[] } | { story: string },
    document: string,
    revision: string,
) {
    if (!atRevision(s, document, revision)) throw refusal('editor.still-updating');
    const route: 'style-settings' | 'story-settings' | 'paragraph-settings' =
        'style' in request
            ? 'style-settings'
            : 'story' in request
              ? 'story-settings'
              : 'paragraph-settings';
    const moved = () => {
        const { current } = s.state;
        return (
            current?.document !== document ||
            current.revision !== revision ||
            s.state.pending.length > 0
        );
    };
    // A story's settings read at this revision, besides a paragraph's or alone, are taken.
    const key = 'story' in request ? storyKey(document, revision, request.story) : '';
    const told = key && s.state.storyRead?.key === key ? await s.state.storyRead.answer : null;
    if (told) {
        if (moved()) throw refusal('editor.changed-meanwhile');
        return told;
    }
    const reading = asking(
        s,
        async () => {
            const result = await s.deps.ask(route, { document, revision, ...request });
            if (moved()) throw refusal('editor.changed-meanwhile');
            return result;
        },
        { document, revision },
    );
    if (key) storyRead(s, key, reading);
    return reading;
}

export async function queryPublishing(s: Session) {
    if (!s.state.current || phase(s) !== 'idle') throw refusal('editor.still-updating');
    const { document, revision } = s.state.current;
    return asking(
        s,
        async () => {
            const held = s.state.graph;
            const result = await s.deps.ask('publishing-state', {
                document,
                revision,
                ...(held ? { held: held.read } : {}),
            });
            const { current } = s.state;
            const graph = wholeGraph(result, held?.tables);
            if (graph && result.read) s.state.graph = { read: result.read, tables: graph };
            if (
                current?.document !== document ||
                current.revision !== revision ||
                s.state.pending.length
            )
                throw refusal('editor.changed-meanwhile');
            return { ...result, publishing: graph };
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
) =>
    asking(
        s,
        () =>
            s.deps.ask('explain', {
                document,
                revision,
                publication,
                ...(target ? { target } : {}),
            }),
        { document, revision },
    );

/** The document's composition settings, as Properties › Composition shows them. */
export const queryComposition = (s: Session, document: string, revision: string) =>
    inSlot(s, () => s.deps.ask('composition-state', { document, revision }), {
        document,
        revision,
    });

/** A text selection as its typography is asked for: at the page's caret with what is chosen there
 * for the text typed next; with the story whose settings it reads besides, unless they are read at
 * its revision already, and whether the selection still stands when its turn comes. */
export interface ParagraphAsked {
    readonly document: string;
    readonly revision: string;
    readonly target: readonly string[];
    readonly caret: CaretPlace | null;
    readonly story?: string;
    readonly fresh?: () => boolean;
}

/** The typography of the page's text selection, as Properties for text shows it, with the
 * settings of the story `asked` names, which the Story composer's reading takes. A selection
 * that moved on while its question waited its turn is never asked about: null then. */
export function queryParagraph(
    s: Session,
    { document, revision, target, caret, story, fresh }: ParagraphAsked,
) {
    const key = story === undefined ? '' : storyKey(document, revision, story);
    const besides = key !== '' && s.state.storyRead?.key !== key;
    const reading = inSlot(
        s,
        async () =>
            fresh?.() === false
                ? null
                : s.deps.ask('paragraph-settings', {
                      document,
                      revision,
                      // A source selection is mapped by the worker to the page's target it holds.
                      ...(target[0] === 'source'
                          ? { source: { from: +target[1]!, to: +target[2]! } }
                          : {
                                target,
                                ...(caret?.chosen.length ? { formats: caret.chosen } : {}),
                            }),
                      ...(besides ? { story } : {}),
                  }),
        { document, revision },
    ).finally(() => {
        // The source caret's moves are read as they happen: a selection that changed meanwhile
        // skipped its format refresh, as during any query (finishQuery).
        if (!s.deps.input.active) void s.deps.input.refreshFormats();
    });
    if (besides)
        storyRead(
            s,
            key,
            reading.then((read) => (read?.story ? { document, revision, ...read.story } : null)),
        );
    return reading;
}

/** A named style's composition, as the Edit Style dialog shows it. */
export const queryStyle = (s: Session, document: string, revision: string, style: string) =>
    inSlot(s, () => s.deps.ask('style-settings', { document, revision, style }), {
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
    inSlot(s, () => s.deps.ask('value-given', { document, revision, starts: [...starts] }), {
        document,
        revision,
    });

export const queryOutline = (s: Session, document: string, revision: string) =>
    asking(s, () => s.deps.ask('outline', { document, revision }), { document, revision });

/** The objects written in text, read from the last publication of `revision`. */
export const queryTextObjects = (s: Session, document: string, revision: string) =>
    asking(s, () => s.deps.ask('text-objects', { document, revision }), { document, revision });

export async function querySourceAt(
    s: Session,
    target: string[],
    component: boolean,
    document: string,
    revision: string,
) {
    // A status refresh asks this as the page's selection moves: it waits its turn behind a
    // source edit, a render or another read (Copy, a format query). Its end refreshes the
    // formats of a selection that moved meanwhile (finishQuery).
    return asking(
        s,
        () =>
            s.deps.ask('reveal', {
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

/** Makes a read once all that was given before it is answered: a publication, a source command or
 * another query may still be finishing, and it waits its turn however long that takes, as Undo
 * does. Composition and disconnection refuse. */
async function onceAnswered<T>(
    s: Session,
    run: (document: string, revision: string) => Promise<T>,
) {
    const { state, deps } = s;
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

/** A place in Source, given in the turn that sends the question about it, when the source shown is
 * the source asked of; null sends none. */
export type Place = () => number | null;

/** What the language service answers to `method` at a place (EDITOR_APP "Source completion"), null
 * for nothing. */
export const queryLanguage = (s: Session, method: string, at: Place) =>
    onceAnswered(s, async (document, revision): Promise<unknown> => {
        const character = at();
        if (character === null) return null;
        const params = { position: { line: 0, character } },
            { answered } = await s.deps.ask('language', { document, revision, method, params });
        return answered && JSON.parse(answered);
    });

/** Problems asked about, those of the revision `at`. */
export type Asked<P = Problem> = [problems: readonly P[], at: ReadAt];

/** What is answered to `method` about the problems of `at`: asked once typing rests, and never about
 * a revision that is shown no more. */
async function aboutProblems(
    s: Session,
    { document, revision }: ReadAt,
    method: string,
    params: object,
): Promise<unknown> {
    await s.deps.input.rested();
    const { answered } = await asking(
        s,
        () => s.deps.ask('language', { document, revision, method, params }),
        { document, revision },
    );
    return answered && JSON.parse(answered);
}

/** What mends each of `problems`. */
export const queryFixes = async (s: Session, ...[problems, at]: Asked<PlacedProblem>) =>
    fixesIn(
        await aboutProblems(s, at, 'textDocument/codeAction', asDiagnostics(problems)),
        problems,
    );

/** What else there is to say of each of `problems`. */
export const queryProblems = async (s: Session, ...[problems, at]: Asked) =>
    detailsIn(await aboutProblems(s, at, 'litryn/problems', asPlaces(problems)));

// Library files have no source revision. Their bytes change only here, with a fresh prepare
// following, so dependents recompose and the schema refreshes.
export const queryLibraries = (s: Session, drawn = false) =>
    onceAnswered(s, async (document, revision) => {
        const reply = await s.deps.ask('library-state', { document, revision, drawn });
        return reply.dependencies;
    });

export const readLibrary = (s: Session, path: string) =>
    onceAnswered(s, async (document, revision) => {
        const reply = await s.deps.ask('library-read', { document, revision, path });
        return base64Bytes(reply.resource.bytes);
    });

/** The problem a file or a value was refused with, by name. */
export const problemText = async (code: number | null | undefined) =>
    code ? named(code) : undefined;

export const supplyLibrary = (s: Session, path: string, bytes: string, mode?: 'copy') =>
    onceAnswered(s, async (document, revision) => {
        // Saving a generated copy never authorizes replacing a project file. Keep the
        // inventory check and supply in the same session turn, even across a slow read.
        if (mode === 'copy') {
            const state = await s.deps.ask('library-state', { document, revision });
            if (!state.dependencies) throw refusal('session.file-refused');
            const { assets } = JSON.parse(state.dependencies) as { assets: { path: string }[] };
            if (assets.some((asset) => asset.path === path)) {
                const held = await s.deps.ask('library-read', { document, revision, path });
                if (held.resource.bytes !== bytes) throw refusal('session.copy-occupied', { path });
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
