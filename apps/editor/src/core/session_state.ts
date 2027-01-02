// The session service's state, its dependencies and the turn-taking its steps share
// (core/session.ts).
import type { ChangeSet, Text } from '@codemirror/state';
import type { Problem, PublishingState, Snapshot, SourceChange } from '../protocol';
import type { Answers, HostFixed } from '../replies';
import type { Exchange, Transport } from '../transport';
import type { Events } from '../state/events';
import type { SourceFormat } from '../state/workspace_state';
import type { PublicationService } from './publication';
import type { SourceAtoms } from './source_atoms';
import { RenderSchedule } from './render_schedule';
import { type SessionPhase, sessionPhase } from './session_phase';
import type { Places } from './source_queue';
import type { StageTiming } from './stage_timing';
import type { MessageKind } from '../messages/say';
import { revealShell } from './shell_reveal';

/** A source intention, queued until the worker acknowledges it. */
export type Intent = {
    queuedAt: number;
    changes: SourceChange[];
    set: ChangeSet;
    bytes: number;
    group: string;
    // The typing run of typed text, else 0 (EDITOR_APP "Typing and Undo").
    typing: number;
    places?: Places;
    /** Where the call of the object in text it writes starts, in the text after it: its
     * acknowledgement names that object (`object-written`). */
    written?: number;
};

/** The source projection as the session drives it: the worker's changes, never the person's. */
export interface SessionSource {
    /** The projection exists (from the first connection). */
    readonly ready: boolean;
    /** A source composition is in progress. */
    readonly composing: boolean;
    /** Creates the projection showing the connected document's text. */
    create(text: Text): void;
    doc(): Text;
    changes(set: ChangeSet): { items: SourceChange[]; bytes: number };
    /** Applies an acknowledged change in place. */
    applyRemote(changes: ChangeSet): void;
    /** Shows another document's text in a fresh projection. */
    reset(text: Text): void;
    /** Replaces the whole text, keeping the selection within it. */
    replace(text: string): void;
    select(from: number, to: number): void;
    /** The main selection's range. */
    selection(): { from: number; to: number };
    showProblems(problems: readonly Problem[]): void;
    /** Draws the acknowledged source's atoms, the text now being that source's projection. */
    showAtoms(atoms: SourceAtoms): void;
    /** Scrolls the source to `from`. */
    reveal(from: number): void;
    /** Gives Source the keyboard; where the person goes there (`person`), its caret is the subject. */
    focus(person?: boolean): void;
    /** Ends a source composition as the page goes away. */
    dispose(): void;
    /** Shows the caret's place in the status bar. */
    position(): void;
}

/** What the service asks of the publication, the page input, the wire and the views. */
export interface SessionDeps {
    readonly source: SessionSource;
    readonly publication: Pick<
        PublicationService,
        | 'frame'
        | 'installation'
        | 'installed'
        | 'installedUrl'
        | 'installationUrl'
        | 'base'
        | 'prepareFrame'
        | 'carry'
        | 'retire'
        | 'upToDate'
        | 'pendingPages'
        | 'pendingNear'
        | 'selecting'
        | 'looks'
        | 'lists'
    >;
    /** Typing on the page that waits for its caret (VisualContinuation). */
    readonly input: {
        readonly active: boolean;
        /** Typed input or its recovery actions are still held. */
        readonly holding: boolean;
        /** The page, not the source pane, holds the keyboard. */
        readonly onPage: boolean;
        interrupt(reason: string): void;
        watchInput(): void;
        refreshFormats(): Promise<void>;
        /** Resolves once typing rests, at once where nobody types. */
        rested(): Promise<void>;
        /** The caret's paragraph was set: its settings are read at once. */
        paragraphSet(): void;
        /** What made `revision` leaves the caret to the text typed there after it: what is chosen
         * there `stays`, behind the formats it `kept` for it. */
        formatsOver(revision: string, stays: boolean, kept: boolean): void;
    };
    readonly writer: string;
    readonly page: string;
    readonly stageTiming: StageTiming;
    readonly events: Events;
    post(route: string, body: Record<string, unknown>): Promise<Snapshot>;
    /** A query: its answer holds its own fields alone (transport.ts `ask`). */
    ask: Transport['ask'];
    /** A command whose exchange carries the render of the revision it makes. */
    exchange(body: Record<string, unknown>): Promise<Exchange>;
    checkpoint(snapshot: Snapshot): void;
    /** How the editor writes the declarations it generates. */
    declarations(): SourceFormat;
    showSource(open: boolean, focus?: boolean | 'source'): void;
    /** Shows a message (messages/say.ts): a refusal unless `kind` says otherwise. */
    message(text: string, kind?: MessageKind): void;
    status(): void;
}

