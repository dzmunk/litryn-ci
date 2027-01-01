// What the document's commands act through: the core services by their types, the source
// projection's edits and the panes. The composition root supplies them; a command reaches
// nothing else.
import type { ChangeSpec } from '@codemirror/state';
import type { FilesService } from '../core/files';
import type { PublicationService } from '../core/publication';
import type { QueriesService } from '../core/queries';
import type { SessionDeps, SessionService } from '../core/session';
import type { VisualInputService } from '../core/visual_input';
import type { Formats, InTextSubject, MadeSubject } from '../state/slices';

interface CommandSource {
    readonly ready: boolean;
    readonly composing: boolean;
    text(): string;
    selection(): { from: number; to: number };
    /** An edit made as the person's own input, one Undo step; the caret goes to `caret` when
     * given. `here`: it is made at Source's selection, which Undo returns to. `written`: where the
     * call of the object in text it writes starts, in the text after it, which its acknowledgement
     * names (`object-written`). */
    edit(
        changes: ChangeSpec,
        caret: number | undefined,
        userEvent: string,
        here?: boolean,
        written?: number,
    ): void;
    /** Selects the range and scrolls it into view, behind what waits in Source unless it is a
     * command's `own`, for the edit it makes there. */
    show(from: number, to: number, own?: boolean): void;
    focus(): void;
    /** Opens the find bar, with replacing when asked. */
    find(replace: boolean): void;
}

export interface CommandServices {
    session: Pick<
        SessionService,
        | 'current'
        | 'disconnected'
        | 'busy'
        | 'pending'
        | 'wantedRender'
        | 'renderSchedule'
        | 'command'
        | 'waitSlot'
        | 'ask'
        | 'connect'
        | 'pump'
        | 'sourceBarrier'
        | 'completePages'
        | 'askPage'
        | 'queryLanguage'
        | 'settled'
        | 'changePublishing'
        | 'supplyLibrary'
    >;
    input: Pick<
        VisualInputService,
        | 'continuation'
        | 'interrupt'
        | 'inTurn'
        | 'asksCaret'
        | 'selectionCommand'
        | 'selectionStory'
        | 'selectionKey'
        | 'formatKey'
        | 'formats'
        | 'refreshFormats'
        | 'caret'
        | 'choosing'
        | 'keyboard'
        | 'goOn'
    >;
    publication: Pick<PublicationService, 'frame' | 'upToDate'>;
    files: Pick<FilesService, 'save' | 'recovery' | 'replaceDocument'>;
    queries: Pick<
        QueriesService,
        'publishing' | 'composition' | 'paragraph' | 'paragraphHeld' | 'choose' | 'textObjects'
    >;
    source: CommandSource;
    ask: SessionDeps['ask'];
    /** Whether a command acts on the page, not in the source pane: where the one running was given,
     * should the person have gone on since, else the pane in use. */
    onPage(): boolean;
    /** Gives the keyboard to the source pane or the page. */
    usePane(pane: 'source' | 'document'): void;
    /** Opens the source pane, keeping the keyboard where it is unless `focus` is 'source'. */
    showSource(focus?: 'source'): void;
    /** Closes the source pane: the page shows. */
    hideSource(): void;
    /** The page shows with the keyboard on it and Source beside it: in a narrow window, where
     * the open source pane hides the page, the pane closes (Show on Page). */
    showPage(): void;
    sourceOpen(): boolean;
    /** Shows the selected object's declaration in the source, when an object is selected. */
    revealSubject(): boolean;
    /** The source of the heading, figure or table the Outline shows chosen while the page has the
     * keyboard and no other text is chosen, as after a press on a figure; null for none. */
    outlined(): readonly [number, number] | null;
    /** Gives the keyboard back to the pane in use. */
    focusEditor(): void;
    openDependencies(): void;
    /** Asks the person for a file to open. */
    openFile(): void;
    showFormats(formats: Formats): void;
    /** Makes the object in text, written or made by a call, the selection's subject; null clears
     * it. */
    selectInText(subject: InTextSubject | MadeSubject | null): void;
}
