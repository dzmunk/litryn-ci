import type { FrameTextState } from './composition_geometry';
// Private native preview bridge. Dynamic Wasm observations stay at this boundary.
export type NativePreview = {
    publishing: () => readonly { readonly id: string; readonly overset: boolean }[] | null;
    storage: () => Record<string, unknown>;
    planReuse: () => number[] | null;
    focusStory: (token: string, story: string, frame?: string) => boolean;
    clearSelection?: () => void;
    selectionState: () => {
        story: string | null;
        nativeSelection: { collapsed: boolean } | null;
        focusPage: number | null;
        pages: number;
    };
    deletionSelection: (
        token: string,
        forward: boolean,
        count: number,
    ) => { target: string[]; action: number; consumed: number } | null;
    positionInput: (token: string) => boolean;
    inspectionSelection: (token: string) => string[] | null;
    revealSelection: (token: string, target: string, anchor: string, focus: string) => boolean;
    identity: { revision: string; publication: string; resources: string; generation: string };
    focusInput: (token: string) => boolean;
    focusOwner: (token: string) => boolean;
    commandSelection: (token: string) => string[] | null;
    publication: string;
    isActive: () => boolean;
    retire: (token: string, keepPaint?: boolean) => boolean;
    adopted: (token: string, activate?: boolean, restore?: boolean) => boolean;
    cancelInput: (token: string) => boolean;
    inputReady?: (token: string) => boolean;
    setFrameMap?: (
        token: string,
        frames: FrameTextState[] | null,
        refused: (frame: string | null) => void,
    ) => void;
    observe: () => any;
};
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
            ) => Promise<{ committed: boolean; continuing?: boolean }>;
            clipboard: (frame: Window, target: string[], cut: boolean) => Promise<void>;
            selection: (frame: Window) => void;
            history: (frame: Window, redo: boolean) => void;
            keydown: (frame: Window, event: KeyboardEvent) => boolean;
            defer: (frame: Window, action: number) => void;
            ready: (frame: Window) => void;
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

export interface NativeEditContext extends EventTarget {
    readonly text: string;
    updateText(start: number, end: number, text: string): void;
    updateSelection(start: number, end: number): void;
}
export type NativeInputSink = HTMLElement & { value?: string; editContext?: NativeEditContext };
export function editContextConstructor(win: Window): (new () => NativeEditContext) | undefined {
    return (win as unknown as { EditContext?: new () => NativeEditContext }).EditContext;
}
export function nativeTextUpdate(event: Event) {
    const value = event as Event & {
        updateRangeStart?: unknown;
        updateRangeEnd?: unknown;
        text?: unknown;
    };
    return typeof value.updateRangeStart === 'number' &&
        typeof value.updateRangeEnd === 'number' &&
        typeof value.text === 'string'
        ? {
              isTrusted: value.isTrusted,
              updateRangeStart: value.updateRangeStart,
              updateRangeEnd: value.updateRangeEnd,
              text: value.text,
          }
        : null;
}
declare global {
    interface Window {
        litrynFullPublication?: boolean;
    }
}
