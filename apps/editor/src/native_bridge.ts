import type { CaretMove } from './core/visual_continuation';
import type { TypedKind } from './core/typing_rest';
import type { FrameTextState } from './edits/geometry';
import type { MarginField } from './edits/header_footer_facts';
import type { ProblemMark } from './protocol';
// Private native preview bridge. Dynamic Wasm observations stay at this boundary.
interface PageExtent {
    readonly width: number;
    readonly height: number;
}
/** A page as it is drawn, in CSS pixels at no zoom: its drawing's size and its paper's, as what
 * stands off a page makes its drawing larger, not the page; and the attributes its section was
 * last given. While they stand, they are the very same objects. */
export interface DrawnPage {
    readonly section: HTMLElement;
    readonly svg: SVGSVGElement;
    readonly viewport: PageExtent & { readonly paper: PageExtent };
    readonly attributes: object | null;
}
export type NativePreview = {
    publishing: () => readonly { readonly id: string; readonly overset: boolean }[] | null;
    storage: () => Record<string, unknown>;
    planReuse: () => number[] | null;
    focusStory: (token: string, story: string, frame?: string) => boolean;
    clearSelection?: () => void;
    selectionState: () => {
        story: string | null;
        /** The selection by its stops in this publication: its caret target, anchor and focus. */
        nativeSelection: {
            collapsed: boolean;
            target: number;
            anchor: number;
            focus: number;
        } | null;
        /** Where the selection's ends stand in the text, the same in any publication of its
         * revision; null without a selection. */
        places: readonly { target: number; page: number; logical: number; after: boolean }[] | null;
        /** Whether it came with a publication, as where the edit left it, and nothing has placed it
         * since. */
        brought: boolean;
        focusPage: number | null;
        pages: number;
    };
    deletionSelection: (
        token: string,
        forward: boolean,
        count: number,
        word?: boolean,
    ) => { target: string[]; action: number; consumed: number } | null;
    positionInput: (token: string) => boolean;
    pageSizes: () => readonly DrawnPage[];
    /** Moves the caret by a caret key carried while an edit landed, or one that waited for
     * pending pages (an arrow, Home, End, PageUp, PageDown, or Ctrl+A as `a` with `unit`); false
     * with no caret. Or takes a carried press in its turn; false when the text it was on has gone. */
    moveCaret?: (token: string, move: CaretMove) => boolean;
    /** A right click on text for the text menu: the caret where it was made, as a press puts it,
     * unless it falls on the selection, at once or in its turn behind what waits; false where the
     * page takes no press. */
    menuPress?: (token: string, event: MouseEvent) => boolean;
    /** Moves the presses still waiting with the text of the page shown (`CaretMove.press`);
     * `anywhere` after a command that need not act at the caret. */
    carryPresses?: (token: string, presses: object[], anywhere?: boolean) => void;
    /** The place in the text at a point of the window, on this page's paint or on what it last
     * showed; null on no text. */
    placeAt?: (x: number, y: number) => object | null;
    /** A press taken still down drags its selection's end to a point of the window, where its
     * pointer is now `down` or has come up. */
    dragTo?: (token: string, x: number, y: number, pointer: number, down: boolean) => void;
    /** The page still pending a deletion from the caret (`forward`: Delete) reaches, or null. */
    deletionWaits?: (token: string, forward: boolean, word?: boolean) => number | null;
    inspectionSelection: (token: string) => string[] | null;
    /** Moves the selection to native stops, in view; the keyboard comes too unless `take` is
     * false. */
    revealSelection: (
        token: string,
        target: string,
        anchor: string,
        focus: string,
        take?: boolean,
    ) => boolean;
    /** Find's matches as [anchor, focus] stops, painted under the selection; [] clears them. */
    findHighlights?: (token: string, ranges: readonly (readonly [string, string])[]) => void;
    identity: { revision: string; publication: string; resources: string; generation: string };
    focusInput: (token: string) => boolean;
    /** The keyboard to the page's caret, or a caret placed at the first editable text when
     * there is none; with `take` false the caret shows without the keyboard. */
    focusOwner: (token: string, take?: boolean) => boolean;
    /** The caret at the start of page `page`'s header or footer text, or held in its margin
     * where the page shows none (EDITING "Headers and footers on the page"). */
    marginAt?: (token: string, page: number, field: MarginField) => boolean;
    /** The text position under client point (x, y) as a collapsed edit target of this
     * publication, with the drop caret drawn there and the selection left as it is; null (no
     * point, or no editable text there) takes the drop caret away. */
    dropAt?: (token: string, x: number | null, y: number | null) => string[] | null;
    commandSelection: (token: string) => string[] | null;
    publication: string;
    isActive: () => boolean;
    /** The exact pages before the first pending one, of how many; null when every page is exact
     * (PUBLISHING "Pending pages"). */
    pendingPages?: () => { exact: number; pages: number } | null;
    /** Whether a page at most `beside` pages from the view, or one from `first` to before `end`,
     * is left pending. */
    pendingNear?: (beside: number, first: number, end: number) => boolean;
    /** The pages the selection starts and ends on, counted from one; 0 for none. */
    selectionPages?: () => [number, number];
    /** Whether a held button goes on extending the selection. */
    dragging?: () => boolean;
    retire: (token: string, keepPaint?: boolean) => boolean;
    adopted: (token: string, activate?: boolean, restore?: boolean, follow?: boolean) => boolean;
    cancelInput: (token: string) => boolean;
    inputReady?: (token: string) => boolean;
    setFrameMap?: (
        token: string,
        frames: FrameTextState[] | null,
        refused: (frame: string | null) => void,
    ) => void;
    observe: () => any;
    /** Draws the problem marks (core/problem_marks.ts), with `boxes` the marks of problems no
     * text stands in for. */
    problemMarks?: (
        token: string,
        typing: boolean,
        sourceCaret: () => number | null,
        boxes?: readonly MarkBox[],
    ) => void;
};
/** A page's width and height and its margins, inches. */
export type PageMargins = {
    width: number;
    height: number;
    top: number;
    right: number;
    bottom: number;
    left: number;
};
/** A run of glyphs along one baseline of a page, in page inches: its height is its tallest
 * glyph's, its colour its first one's. */
