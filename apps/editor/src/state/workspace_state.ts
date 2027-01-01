// The workspace's own state (the store's `workspace` slice): never source, history or project data.
// What of it a browser keeps is preferences.ts's.
export type WorkspaceName = 'write' | 'design' | 'review';
/** The left panel's tabs. */
export type LeftTab = 'pages' | 'layers' | 'outline';
export type ThemeChoice = 'system' | 'light' | 'dark';
/** How the editor writes the declarations it generates (View › New Declarations). */
export type SourceFormat = 'readable' | 'compact';
/** The pages whole in their pane, or as wide as it. */
export type ZoomFit = 'page' | 'width';

export interface WorkspaceState {
    workspace: WorkspaceName;
    /** The workspace Review leaves for (Write or Design). */
    lastWorkspace: Exclude<WorkspaceName, 'review'>;
    theme: ThemeChoice;
    declarations: SourceFormat;
    /** View › Rulers: the workspaces whose canvas shows its rulers. */
    rulers: Readonly<Record<WorkspaceName, boolean>>;
    /** View › Wrap Lines in Source: the workspaces whose Source wraps its long lines. */
    wrapSource: Readonly<Record<WorkspaceName, boolean>>;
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
    /** The canvas zoom, and what it follows as the pane changes: null once a scale is chosen. */
    zoom: number;
    fit: ZoomFit | null;
    /** The Properties sections the person left otherwise than they open, each as `kind:title`
     * (Page:Composition): closed where it opens, open where it starts closed. */
    toggled: readonly string[];
    /** The style the Edit Style dialog shows, '' while it is closed. */
    editingStyle: string;
    /** File › Keep All Languages Offline, which the browser app's service worker keeps; null
     * where every language's patterns are at hand (the native host reads them from the release). */
    keepLanguages: boolean | null;
}

/** Whether the canvas shows its rulers: they are the workspace's in use. */
export const rulersShown = ({ workspace, rulers }: WorkspaceState) => rulers[workspace];
/** Whether Source wraps its long lines, in the workspace in use. */
export const sourceWraps = ({ workspace, wrapSource }: WorkspaceState) => wrapSource[workspace];

/** The workspace before anything is chosen. */
export const initialWorkspace = (): WorkspaceState => ({
    workspace: 'design',
    lastWorkspace: 'design',
    theme: 'system',
    declarations: 'readable',
    rulers: { write: false, design: true, review: false },
    wrapSource: { write: true, design: true, review: true },
    steadyCaret: false,
    animateCaret: true,
    leftTab: 'pages',
    sourcePane: false,
    baselineGrid: false,
    zoom: 1,
    fit: 'page',
    toggled: [],
    editingStyle: '',
    keepLanguages: null,
});
