// The editor store's slices (docs/EDITOR_APP.md, "One state owner") and their state
// before a session connects. Each slice has one writer: the root hands it to its owner.
import type { CatalogueFamily } from '../edits/fonts';
import type { ReleaseLanguage } from '../edits/languages';
import type {
    CompositionState,
    CountedReading,
    ParagraphScope,
    PublishingState,
    WrittenOption,
} from '../protocol';

/** The session's published facts. Written by the session's mirror after each adoption. */
export interface SessionState {
    document: string | null;
    revision: string | null;
    name: string;
    saved: boolean;
    exported: boolean;
    trusted: boolean;
    history: { cursor: number; steps: number; truncated: number };
    problems: { errors: number; warnings: number };
    phase: number;
    pending: number;
    busy: boolean;
    /** Undo or Redo presses still waiting for the session. */
    historyWaiting: number;
    /** A composition in the source pane: panes, Undo and Trust wait for it to end. */
    composing: boolean;
    /** The connection was lost; the draft is kept in this tab. */
    disconnected: boolean;
    connection: 'connecting' | 'connected' | 'unavailable';
    /** The browser saves through a file picker: Save writes in place, Download is separate. */
    saveAs: boolean;
    /** The source's encoding and the line ending new lines get: `UTF-8 · inserted LF`. */
    encoding: string;
    /** What the document is to the engine: `Publication`, or its continuous view. */
    kind: string;
    /** The languages the release knows, with what each gives (edits/languages.ts). */
    languages: readonly ReleaseLanguage[];
    /** The release's font catalogue families (edits/fonts.ts). */
    catalogue: readonly CatalogueFamily[];
}

/** The publication on the canvas: its own identity, separate from the source revision. */
export interface PublicationState {
    id: string | null;
    generation: string | null;
    revision: string | null;
    current: boolean;
}

/** One format command's state for the current text selection (SELECTION_COMMAND_STATE). */
export interface FormatFact {
    disabled: boolean;
    /** Why it is unavailable, when it is. */
    reason: string;
    pressed: boolean | 'mixed' | null;
}
/** What a text selection, or the page's caret, can be formatted with: none, a query running, or the
 * states of Strong, Emphasis, Underline and Strike. */
export type Formats =
    | { state: 'none' }
    | { state: 'busy' }
    | {
          state: 'ready';
          /** They are those of the text typed next at the page's caret, not a range's. */
          caret: boolean;
          strong: FormatFact;
          emphasis: FormatFact;
          underline: FormatFact;
          strike: FormatFact;
      };

/** One object on the page by its owner key (an id, or `#N` / `@frameN` of the tree it was read
 * from), what it is, its page number and the publication it was selected on. */
export interface ObjectSubject {
    kind: 'object';
    group?: boolean;
    artworkUse?: boolean;
    /** A derived decoration row has neither an object key nor editable rows. Its
     * only field is text wrap, owned by a decorations entry at this publication. */
    decoration?: number;
    /** Exact Layers selection in page-tree order. Multiple rows have no single object key. */
    rows?: readonly string[];
    key: string;
    what: string;
    page: number;
    publication: string;
}
/** One object written in text (TextObject) by `story figure`, what it is (its command's name) and
 * its page number, as read under the publication `publication`. */
export interface InTextSubject {
    kind: 'in-text';
    key: string;
    what: string;
    page: number;
    publication: string;
}
/** What the selection is: nothing, text (a caret or range in the source or on the page; `page`
 * when the page holds it), an object, or an object in text. Owners, never byte offsets. */
export type Subject =
    | { kind: 'nothing' }
    | { kind: 'text'; page: boolean }
    | ObjectSubject
    | InTextSubject;

export interface SelectionState {
    formats: Formats;
    subject: Subject;
    /** The page Properties and the page's actions are about: the one chosen in Pages, else the
     * selected object's, else the first; its id (`@pageN` of one revision when written without
     * one), '' without pages. */
    page: string;
}

/** A command's last outcome. */
export type Outcome = { kind: 'ok' } | { kind: 'refused'; reason: string } | { kind: 'stale' };
/** Each owner's last outcome (a command id, a field); a query has no writer here. */
export interface FeedbackState {
    outcomes: Readonly<Record<string, Outcome>>;
}

