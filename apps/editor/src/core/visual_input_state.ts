// Visual input's state and dependencies: typing on the page that waits for the exact next caret
// (its continuation), which the page hands what is typed meanwhile, and the format states of the
// selection (EDITOR_APP "Typing and Undo").
import type { FormatInfo, SelectedText } from '../protocol';
import type { PageMargins } from '../native_bridge';
import type { MarginField } from '../edits/header_footer_facts';
import type { Formats, InTextSubject, ModelKey, Outcome, TextObject } from '../state/slices';
import type { PublicationService } from './publication';
import type { TypingRest } from './typing_rest';
import type { CaretFormats } from './caret_formats';
import type { SessionDeps, SessionService, SessionSource } from './session';
import { VisualContinuation } from './visual_continuation';
import { keyboardOnFrame } from './publication_state';
import type { TextPresses } from './visual_text_press';
import { type MessageKind, say } from '../messages/say';

export interface VisualInputDeps {
    session: Pick<
        SessionService,
        | 'current'
        | 'busy'
        | 'disconnected'
        | 'pending'
        | 'querying'
        | 'typingRuns'
        | 'command'
        | 'waitSlot'
        | 'turn'
        | 'ask'
        | 'settled'
        | 'askPage'
        | 'note'
        | 'answered'
        | 'give'
        | 'behindGiven'
        | 'giving'
        | 'turnOnPage'
        | 'pendingInView'
    >;
    publication: Pick<PublicationService, 'frame' | 'adoptingFrame' | 'upToDate'>;
    source: Pick<SessionSource, 'ready' | 'composing' | 'selection'>;
    /** The editor's typing rest, told of each key typed on the page. */
    rest: Pick<TypingRest, 'typed'>;
    /** Whether the page, not the source pane, takes the keyboard. */
    onPage(): boolean;
    /** Reads the page's caret, or keeps the reading held for it. */
    readCaret(): Promise<unknown>;
    /** What the reading held for the page's caret says of the text typed next there: null where
     * there is none, undefined while the caret is not read. */
    caretText(): SelectedText | null | undefined;
    inText: {
        read(): Promise<void>;
        objects(): readonly TextObject[] | null;
        key(): string | null;
        choose(subject: InTextSubject | null): void;
    };
    /** The page takes the keyboard: the person acted there. */
    takePage(): void;
    /** The person placed the page's caret or selection (an adoption's relocation is not). */
    moved(): void;
    /** Runs the command a key chord names; whether one ran. */
    shortcut(event: KeyboardEvent): boolean;
    /** Undo, or Redo, as the page asks. */
    history(redo: boolean): void;
    /** Page `page`'s size and margins, from the publishing graph read; null before. */
    pageMargins(page: number): PageMargins | null;
    /** Text typed on page `page` whose header or footer shows none or nothing: written there
     * (EDITING "Headers and footers on the page"). */
    marginTyped(
        publication: string,
        page: number,
        field: MarginField,
        text: string,
    ): Promise<Outcome>;
    /** A problem's mark was clicked on the page (core/problem_marks.ts). */
    problem(invocation: readonly [number, number], x: number, y: number): void;
    ask: SessionDeps['ask'];
    /** The selection's format state; `chosen` false: read for a range standing, no choice. */
    showFormats(formats: Formats, chosen?: boolean): void;
    /** Shows a message (messages/say.ts): a refusal unless `kind` says otherwise. */
    message(text: string, kind?: MessageKind): void;
    status(): void;
}

/** Commands under way together: Undo and Redo join one another, so a held key's presses run
 * without waiting for the page each of them brings. */
interface Running {
    readonly joins: boolean;
    readonly commands: Promise<void>[];
}

