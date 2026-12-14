// Visual input's state and dependencies: typing on the page that waits for the exact next caret
// (its continuation), which the page hands what is typed meanwhile, and the format states of the
// selection (EDITOR_APP "Typing and Undo").
import type { FormatInfo } from '../protocol';
import type { Formats } from '../state/slices';
import type { PublicationService } from './publication';
import type { TypingRest } from './typing_rest';
import type { SessionDeps, SessionService, SessionSource } from './session';
import { VisualContinuation } from './visual_continuation';
import { type MessageKind, say } from '../messages/say';

export interface VisualInputDeps {
    session: Pick<
        SessionService,
        | 'current'
        | 'busy'
        | 'pending'
        | 'querying'
        | 'sourceBoundary'
        | 'command'
        | 'waitSlot'
        | 'ask'
        | 'settled'
        | 'completePages'
    >;
    publication: Pick<PublicationService, 'frame' | 'adoptingFrame' | 'upToDate'>;
    source: Pick<SessionSource, 'ready' | 'composing' | 'selection'>;
    /** The editor's typing rest, told of each key typed on the page. */
    rest: Pick<TypingRest, 'typed'>;
    /** Whether the page, not the source pane, takes the keyboard. */
    onPage(): boolean;
    /** The page takes the keyboard: the person acted there. */
    takePage(): void;
    /** The person placed the page's caret or selection (an adoption's relocation is not). */
    moved(): void;
    /** Runs the command a key chord names; whether one ran. */
    shortcut(event: KeyboardEvent): boolean;
    /** Undo, or Redo, as the page asks. */
    history(redo: boolean): void;
    /** A problem's mark was clicked on the page (core/problem_marks.ts). */
    problem(invocation: readonly [number, number], x: number, y: number): void;
    post: SessionDeps['post'];
    /** The selection's format state; `chosen` false: read for a range standing, no choice. */
    showFormats(formats: Formats, chosen?: boolean): void;
    /** Shows a message (messages/say.ts): a refusal unless `kind` says otherwise. */
    message(text: string, kind?: MessageKind): void;
    status(): void;
}

interface VisualInputState {
    readonly continuation: VisualContinuation;
    /** Why the last continuation ended, a short tag for diagnostics: what the person reads
     * is the one message that typing was kept (`interrupt`). */
    reason: string;
    /** The selection the format states were read for. */
    formatKey: string;
    formats: FormatInfo[];
    /** The document a copy or cut is extracting from. */
    clipboard: { document: string | undefined } | null;
    dispatching: boolean;
    again: boolean;
    /** A carried caret key is moving the page's caret: the move is the continuation's own. */
    moving: boolean;
}

export interface VisualInput {
    readonly state: VisualInputState;
    readonly deps: VisualInputDeps;
}

export function createVisualInputState(deps: VisualInputDeps): VisualInput {
    return {
        deps,
        state: {
            continuation: new VisualContinuation(),
            reason: '',
            formatKey: '',
            formats: [],
            clipboard: null,
            dispatching: false,
            again: false,
            moving: false,
        },
    };
}

/** The preview's page, when it is loaded. */
export const preview = ({ deps }: VisualInput) =>
    deps.publication.frame.contentWindow?.litrynPreview;

/** Whether `win` is the shown preview's window. */
export const shown = ({ deps }: VisualInput, win: Window) =>
    win === deps.publication.frame.contentWindow;

/** Ends the continuation, keeping what it had not sent for recovery; `reason` is a tag
 * ('pointer', 'focus'…) kept for diagnostics. */
export function interrupt(v: VisualInput, reason: string, uncertain = '') {
    const { continuation } = v.state;
    if (!continuation.active) return;
    v.state.reason = reason;
    continuation.interrupt(uncertain);
    // Retired paint may keep its caret while the continuation owns input.
    // Once that ownership ends, remove it without cancelling the replacement.
    const p = preview(v);
    if (p && !p.isActive()) p.retire(p.publication);
    if (continuation.recovery || continuation.recoveryActions.length)
        v.deps.message(say('input.text-kept'));
}