export type WorkspaceName = 'write' | 'design' | 'review';
/** The left panel's tabs. */
export type LeftTab = 'pages' | 'layers' | 'outline';
export type ThemeChoice = 'system' | 'light' | 'dark';
/** How the editor writes the declarations it generates (View › New Declarations). */
export type SourceFormat = 'readable' | 'compact';
/** The workspace's own state: never source, history or project data. The workspace, the theme
 * and the declaration format are kept per browser (state/preferences.ts). */
export interface WorkspaceState {
    workspace: WorkspaceName;
    /** The workspace Review leaves for (Write or Design). */
    lastWorkspace: Exclude<WorkspaceName, 'review'>;
    theme: ThemeChoice;
    declarations: SourceFormat;
    /** View › Steady Caret: the caret, on the page and in Source, does not blink. */
    steadyCaret: boolean;
    /** View › Animate Caret: typing glides the caret and its blink fades (off with reduced
     * motion whatever this says). */
    animateCaret: boolean;
    /** The left panel's tab: Write opens Outline. */
    leftTab: LeftTab;
    /** The source pane beside the page; in a narrow window an open pane fills the centre. */
    sourcePane: boolean;
    /** View › Baseline Grid: grid lines drawn over the pages on screen only. */
    baselineGrid: boolean;
    /** The canvas zoom: a scale, or the width of the pane. */
    zoom: number;
    fitWidth: boolean;
    /** The Properties sections the person left otherwise than they open, each as `kind:title`
     * (Page:Composition): closed where it opens, open where it starts closed. */
    toggled: readonly string[];
    /** The style the Edit Style dialog shows, '' while it is closed. */
    editingStyle: string;
    /** File › Keep All Languages Offline, which the browser app's service worker keeps; null
     * where every language's patterns are at hand (the native host reads them from the release). */
    keepLanguages: boolean | null;
}

/** An object written in a story's text (EDITOR_APP "Objects in text"): its story and index among
 * the story's figures, the index of the page its line stands on, its command's name (`rectangle`,
 * `group`, `image`, an artwork's or a command's), whether it stands free or in a line of text,
 * whether its own options size what it draws, its whole command (UTF-16 offsets of the revision
 * read), and the options Properties writes that it writes itself, each as written (null when not
 * text) with where its value starts. */
export interface TextObject {
    story: string;
    figure: number;
    page: number;
    command: string;
    free: boolean;
    inLine: boolean;
    sized: boolean;
    /** It draws its default outline, writing no stroke (LANGUAGE §5). */
    outlined: boolean;
    /** A figure's document ordinal and authored fields, distinct from its story's object index. */
    figureFields?: {
        ordinal: number;
        anchor?: string;
        align?: string;
        span?: string;
        width?: string;
        height?: string;
        alt?: string;
        file?: string;
    };
    source: [number, number];
    options: [name: string, value: string | null, start: number][];
}

/** What a query result was read under: a later revision or publication makes it stale. */
export interface ModelKey {
    document: string;
    revision: string;
    publication: string;
}
/** The document's composition settings, read at a source revision: a publication alone never
 * changes them. `state` is null when the reading was refused, with `refused` saying why. */
export interface CompositionReading {
    document: string;
    revision: string;
    state: CompositionState | null;
    refused: string;
}
/** The typography of the page's text selection: its paragraphs' composition settings, where
 * each comes from, and their paragraph style, read for one selection (`target`, the page's
 * owner tokens of it) under one publication. `state` is null when the reading was refused. */
/** The value an expression gives, as a fixed value writes it, and the expression's UTF-16 range
 * in the source. */
