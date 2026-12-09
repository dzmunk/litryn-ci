// The workspace's choices kept per browser (docs/EDITOR_APP.md, "One state owner"): the
// workspace, the theme, the format of generated declarations, the caret's blink and motion, the
// left panel's tab and Properties' collapsed sections, never in source, history or the project.
// Browser storage is optional: without it the choices last until the tab closes.
import type { LeftTab, SourceFormat, ThemeChoice, WorkspaceName, WorkspaceState } from './slices';

const KEY = 'litryn-workspace';
const WORKSPACES: readonly WorkspaceName[] = ['write', 'design', 'review'];
const THEMES: readonly ThemeChoice[] = ['system', 'light', 'dark'];
const LEFT_TABS: readonly LeftTab[] = ['pages', 'layers', 'outline'];

type Kept = Pick<
    WorkspaceState,
    | 'workspace'
    | 'lastWorkspace'
    | 'theme'
    | 'declarations'
    | 'steadyCaret'
    | 'animateCaret'
    | 'leftTab'
    | 'collapsed'
>;
/** At most this many collapsed sections are kept, each key at most `KEY_LENGTH` long. */
export const COLLAPSED_KEPT = 64;
const KEY_LENGTH = 96;

/** The kept choices, each only when it is one the editor knows. */
export function loadPreferences(storage: Pick<Storage, 'getItem'> | null): Partial<Kept> {
    let kept: Record<string, unknown> = {};
    try {
        kept = JSON.parse(storage?.getItem(KEY) ?? '{}') ?? {};
    } catch {
        return {};
    }
    const out: Partial<Kept> = {};
    if (WORKSPACES.includes(kept.workspace as WorkspaceName))
        out.workspace = kept.workspace as WorkspaceName;
    if (kept.lastWorkspace === 'write' || kept.lastWorkspace === 'design')
        out.lastWorkspace = kept.lastWorkspace;
    if (THEMES.includes(kept.theme as ThemeChoice)) out.theme = kept.theme as ThemeChoice;
    if (kept.declarations === 'readable' || kept.declarations === 'compact')
        out.declarations = kept.declarations as SourceFormat;
    if (typeof kept.steadyCaret === 'boolean') out.steadyCaret = kept.steadyCaret;
    if (typeof kept.animateCaret === 'boolean') out.animateCaret = kept.animateCaret;
    if (LEFT_TABS.includes(kept.leftTab as LeftTab)) out.leftTab = kept.leftTab as LeftTab;
    if (Array.isArray(kept.collapsed))
        out.collapsed = kept.collapsed
            .filter((key): key is string => typeof key === 'string' && key.length <= KEY_LENGTH)
            .slice(-COLLAPSED_KEPT);
    return out;
}

export function savePreferences(storage: Pick<Storage, 'setItem'> | null, state: Kept) {
    try {
        storage?.setItem(
            KEY,
            JSON.stringify({
                workspace: state.workspace,
                lastWorkspace: state.lastWorkspace,
                theme: state.theme,
                declarations: state.declarations,
                steadyCaret: state.steadyCaret,
                animateCaret: state.animateCaret,
                leftTab: state.leftTab,
                collapsed: state.collapsed,
            }),
        );
    } catch {
        /* Keep this tab's choice. */
    }
}

/** The browser's storage, or null where the page may not use it. */
export function browserStorage(): Storage | null {
    try {
        return globalThis.localStorage ?? null;
    } catch {
        return null;
    }
}
