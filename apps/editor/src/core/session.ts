// The session service: the one owner of the current document, its queue of source intentions,
// the host slot its queries share and the native commands made of presses (EDITOR_APP
// "Ownership and commit boundary"). It holds the writer lease of the tab it runs in.
import type { ChangeSet } from '@codemirror/state';
import { ConnectionLost, fault, say } from '../messages/say';
import type { Problem, ProofRequest, PublishingChange, Snapshot } from '../protocol';
import { type Answers, hostFixed } from '../replies';
import type { RenderSchedule } from './render_schedule';
import { browserStorage } from '../state/preferences';
import { licenseEmbedding, loadLicences } from '../state/embedding_licences';
import { standing } from '../state/standing';
import type { ProblemFix } from './problem_fixes';
import { adopt } from './session_adopt';
import { captureProject, command } from './session_command';
import type { Pages } from './session_completion';
import { type How, givers, running } from './session_given';
import { changePublishing, queryProof, selectStory } from './session_publishing';
import type { Places } from './source_queue';
import * as queries from './session_queries';
import {
    completePages,
    pendingInView,
    pump,
    queueSource,
    scheduleRender,
    settled,
    sourceBarrier,
} from './session_queue';
import { type ReadAt, inSlot, untilFree, untilSlot } from './session_slot';
import {
    type Given,
    type Session,
    type SessionDeps,
    type SessionState,
    createSessionState,
    disconnect,
    stepsWaiting,
} from './session_state';

export type { Given, Intent, SessionDeps, SessionSource } from './session_state';

type Fields = Pick<
    SessionState,
    | 'current'
    | 'host'
    | 'busy'
    | 'disconnected'
    | 'unjoined'
    | 'unanswered'
    | 'pending'
    | 'pendingBytes'
    | 'wantedRender'
    | 'typingRuns'
    | 'sourceMoves'
    | 'inFlightSource'
    | 'querying'
>;

