// The source projection's state and dependencies (core/source.ts): the CodeMirror view over the
// acknowledged source, and the source composition in progress. Its changes are the person's input,
// queued as the session's source intentions; the worker's changes arrive annotated `remote`.
import type { TypingRest } from './typing_rest';
import type { HighlightStyle } from '@codemirror/language';
import { Annotation, type ChangeSet, type EditorState, type Extension } from '@codemirror/state';
import type { EditorView, Panel } from '@codemirror/view';
import type { SessionService } from './session';
import type { Places } from './source_queue';
import type { MessageKind } from '../messages/say';

/** Marks a change the worker made, never queued as the person's input. */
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
        | 'following'
        | 'sourceBoundary'
        | 'sourceMoves'
        | 'queueSource'
        | 'behindGiven'
        | 'giving'
        | 'pump'
    >;
    readonly publication: { retire(): void };
    /** Typing on the page that waits for its caret, and the selection's format states. */
    readonly input: {
        readonly active: boolean;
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

export interface Projection {
    readonly deps: SourceDeps;
    view: EditorView | null;
    /** A source composition is in progress. */
    composing: boolean;
    /** The composition's changes so far, queued when it completes. */
    draft: ChangeSet | null;
    /** The source before the composition, restored when it is cancelled. */
    start: EditorState | null;
    /** The key whose command runs now. */
    key: KeyboardEvent | null;
    /** What waited behind an Undo or a Redo goes on now (core/source_held.ts). */
    going: boolean;
    /** Removes the composition's listeners from the view's content. */
    dispose: () => void;
}