export interface Given {
    value: string;
    from: number;
    to: number;
}
export interface ParagraphReading extends ModelKey {
    /** The selection read: the page's native target tokens, or `['source', from, to]` for a
     * source caret or range (UTF-16). */
    target: readonly string[];
    /** The page's native target the settings are for: the page selection's own, or the one the
     * source selection maps to; null when refused. A write targets it. */
    place: readonly string[] | null;
    state: CompositionState | null;
    /** Each composition field by its name: where its value comes from, numbered as the wire
     * numbers suppliers (0 the engine, 1 the document, 3 the paragraph style, 4 the paragraph
     * itself, 5 an enclosing block), and whether the paragraphs' values or suppliers differ. */
    fields: Readonly<Record<string, { supplier: number; mixed: boolean; mixedSupplier: boolean }>>;
    /** The written scopes round the one paragraph, nearest first; none for several. */
    scopes: readonly ParagraphScope[];
    /** The options the list round the one paragraph writes itself, as written; null in none. */
    list: readonly WrittenOption[] | null;
    /** The numbered element round the one paragraph (a heading, a caption's figure, a cell's
     * table, a note, an equation); null in none. */
    counted: CountedReading | null;
    /** What the one paragraph resolves to, by option name, as Properties shows it where nothing
     * round the paragraph writes the field; empty for several. */
    effective: Readonly<Record<string, string>>;
    /** A single paragraph's resolved box paint. */
    boxPainted?: boolean;
    /** The value each field written as an expression gives, by where its value starts, as a
     * fixed value writes it; a field with none is absent. */
    given: Readonly<Record<number, Given>>;
    refused: string;
}
/** A named style as the Edit Style dialog shows it, read at one source revision: its
 * composition settings with where each comes from (`state.specified`, the fields the style itself
 * writes), and each option it and each of its bases write, by style and then by option, as
 * written. `state` is null when refused. */
export interface StyleReading {
    document: string;
    revision: string;
    style: string;
    state: CompositionState | null;
    /** Each composition field by its name: its supplier, numbered as the wire numbers them, and
     * whether the style itself writes it. */
    fields: Readonly<Record<string, { supplier: number; own: boolean }>>;
    written: Readonly<Record<string, Readonly<Record<string, string>>>>;
    /** Where each of those values starts in the source, by style and then by option. */
    starts: Readonly<Record<string, Readonly<Record<string, number>>>>;
    /** The value each one written as an expression gives, by where it starts, as for a
     * paragraph's. */
    given: Readonly<Record<number, Given>>;
    /** The families declared in files with an OpenType MATH table. */
    maths: readonly string[];
    refused: string;
}
/** The query results the panels read (core/queries.ts). */
export interface ModelState {
    /** The publishing graph: the document's declarations, pages, frames and objects; with each
     * style's own options as written, by style and then by option, from the source it was read
     * under. */
    publishing: {
        key: ModelKey;
        graph: PublishingState;
        written?: Readonly<Record<string, Readonly<Record<string, string>>>>;
    } | null;
    composition: CompositionReading | null;
    paragraph: ParagraphReading | null;
    style: StyleReading | null;
    /** The objects written in text, read for a publication that paints one. */
    textObjects: { key: ModelKey; objects: readonly TextObject[] } | null;
}

export interface EditorState {
    session: SessionState;
    publication: PublicationState;
    model: ModelState;
    selection: SelectionState;
    feedback: FeedbackState;
    workspace: WorkspaceState;
}

export const initialState = (): EditorState => ({
    session: {
        document: null,
        revision: null,
        name: '',
        saved: false,
        exported: false,
        trusted: false,
        history: { cursor: 0, steps: 0, truncated: 0 },
        problems: { errors: 0, warnings: 0 },
        phase: 0,
        pending: 0,
        busy: false,
        historyWaiting: 0,
        composing: false,
        disconnected: false,
        connection: 'connecting',
        saveAs: false,
        encoding: 'UTF-8 · LF',
        kind: 'Publication',
        languages: [],
        catalogue: [],
    },
    publication: { id: null, generation: null, revision: null, current: false },
    model: { publishing: null, composition: null, paragraph: null, style: null, textObjects: null },
    selection: { formats: { state: 'none' }, subject: { kind: 'nothing' }, page: '' },
    feedback: { outcomes: {} },
    workspace: {
        workspace: 'design',
        lastWorkspace: 'design',
        theme: 'system',
        declarations: 'readable',
        steadyCaret: false,
        animateCaret: true,
        leftTab: 'pages',
        sourcePane: false,
        baselineGrid: false,
        zoom: 1,
        fitWidth: false,
        toggled: [],
        editingStyle: '',
        keepLanguages: null,
    },
});