export interface SessionService extends Fields {
    readonly connection: SessionState['connection'];
    readonly renderSchedule: RenderSchedule;
    readonly queryWaiters: (() => void)[];
    readonly barrierWaiters: (() => void)[];
    readonly historyWaiting: number;
    readonly trustWaiting: number;
    readonly changing: number;
    adopt(next: Snapshot, replaceSource?: boolean, acknowledgement?: boolean): void;
    /** `written`: where the call of the object in text the change writes starts, in the text
     * after it (source.ts `edit`). */
    queueSource(
        changes: ChangeSet,
        group?: string,
        typing?: number,
        places?: Places,
        written?: number,
    ): void;
    /** Whether something the person gave that may change the text is not answered yet
     * (core/session_given.ts). */
    readonly giving: boolean;
    /** Whether a change is given, typed or on its way: work in flight without one sets pages. */
    readonly landing: boolean;
    /** Whether a command given in Source, at the selection there, is one of them. */
    readonly givenInSource: boolean;
    /** The pane the command running now was given in, the page (true) or Source, wherever the
     * person has gone since; null without one. */
    readonly turnOnPage: boolean | null;
    /** Notes something given now, for its answer to be told by `answered`. */
    note(): Given;
    /** What was done in Source behind `given` goes on, and what was given after it. */
    answered(given: Given): void;
    /** Runs a command given now, once what was given before it is answered and `turn` starts it;
     * what the person does in Source since waits for it. Null when another document has taken its
     * document's place meanwhile. */
    give<T>(
        run: () => Promise<T>,
        turn: (start: () => Promise<T | null>) => Promise<T | null>,
        how?: How,
    ): Promise<T | null>;
    /** What the person did in Source goes on (`run`) once the last thing given is answered; false
     * when nothing given waits for its answer. */
    behindGiven(run: () => void): boolean;
    scheduleRender(immediate?: boolean): void;
    pump(): Promise<void>;
    /** `given`: what it was given as, where that was noted before. */
    command(kind: string, extra?: Record<string, unknown>, given?: Given): Promise<Snapshot | null>;
    sourceBarrier(): Promise<void>;
    /** Completes the shown publication's pending pages, for what reads every page
     * (PUBLISHING "Pending pages"); refuses when the page cannot show them. */
    completePages(): Promise<void>;
    /** The same for a page a place is shown on, with those its scroll can expose, or for the pages
     * a caret key, a press or a deletion reaches. */
    askPage(page: number | Pages): Promise<void>;
    /** Whether the view holds a page left pending, which is then asked for without waiting for
     * the session to be quiet a while (PUBLISHING "Pending pages"). */
    pendingInView(pending: boolean): void;
    /** Resolves once the session is idle with no publication on its way to the page: awaited on
     * its transitions. Refuses as `sourceBarrier` does. */
    settled(): Promise<void>;
    /** What holds completion back while it is true: it is asked again once quiet. A completion
     * answered while `gesture` is true is installed once it is false. */
    holdCompletion(held: () => boolean, gesture: () => boolean): void;
    /** Resolves once no query holds the host slot. */
    waitSlot(): Promise<void>;
    /** Resolves once no request is in flight: a query, a render or completion, a command. */
    turn(): Promise<void>;
    /** Holds the host slot for `run`, a read another owner makes at the acknowledged revision:
     * a read of the revision `at` refuses, unsent, once an edit it waited behind replaced it. */
    ask<T>(run: () => Promise<T>, at?: ReadAt): Promise<T>;
    /** Takes the writer lease (from another tab with `takeover`) and shows its document. */
    connect(takeover?: boolean): Promise<void>;
    queryPublishing(): Promise<Answers['publishing-state']>;
    /** What the language service answers to `method` at a place in Source, null for nothing. */
    queryLanguage(method: string, at: queries.Place): Promise<unknown>;
    /** What mends each of `problems`, those of `at`, asked once typing rests; refused where another
     * revision is shown by then. */
    queryFixes(problems: readonly Problem[], at: ReadAt): Promise<ProblemFix[][]>;
    queryOutline(document: string, revision: string): Promise<Answers['outline']>;
    queryTextObjects(document: string, revision: string): Promise<Answers['text-objects']>;
    queryComposition(document: string, revision: string): Promise<Answers['composition-state']>;
    queryParagraph(asked: queries.ParagraphAsked): Promise<Answers['paragraph-settings'] | null>;
    queryStyle(
        document: string,
        revision: string,
        style: string,
    ): Promise<Answers['style-settings']>;
    /** The value each field whose value starts at a byte of `starts` gives, as a fixed value
     * writes it (`given`, null for none). */
    queryGiven(
        document: string,
        revision: string,
        starts: readonly number[],
    ): Promise<Answers['value-given']>;
    querySourceAt(
        target: string[],
        component: boolean,
        document: string,
        revision: string,
    ): Promise<Answers['reveal']>;
    queryExplanation(
        target: string[] | null,
        document: string,
        revision: string,
        publication: string,
    ): Promise<Answers['explain']>;
    queryLibraries(): Promise<string>;
    readLibrary(path: string): Promise<Uint8Array>;
    supplyLibrary(path: string, bytes: string, mode?: 'copy'): Promise<void>;
    /** Licenses embedding each restricted font file by its SHA-256 (state/embedding_licences),
     * the whole list, kept on this computer and given to the engine. */
    licenseEmbedding(digests: readonly string[]): Promise<void>;
    queryTypography(
        request: { style: string } | { target: string[] } | { story: string },
        document: string,
        revision: string,
    ): Promise<Answers['style-settings' | 'story-settings' | 'paragraph-settings']>;
    queryProof(
        request: ProofRequest,
        document: string,
        revision: string,
        publication: string,
    ): Promise<Answers['preflight' | 'proof-export']>;
    /** As in core/session_command.ts. */
    captureProject(
        packing: () => void,
    ): Promise<{ snapshot: Snapshot; project: Answers['project-snapshot'] } | null>;
    queryRecoveryFiles(document: string, revision: string): Promise<Answers['recovery-files']>;
    selectStory(story: string | null, document: string, revision: string): Promise<void>;
    changePublishing(
        intention: PublishingChange,
        document: string,
        revision: string,
    ): Promise<Snapshot>;
}