/** What the person gave that may change the text and is not answered yet (core/session_given.ts). */
export interface Given {
    /** The `sourceMoves` made when it was given. */
    moves: number;
    /** An Undo or a Redo: no render starts while it is the next. */
    readonly step: boolean;
    /** The pane a command was given in, the page (true) or Source: it acts at the selection there,
     * which stands until it is answered. Null for any other. */
    readonly page: boolean | null;
    /** What the person did in Source since, up to the next one given, which goes on then. */
    readonly held: (() => void)[];
    /** Its turn has come. */
    running: boolean;
    answered: boolean;
}

export interface SessionState {
    current: Snapshot | null;
    /** What the reply of the lease held holds that no other does: the release's policies and the
     * project profile, or why there is none (EDITOR_APP "Replies"). */
    host: HostFixed | null;
    busy: boolean;
    disconnected: boolean;
    pending: Intent[];
    /** The snapshot the source shown was last joined to, once a later one could not be. */
    unjoined: Snapshot | null;
    /** The change sent and not answered, and the text it typed: whether it is made is not known, or
     * it is and the source shown could not take it (`unjoined`). Once its answer is lost, typed text
     * is the page's input to keep (VisualContinuation). */
    unanswered: { readonly text: string } | null;
    pendingBytes: number;
    wantedRender: boolean;
    readonly renderSchedule: RenderSchedule;
    /** The typing runs begun so far, the page's first and Source's among them: text typed in a pane
     * names that pane's run, and a move of its caret, its selection or its focus begins the next
     * one (EDITOR_APP "Typing and Undo"). */
    typingRuns: number;
    /** Counts the moves of Source's caret or selection the person makes. */
    sourceMoves: number;
    inFlightSource: Intent | null;
    readonly queryWaiters: (() => void)[];
    querying: boolean;
    /** The settings of the story last read at a revision, asked alone or besides a paragraph's
     * (`core/session_queries.ts`): the Story composer's reading takes them, and a paragraph's
     * question does not ask them again. */
    storyRead: { key: string; answer: Promise<Answers['story-settings'] | null> } | null;
    /** What the person gave and is not answered yet, in the order given. */
    readonly given: Given[];
    /** What goes on once the next of it is answered. */
    readonly givenWaiters: (() => void)[];
    trustWaiting: number;
    /** Changes to the publication handed to the session and not yet answered, each waiting its
     * turn behind a reading or work in flight until it is sent: the page shown is then no longer
     * what the person asked for (root/services.ts, the publication's `busy`). */
    changing: number;
    // The page held a caret when the last command was given.
    caretShown: boolean;
    // Completing pages left pending once the session has been quiet a while (session_completion.ts):
    // the timer, whether a wait for installation is already registered, whether the
    // view holds a page left pending (then it does not wait), the publication whose completion
    // failed, not asked again, the publication and place the last one answered was asked for, what
    // holds it back (a canvas gesture
    // under way, which a new publication would end, or a field in use), and the gesture whose end
    // an answered completion waits for before it is installed.
    completion: {
        timer: number;
        waiting: boolean;
        inView: boolean;
        failed: string | null;
        asked: string;
        held: () => boolean;
        gesture: () => boolean;
    };
    // The publishing graph read last and its read's name: the next answer leaves out the tables
    // that did not change since.
    graph: { readonly read: string; readonly tables: PublishingState } | null;
    readonly barrierWaiters: (() => void)[];
    // A refused command retired the preview it ran over and changed nothing: its publication,
    // still current, is installed again, so the pages and their tools come back.
    reinstall: boolean;
    // First connection only: every document opens on its canvas.
    initialView: boolean;
    connection: 'connecting' | 'connected' | 'unavailable';
}