interface VisualInputState {
    readonly continuation: VisualContinuation;
    /** A command that need not act at the caret has run since the waiting presses were last
     * followed (visual_continue.ts `followPresses`). */
    anywhere: boolean;
    /** The typing run of what is typed on the page: a move of the page's caret starts another, a
     * move in Source does not, though letters typed before it are still on their way. */
    typing: number;
    /** Why the last continuation ended, a short tag for diagnostics: what the person reads
     * is the one message that typing was kept (`interrupt`). */
    reason: string;
    /** The selection the format states were read for. */
    formatKey: string;
    formats: FormatInfo[];
    /** The format readings asked and not yet answered, by the selection they are of: another asker
     * of the same joins it (visual_formats.ts `readFormats`). */
    formatReads: Map<string, Promise<FormatInfo[] | null>>;
    /** A format read for showing that the session's work put off waits for it to be free. */
    formatsLater: boolean;
    /** What is chosen at the page's caret for the text typed next there. */
    caretFormats: CaretFormats | null;
    /** The command choosing there now, and whether Escape has given up what it chooses. */
    choosing: { givenUp: boolean } | null;
    /** The place the session was last told the caret stands at, and whether it is being told
     * (visual_leave.ts). */
    told: string | null;
    telling: boolean;
    /** The document a copy or cut is extracting from. */
    clipboard: { document: string | undefined } | null;
    dispatching: boolean;
    again: boolean;
    /** A carried caret key is moving the page's caret: the move is the continuation's own. */
    moving: boolean;
    /** The continuation waits for every page to be exact: its first intention reaches a page
     * still pending. */
    completing: boolean;
    /** The pages last asked for what waited for them (document, revision and pages), which the
     * same intention does not ask for again (`waited`). */
    askedPage: string | null;
    /** The command having its turn, with those that joined it. */
    running: Running | null;
    /** A key pressed on the page is being taken: the command it runs was given there. */
    key: boolean;
    /** The page is being given the keyboard (`focusPage`). */
    arriving: boolean;
    /** What holds a press in text until its turn, once the canvas is made. */
    presses: TextPresses | null;
    /** The continuation waits for the canvas to draw where the press whose turn has come was made:
     * a handle takes it, or the text (visual_text_press.ts). */
    placing: boolean;
    /** The selection the last key made over a call standing apart instead of taking it, by its
     * exact native target: Backspace or Delete over it next takes what that key chose. Any other key, a
     * press, or a selection or publication it no longer is ends it. */
    apart: readonly string[] | null;
    /** A key chose a block without text stops. Resolve its exact source span once in this
     * publication, before dispatching the next key. */
    block: (ModelKey & { from: number; to: number; selected?: TextObject }) | null;
}

export interface VisualInput {
    readonly state: VisualInputState;
    readonly deps: VisualInputDeps;
}

export function createVisualInputState(deps: VisualInputDeps): VisualInput {
    const ended = () => {
        // A command such as Undo can finish with no waiting press to follow. Its unknown
        // edit position says nothing about where the next typing run edits the story.
        v.state.anywhere = false;
        v.state.placing = false;
        v.state.presses?.drop();
    };
    const v: VisualInput = {
        deps,
        state: {
            continuation: new VisualContinuation(ended),
            anywhere: false,
            typing: 1,
            reason: '',
            formatKey: '',
            formats: [],
            formatReads: new Map(),
            formatsLater: false,
            caretFormats: null,
            choosing: null,
            told: null,
            telling: false,
            clipboard: null,
            dispatching: false,
            again: false,
            moving: false,
            completing: false,
            askedPage: null,
            running: null,
            key: false,
            arriving: false,
            presses: null,
            placing: false,
            apart: null,
            block: null,
        },
    };
    return v;
}

/** The preview's page, when it is loaded. */
export const preview = ({ deps }: VisualInput) =>
    deps.publication.frame.contentWindow?.litrynPreview;

/** Whether the page shown waits for its frames' places, which come with its graph: until then a
 * point on it names no place in the text. */
export function unmapped(v: VisualInput) {
    const p = preview(v);
    return !!p?.isActive() && p.inputReady?.(p.publication) === false;
}