async function connect(s: Session, takeover: boolean) {
    const { state, deps } = s;
    try {
        const leased = await deps.post('lease', { takeover });
        // Each lease's own: a reconnection or another tab's lease may find another host.
        state.host = hostFixed(leased);
        state.current = leased;
        await licenseEmbedding(s, loadLicences(browserStorage()));
        state.disconnected = false;
        state.unjoined = null;
        state.unanswered = null;
        deps.source.create(state.current.projection);
        deps.input.watchInput();
        // Every document opens on its canvas; a reconnection never replaces the person's view.
        if (state.initialView) deps.showSource(false, false);
        state.connection = 'connected';
        deps.message('');
        adopt(s, state.current);
        if (!state.initialView) deps.source.focus();
        state.initialView = false;
    } catch (error) {
        state.connection = 'unavailable';
        // The host refuses a second writer in words of its own, and the browser app an engine
        // its files could not start (apps/editor/browser/start.mjs); any other failure is the
        // connection's.
        const cause = error instanceof ConnectionLost ? error.cause : error;
        const refused = cause instanceof Error && cause.name === 'EngineRefused';
        fault(refused ? cause : error);
        const elsewhere = /another tab/.test(`${error}`);
        disconnect(
            s,
            say(
                refused
                    ? 'session.engine-refused'
                    : elsewhere
                      ? 'session.open-elsewhere'
                      : 'session.unreachable',
            ),
            false,
        );
    }
}

/** The tab's lifetime: leaving with unsaved work asks first, a page restored from the history
 * cache has lost its lease, and a closing page releases it. */
function watchLifetime(s: Session) {
    const { state, deps } = s;
    window.addEventListener('beforeunload', (event) => {
        const { current } = state;
        if (
            state.pending.length ||
            state.given.length ||
            deps.source.composing ||
            deps.input.holding ||
            (current && standing(current) === 'changed')
        )
            event.preventDefault();
    });
    // The engine can now have what it could not (a hyphenation pack, back online): the current
    // revision renders again (apps/editor/browser/start.mjs).
    window.addEventListener('litryn-republish', () => scheduleRender(s, true));
    window.addEventListener('pageshow', (event) => {
        if (event.persisted) disconnect(s, say('session.lost-text-kept'));
    });
    window.addEventListener('pagehide', () => {
        deps.publication.retire();
        deps.source.dispose();
        navigator.sendBeacon(
            'release',
            new Blob([JSON.stringify({ writer: deps.writer, page: deps.page })], {
                type: 'application/json',
            }),
        );
    });
}

/** The fields other owners read and write, as accessors over the state. */
function fields(state: SessionState): Fields {
    const names = [
        'current',
        'host',
        'busy',
        'disconnected',
        'unjoined',
        'unanswered',
        'pending',
        'pendingBytes',
        'wantedRender',
        'typingRuns',
        'sourceMoves',
        'inFlightSource',
        'querying',
    ] as const;
    return Object.defineProperties(
        {},
        Object.fromEntries(
            names.map((name) => [
                name,
                {
                    get: () => state[name],
                    set: (value: never) => (state[name] = value),
                    enumerable: true,
                },
            ]),
        ),
    ) as Fields;
}

export function createSessionService(deps: SessionDeps): SessionService {
    const s = createSessionState(deps, (session) => void pump(session));
    const { state } = s;
    watchLifetime(s);
    return Object.defineProperties(fields(state), {
        connection: { get: () => state.connection, enumerable: true },
        historyWaiting: { get: () => stepsWaiting(state), enumerable: true },
        giving: { get: () => state.given.length > 0, enumerable: true },
        landing: {
            get: () => state.given.length + state.pending.length + state.changing > 0,
            enumerable: true,
        },
        givenInSource: {
            get: () => state.given.some(({ page, answered }) => page === false && !answered),
            enumerable: true,
        },
        turnOnPage: { get: () => running(s)?.page ?? null, enumerable: true },
        trustWaiting: { get: () => state.trustWaiting, enumerable: true },
        changing: { get: () => state.changing, enumerable: true },
        renderSchedule: { value: state.renderSchedule, enumerable: true },
        queryWaiters: { value: state.queryWaiters, enumerable: true },
        barrierWaiters: { value: state.barrierWaiters, enumerable: true },
        holdCompletion: {
            value: (held: () => boolean, gesture: () => boolean) =>
                void Object.assign(state.completion, { held, gesture }),
        },
        ...methods(s),
    }) as SessionService;
}

