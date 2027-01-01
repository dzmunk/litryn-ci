// The visual input service: typing on the page, the continuation that keeps keys pressed while
// an edit lands until the page shows its exact next caret, the page's way back to the editor,
// and the selection's format states (EDITOR_APP "Typing and Undo").
import type { FormatInfo, TypedFormat } from '../protocol';
import type { CaretPlace } from '../state/slices';
import { continueVisual } from './visual_continue';
import type { VisualContinuation } from './visual_continuation';
import { installFrameBridge } from './visual_frame';
import { formatsOver } from './caret_formats';
import {
    caretPlace,
    caretRead,
    choosing,
    goOn,
    refreshFormats,
    selectionCommand,
    selectionKey,
    selectionStory,
} from './visual_formats';
import {
    type VisualInputDeps,
    createVisualInputState,
    focusPage,
    interrupt,
} from './visual_input_state';
import { watchInput } from './visual_pending';
import { behind, inTurn, leave, type TurnOptions } from './visual_turns';
import type { TextPresses } from './visual_text_press';

export type { VisualInputDeps };

export interface VisualInputService {
    readonly continuation: VisualContinuation;
    /** Why the last continuation ended, for the input it retained. */
    readonly reason: string;
    /** The selection the format states were read for; cleared, they are read again. */
    formatKey: string;
    readonly formats: FormatInfo[];
    /** Ends the continuation, keeping what it had not sent for recovery. */
    interrupt(reason: string, uncertain?: string): void;
    /** Watches for the person acting elsewhere, which ends the continuation; once the session
     * is connected. */
    watchInput(): void;
    /** Sends the continuation's next intention at the page's exact caret. */
    continueVisual(): Promise<void>;
    /** Runs a command pressed on the page once what is typed before it has landed, what is typed
     * after it waiting for its result; one that `joins` runs with those pressed straight before
     * it. A dialog answer names the pane it was opened for while focus returns.
     * Null when what was typed before the command did not land.  */
    inTurn<T>(run: () => Promise<T>, options?: TurnOptions): Promise<T | null>;
    /** What the person did in Source goes on once what they gave before it is answered; false when
     * nothing waits. */
    behind(run: () => void): boolean;
    /** Source's caret or selection has come somewhere, or the keyboard to it: what was set on a
     * paragraph with nothing typed in it goes once the caret has left it. */
    leave(): void;
    /** The command pressed now asks for the page's caret in sight, however late it lands
     * (EDITOR_APP "The caret"): `always`, or only by a key pressed on the page. */
    asksCaret(always: boolean): void;
    /** Gives the page the keyboard: what a field of the shell commits as it is left comes before
     * what is typed or pressed there next. */
    focusPage(): void;
    selectionCommand(): ReturnType<typeof selectionCommand>;
    /** The story the page's caret or range is in, '' when the page holds none. */
    selectionStory(): string;
    selectionKey(): string;
    /** Shows the selection's format states: a range's read for it, a caret's from its reading,
     * waited for with `now`. */
    refreshFormats(now?: boolean): Promise<void>;
    /** The page's caret and what is chosen there for the text typed next; null for any other
     * selection. */
    caret(): CaretPlace | null;
    /** The caret is read: of what is chosen there `chosen` changes the text typed next, and stays
     * chosen. */
    caretRead(chosen: readonly TypedFormat[]): void;
    /** What made `revision` leaves the caret to the text typed there after it: what is chosen there
     * `stays`, behind the formats it `kept` for it. */
    formatsOver(revision: string, stays: boolean, kept: boolean): void;
    /** Runs a command that may choose at the page's caret: Escape pressed there meanwhile gives up
     * what it chooses. */
    choosing<T>(run: () => Promise<T>): Promise<T>;
    /** What has the keyboard, for a format chosen now. */
    keyboard(): Element | null;
    /** The text goes on at the caret: it takes the keyboard, unless the person has gone to a field
     * since `held`, `keyboard()` when a format was chosen, had it. */
    goOn(held: Element | null): void;
    /** The canvas's waiting press, which holds a press in text until its turn. */
    holdPresses(presses: TextPresses): void;
}

export function createVisualInputService(deps: VisualInputDeps): VisualInputService {
    const v = createVisualInputState(deps);
    const { state } = v;
    installFrameBridge(v);
    return {
        continuation: state.continuation,
        get reason() {
            return state.reason;
        },
        get formatKey() {
            return state.formatKey;
        },
        set formatKey(key) {
            state.formatKey = key;
        },
        get formats() {
            return state.formats;
        },
        interrupt: (reason, uncertain) => interrupt(v, reason, uncertain),
        watchInput: () => watchInput(v),
        continueVisual: () => continueVisual(v),
        inTurn: (run, options) => inTurn(v, run, options),
        behind: (run) => behind(v, run),
        leave: () => leave(v),
        asksCaret(always) {
            if (always || state.key) deps.publication.frame.contentWindow?.litrynView?.act();
        },
        focusPage: () => focusPage(v),
        selectionCommand: () => selectionCommand(v),
        selectionKey: () => selectionKey(v),
        selectionStory: () => selectionStory(v),
        refreshFormats: (now) => refreshFormats(v, now),
        caret: () => caretPlace(v),
        caretRead: (chosen) => caretRead(v, chosen),
        formatsOver: (...what) => formatsOver(v, ...what),
        choosing: (run) => choosing(v, run),
        keyboard: () => document.activeElement,
        goOn: (held) => goOn(v, held),
        holdPresses: (presses) => void (state.presses = presses),
    };
}