export type PageLine = readonly [
    start: number,
    end: number,
    baseline: number,
    height: number,
    colour: string,
];
/** What of a page is no text: its markup, and the definitions of the pictures it places. */
export interface PageShapes {
    readonly markup: string;
    readonly pictures: ReadonlyMap<string, Element>;
}
/** A problem's box on the page (protocol's ProblemMark), with the UTF-8 range of the source its
 * problem names, [start, length], which a click on it offers. */
export type MarkBox = ProblemMark & { invocation: [number, number] };
declare global {
    interface Window {
        litrynGlyphRescale?: (zoom: number) => void;
        litrynPreviewInstallation?: {
            version: number;
            visualMetadata?: number;
            sections?: number;
            cancel: () => void;
            frameRuns?: (
                publication: string,
                page: number,
            ) => { paint: number; glyphs: number; rules: number }[] | null;
            framePaints?: (
                publication: string,
                page: number,
            ) => { paint: number; source: number }[] | null;
            hideGlyphs?: (publication: string, page: number, indices: number[]) => boolean;
            stage: (
                html: string | import('./publication').PublicationSections,
                url: string,
                expected: { document: string; revision: string; publication: string },
            ) => Promise<null | {
                preview: NativePreview;
                stats: {
                    pages: number;
                    reusedPages: number;
                    parsedPages: number;
                    reusedOutlines: number;
                };
                cancel: () => void;
                commit: () => unknown;
            }>;
        };
        /** A page's text lines and the rest of its paint, for its Pages thumbnail; null while the
         * page holds no paint of that publication. */
        litrynPageLines?: (publication: string, page: number) => PageLine[] | null;
        litrynPageShapes?: (publication: string, page: number) => PageShapes | null;
        litrynPreview?: NativePreview;
        litrynPreviewReady?: Promise<void>;
        litrynPreviewLifecycle?: { retire: () => void };
        litrynEditorFrame?: {
            createInspectionEngine: () => Promise<any>;
            discardInspectionEngine: (engine: unknown) => void;
            readerVerify: boolean;
            pointer: (frame: Window) => void;
            report: (frame: Window, text: string) => void;
            submit: (
                frame: Window,
                target: string[],
                action: number,
                text: string,
                typed?: boolean,
                word?: boolean,
                release?: () => void,
                source?: string,
            ) => Promise<{ committed: boolean; continuing?: boolean }>;
            /** Copy, or Cut, of the selection, in its turn among the keys typed. */
            clipboard: (frame: Window, cut: boolean) => Promise<void>;
            /** The page's selection moved: by the person's own press or key on the page
             * (`person`), which takes the editor's pane, or by the page itself (a restore on
             * install or adoption, a reveal, a placement the editor asked for), which leaves the
             * pane where it is; false when the page leaves the keyboard where the person put it (a
             * field of the shell). */
            selection: (frame: Window, person: boolean) => boolean;
            /** The page's caret was taken away: a press on no text, Escape, an object chosen. */
            dropped: (frame: Window) => void;
            /** Whether a press is handed over (`pending`) though nothing typed waits: what was
             * set on the paragraph it leaves goes before what follows it, and a press carried
             * drags on over the page that brings. */
            carries: (frame: Window) => boolean;
            history: (frame: Window, redo: boolean) => void;
            keydown: (frame: Window, event: KeyboardEvent) => boolean;
            defer: (frame: Window, action: number, word?: boolean) => void;
            /** Whether the continuation holds input typed while an edit lands. */
            continuing: (frame: Window) => boolean;
            /** Input given while an edit lands: text, a paste, an action, a deletion by word, a
             * caret key or press, or a cancel. */
            pending: (frame: Window, kind: string, value?: unknown) => void;
            /** Whether the session answers work (a render, a completion of pages) that leaves the
             * text shown as it is: an edit made meanwhile waits for the page it brings. */
            settling: (frame: Window) => boolean;
            /** A caret key (`move`) or a deletion (`action`, 0 for none) that reaches a page
             * still pending, `ask` the page a deletion reaches (a move names its own): made once
             * that page is exact, before what is typed after it. */
            complete: (frame: Window, kind: string, value: unknown, ask?: number) => void;
            /** Whether the view, still, holds a page left pending: told after each installation
             * and each still view (PUBLISHING "Pending pages"). */
            viewed?: (frame: Window, pending: boolean) => void;
            ready: (frame: Window) => void;
            /** A key typed on the page, for the editor's typing rest (core/typing_rest.ts). */
            typed: (frame: Window, kind: TypedKind) => void;
            /** A problem's mark clicked at a client point: its UTF-8 source range. */
            problem: (frame: Window, invocation: [number, number], x: number, y: number) => void;
            /** Page `page`'s size and margins, inches; null before the editor read them. */
            margins: (frame: Window, page: number) => PageMargins | null;
            /** Text typed on page `page` whose header or footer shows none or nothing. */
            marginTyped: (frame: Window, page: number, field: MarginField, text: string) => void;
        };
        showSaveFilePicker?: (options: unknown) => Promise<{
            name?: string;
            createWritable: () => Promise<{
                write: (data: Uint8Array) => Promise<void>;
                close: () => Promise<void>;
            }>;
        }>;
    }
}

