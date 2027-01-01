// The source projection's state and dependencies (core/source.ts): the CodeMirror view over the
// acknowledged source, and the source composition in progress. Its changes are the person's input,
// queued as the session's source intentions; the worker's changes arrive annotated `remote`.
import type { TypingRest } from './typing_rest';
import type { HighlightStyle } from '@codemirror/language';
import {
    Annotation,
    type ChangeSet,
    EditorSelection,
    type EditorState,
    type Extension,
    type SelectionRange,
    type Text,
} from '@codemirror/state';
import type { EditorView, Panel } from '@codemirror/view';
import type { SessionService } from './session';
import type { Places } from './source_queue';
import type { MessageKind } from '../messages/say';

/** Marks a change that is not the person's: the worker's, or what the pane shows ahead of its turn.
 * It is never queued as their input. */
export const remote = Annotation.define<boolean>();
/** Marks a command's edit made at Source's selection, also while the person works on the page. */
export const atCaret = Annotation.define<boolean>();
/** Marks a command's edit that writes an object in text: where its call starts in the text after
 * the edit, which the edit's acknowledgement names (`object-written`), as a session command's
 * receipt does. */
export const writtenObject = Annotation.define<number>();

/** Where Source's caret or selection stood before an edit and after it. */
export function placesOf(before: EditorState, after: EditorState): Places {
    const at = ({ selection: { main } }: EditorState) => ({ anchor: main.anchor, head: main.head });
    return { before: at(before), after: at(after) };
}

/** The CodeMirror extensions that render the source pane's own views (`ui/source/`). */
export interface SourceViews {
    /** The completion list's extensions and the pane's colours. */
    readonly extensions: readonly Extension[];
    /** The find bar's panel. */
    findBar(view: EditorView): Panel;
    /** Opens the find bar's replace row. */
    openReplace(view: EditorView): void;
    readonly highlight: HighlightStyle;
    /** Typed text may open the completion list. */
    typed(state: EditorState): void;
}

export interface SourceDeps {
    /** The element the projection renders into. */
    readonly host: HTMLElement;
    readonly session: Pick<
        SessionService,
        | 'current'
        | 'busy'
        | 'pending'
        | 'unanswered'
        | 'disconnected'
        | 'typingRuns'
        | 'givenInSource'
        | 'sourceMoves'
        | 'queueSource'
        | 'giving'
        | 'pump'
        | 'queryProblems'
    >;
    readonly publication: { retire(): void };
    /** Typing on the page that waits for its caret, and the selection's format states. */
    readonly input: {
        readonly active: boolean;
        /** What the person did in Source goes on (`run`) once what they gave before it is answered;
         * false when nothing waits (core/visual_turns.ts). */
        behind(run: () => void): boolean;
        refreshFormats(): Promise<void>;
    };
    readonly views: SourceViews;
    /** The editor's typing rest, told of each key typed in Source (core/typing_rest.ts); the
     * problem marks wait for it. */
    readonly rest: Pick<TypingRest, 'typed' | 'typing' | 'onRest'>;
    /** Undo, or Redo, as its command. */
    stepHistory(redo: boolean): void;
    /** The source pane took the keyboard. */
    focused(): void;
    /** The person moved the source caret or edited in Source. */
    caretMoved(): void;
    /** Shows a message (messages/say.ts): a refusal unless `kind` says otherwise. */
    message(text: string, kind?: MessageKind): void;
    /** Shows the caret's line and column. */
    showPosition(text: string): void;
    status(): void;
}

/** `mapped`, a selection mapped through a change: one inside what the change replaced, whose ends the
 * mapping takes past one another, is a caret behind what stands there now. */
export function upright(mapped: EditorSelection) {
    const { from, to } = mapped.main;
    return from > to ? EditorSelection.single(from) : mapped;
}

/** A selection made in the text shown, and as the changes since have taken it. */
export interface Pressed {
    readonly made: SelectionRange;
    readonly text: Text;
    selection: EditorSelection;
}

/** Something done here that waits behind what was given before it. */
export interface Waiting {
    run(): void;
    readonly pressed?: Pressed;
}

export interface Projection {
    readonly deps: SourceDeps;
    view: EditorView | null;
    /** A source composition is in progress. */
    composing: boolean;
    /** The composition's changes so far, queued when it completes. */
    draft: ChangeSet | null;
    /** The source before the composition, restored when it is cancelled. */
    start: EditorState | null;
    /** The typing run of what is typed here (SessionState typingRuns). */
    typing: number;
    /** The key whose command runs now. */
    key: KeyboardEvent | null;
    /** What was done here and waits, in order, and whether one of them goes on now
     * (core/source_held.ts). */
    readonly held: Waiting[];
    going: boolean;
    /** What the pane shows of them ahead of their turn: the state without it, the changes, and how
     * many of them it holds; and whether that is being shown, or taken back. */
    ahead: { readonly before: EditorState; changes: ChangeSet; count: number } | null;
    showing: boolean;
    /** Removes the composition's listeners from the view's content. */
    dispose: () => void;
}