/** The shown publication's pages still pending, completed (PUBLISHING "Pending pages"). */
const pendingPages = (s: Session): PropertyDescriptorMap => ({
    completePages: { value: () => completePages(s), enumerable: true },
    askPage: { value: (page: number | Pages) => completePages(s, page), enumerable: true },
    pendingInView: { value: (pending: boolean) => pendingInView(s, pending), enumerable: true },
});

function methods(s: Session): PropertyDescriptorMap {
    const value = (run: unknown) => ({ value: run, enumerable: true });
    return {
        adopt: value((next: Snapshot, replace?: boolean, ack?: boolean) =>
            adopt(s, next, replace, ack),
        ),
        queueSource: value((...queued: Parameters<SessionService['queueSource']>) =>
            queueSource(s, ...queued),
        ),
        ...Object.getOwnPropertyDescriptors(givers(s)),
        scheduleRender: value((immediate?: boolean) => scheduleRender(s, immediate)),
        pump: value(() => pump(s)),
        command: value((...given: Parameters<SessionService['command']>) => command(s, ...given)),
        sourceBarrier: value(() => sourceBarrier(s)),
        ...pendingPages(s),
        settled: value(() => settled(s)),
        waitSlot: value(() => untilSlot(s)),
        turn: value(() => untilFree(s)),
        ask: value(<T>(run: () => Promise<T>, at?: ReadAt) => inSlot(s, run, at)),
        connect: value((takeover = false) => connect(s, takeover)),
        queryPublishing: value(() => queries.queryPublishing(s)),
        queryLanguage: value((m: string, at: queries.Place) => queries.queryLanguage(s, m, at)),
        queryFixes: value((p: readonly Problem[], at: ReadAt) => queries.queryFixes(s, p, at)),
        queryOutline: value((d: string, r: string) => queries.queryOutline(s, d, r)),
        queryTextObjects: value((d: string, r: string) => queries.queryTextObjects(s, d, r)),
        queryComposition: value((d: string, r: string) => queries.queryComposition(s, d, r)),
        queryParagraph: value((asked: queries.ParagraphAsked) => queries.queryParagraph(s, asked)),
        queryStyle: value((d: string, r: string, n: string) => queries.queryStyle(s, d, r, n)),
        queryGiven: value((d: string, r: string, starts: readonly number[]) =>
            queries.queryGiven(s, d, r, starts),
        ),
        querySourceAt: value((t: string[], c: boolean, d: string, r: string) =>
            queries.querySourceAt(s, t, c, d, r),
        ),
        queryExplanation: value((t: string[] | null, d: string, r: string, p: string) =>
            queries.queryExplanation(s, t, d, r, p),
        ),
        queryLibraries: value(() => queries.queryLibraries(s)),
        licenseEmbedding: value((digests: readonly string[]) => licenseEmbedding(s, digests)),
        readLibrary: value((path: string) => queries.readLibrary(s, path)),
        supplyLibrary: value(queries.supplyLibrary.bind(null, s)),
        queryTypography: value((request: never, d: string, r: string) =>
            queries.queryTypography(s, request, d, r),
        ),
        queryProof: value((request: ProofRequest, d: string, r: string, p: string) =>
            queryProof(s, request, d, r, p),
        ),
        captureProject: value((packing: () => void) => captureProject(s, packing)),
        queryRecoveryFiles: value((d: string, r: string) => queries.queryRecoveryFiles(s, d, r)),
        selectStory: value((story: string | null, d: string, r: string) =>
            selectStory(s, story, d, r),
        ),
        changePublishing: value((i: PublishingChange, d: string, r: string) =>
            changePublishing(s, i, d, r),
        ),
    };
}