declare global {
    interface Window {
        litrynFullPublication?: boolean;
        /** Pages left pending stay so until the next turn of the session's queue: no completion
         * is asked for meanwhile (core/session_queue.ts), so a check can see them. */
        litrynCompletionHeld?: boolean;
        /** The preview's viewport: its first page and its last plus one, 0 before a page is
         * shown (app/native_viewport.js); `litryn-viewed` is sent when they are others. */
        litrynViewport?: () => readonly [number, number];
        /** The pending destination and nearby pages a minimal scroll could expose. */
        litrynRevealWindow?: (page: number) => [number, number] | null;
        /** The press just made on the page brought the text `to` of the one `from`, each a
         * document and its revision: the next one there still counts on from it. */
        litrynPressBrought?: (from: string, to: string) => void;
        /** Whether the view still owes the person their caret: each thing they do asks for it, a
         * scroll or zoom after that ends it (app/evaluated_preview.js). */
        litrynView?: {
            act(): void;
            leave(): void;
            /** Whether the person scrolled or zoomed since they last asked for the caret. */
            left(): boolean;
            /** The editor itself moved the view. */
            placed(): void;
            state(): number[];
            follow(state: number[]): void;
        };
        /** The page's caret layer (app/native_caret.js). */
        litrynCaret?: {
            typed(kind: TypedKind): void;
            /** Typing rested: the caret blinks again from its shown phase. */
            rested(): void;
            state(): { x: number; y: number; height: number } | null;
        };
    }
}