/** The service's state and dependencies, as its functions take them. */
export interface Session {
    readonly state: SessionState;
    readonly deps: SessionDeps;
}

/** The state before connection; `eligible` runs when the render schedule allows a render. */
export function createSessionState(deps: SessionDeps, eligible: (s: Session) => void): Session {
    const s: Session = {
        deps,
        state: {
            current: null,
            host: null,
            busy: false,
            disconnected: false,
            pending: [],
            unjoined: null,
            unanswered: null,
            pendingBytes: 0,
            wantedRender: false,
            renderSchedule: new RenderSchedule(
                {
                    now: () => performance.now(),
                    set: (run, ms) => window.setTimeout(run, ms),
                    clear: (id) => clearTimeout(id),
                },
                () => {
                    s.state.wantedRender = true;
                    eligible(s);
                },
            ),
            typingRuns: 2,
            sourceMoves: 0,
            inFlightSource: null,
            queryWaiters: [],
            querying: false,
            storyRead: null,
            given: [],
            givenWaiters: [],
            trustWaiting: 0,
            changing: 0,
            caretShown: false,
            completion: {
                timer: 0,
                waiting: false,
                inView: false,
                failed: null,
                asked: '',
                held: () => false,
                gesture: () => false,
            },
            graph: null,
            barrierWaiters: [],
            reinstall: false,
            initialView: true,
            connection: 'connecting',
        },
    };
    return s;
}

export function phase({ state, deps }: Session): SessionPhase {
    return sessionPhase({
        current: state.current,
        disconnected: state.disconnected,
        composing: deps.source.composing,
        querying: state.querying,
        busy: state.busy,
        queued: state.pending.length,
    });
}

/** Whether an Undo or a Redo is the next of what the person gave, its turn come. */
export const stepNext = ({ given: [first] }: SessionState) => !!first?.step && first.running;

/** How many Undo and Redo presses wait for their answer. */
export const stepsWaiting = ({ given }: SessionState) => given.filter(({ step }) => step).length;

/** Waits for the query in flight to finish, or else for the source work in flight. */
export const waitTurn = ({ state }: Session) =>
    new Promise<void>((resolve) =>
        (state.querying ? state.queryWaiters : state.barrierWaiters).push(resolve),
    );

/** Waits for the query in flight to finish. */
export const waitQuery = ({ state }: Session) =>
    new Promise<void>((resolve) => state.queryWaiters.push(resolve));

/** The page's own reader, when it is loaded. */
const preview = ({ deps }: Session) => deps.publication.frame.contentWindow;

/** Source composition, typing waiting for its caret, or an input the page still holds. */
export const inputPending = (s: Session) =>
    s.deps.source.composing ||
    s.deps.input.active ||
    !!preview(s)?.litrynPreview?.observe().input?.hasIntent;

/** What a typed command asks its exchange to carry after its reply (EDITOR_APP "Rendering
 * ahead"): the render of the revision it makes, in the form a render request would name, and the
 * base its update may be a delta against. */
export const renderAsked = (s: Session) => {
    const base = s.state.current && s.deps.publication.base(s.state.current.document);
    return { render: { sections: sectioned(), ...(base ? { base } : {}) } };
};

/** Whether a publication is asked for in sections, as every frame's reader takes it: always, but
 * for the tests that ask for whole pages. */
export const sectioned = () => window.litrynFullPublication !== true;

/** The waits for the session (sourceBarrier, waitTurn) go on once nothing holds it (no source,
 * render, command or query in flight or queued, no composition) or it is lost: from its own
 * transitions, never from a drawing of the shell, which a hidden tab or typing on the page puts
 * off. */
export function releaseWaits({ state, deps }: Session) {
    if (
        state.disconnected ||
        (!state.busy && !state.querying && !state.pending.length && !deps.source.composing)
    )
        state.barrierWaiters.splice(0).forEach((resolve) => resolve());
}

/** The connection is lost or uncertain: work stops, the draft is kept. */
export function disconnect(s: Session, text: string, retire = true) {
    const { state, deps } = s;
    state.disconnected = true;
    if (retire) deps.publication.retire();
    deps.message(text);
    // A session that could not open, or was lost, shows the shell saying so.
    revealShell();
    releaseWaits(s);
    deps.status();
}