/** Whether `win` is the shown preview's window. */
export const shown = ({ deps }: VisualInput, win: Window) =>
    win === deps.publication.frame.contentWindow;

/** Whether the keyboard is on the page: the person has gone to no field of the shell
 * (`keyboardOnFrame`), or leaves one for it now. */
export const keyboardOnPage = ({ deps, state }: VisualInput) =>
    state.arriving || keyboardOnFrame(deps.publication.frame, state.continuation);

/** Whether a command acts on the page: the pane the one running took its turn from, wherever the
 * person has gone since, else the pane in use. */
export const actsOnPage = ({ deps }: VisualInput) => deps.session.turnOnPage ?? deps.onPage();

/** Gives the page the keyboard. What a field of the shell commits as it is left for it was given
 * at the caret the page still shows, and has its turn before what the person does there next. */
export function focusPage({ state, deps }: VisualInput) {
    state.arriving = true;
    deps.publication.frame.focus({ preventScroll: true });
    state.arriving = false;
}

/** Whether the session answers work that leaves the text the page shows as it is (a render of the
 * same revision, pages left pending being completed): an edit made now would name a page about to
 * be replaced, so it waits for the next one. */
export function settling(v: VisualInput) {
    const { session, publication, source } = v.deps;
    const p = preview(v),
        current = session.current;
    return (
        !!p?.isActive() &&
        !!current &&
        current.preview === 'current' &&
        p.identity.revision === current.revision &&
        !session.pending.length &&
        !source.composing &&
        !publication.upToDate()
    );
}

/** A command that carried `text` in `document` was not taken: the text is kept, ahead of what was
 * typed after it, also when the continuation that sent it has ended meanwhile, as when the person
 * went on in Source while it was in flight. */
export function notTaken(v: VisualInput, reason: string, text: string, document: string) {
    const { continuation } = v.state;
    if (continuation.open) return interrupt(v, reason, text);
    if (!text || v.deps.session.current?.document !== document) return;
    continuation.recovery = text + continuation.recovery;
    v.deps.status();
}

/** A move can ask for its page even while Problems holds earlier input.
 * The queue refuses new edits until that input is dealt with. */
export function beginHere(v: VisualInput, moving = false) {
    const { continuation } = v.state,
        current = v.deps.session.current;
    if (!current || !continuation.begin(current.document, current.revision, moving)) return false;
    // What lands now is not this input's own.
    v.state.anywhere = true;
    // Begun at a range (an edit made while its page settles), it acts on that range.
    continuation.moved = preview(v)?.selectionState().nativeSelection?.collapsed === false;
    return true;
}

/** What is typed on the page from here on is a typing run of its own. */
export function startRun({ state, deps }: VisualInput) {
    state.typing = ++deps.session.typingRuns;
}

/** What ends a continuation when the person does it, not when a command in its turn does. */
const OWN = ['selection-changed'];

/** Ends the continuation, keeping what it had not sent for recovery; `reason` is a tag
 * ('cancelled', 'no-caret'…) kept for diagnostics. */
export function interrupt(v: VisualInput, reason: string, uncertain = '') {
    const { continuation } = v.state;
    // A command having its turn moves the selection and edits the source itself.
    if (!continuation.open || (continuation.commanding && OWN.includes(reason))) return;
    v.state.reason = reason;
    if (!v.state.block?.selected) v.state.block = null;
    const dropped = continuation.interrupt(uncertain);
    // Retired paint may keep its caret while the continuation owns input.
    // Once that ownership ends, remove it without cancelling the replacement.
    const p = preview(v);
    if (p && !p.isActive()) p.retire(p.publication);
    if (continuation.kept) {
        v.deps.message(say('input.text-kept'));
        // Problems shows it as the shell is drawn again.
        v.deps.status();
    } else if (dropped) v.deps.message(say('input.command-again'));
}
