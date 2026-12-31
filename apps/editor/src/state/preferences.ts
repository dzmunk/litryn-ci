// The workspace's choices kept per browser (docs/EDITOR_APP.md, "One state owner"): the
// workspace, its rulers and Source wrapping, theme, format of generated declarations, caret blink
// and motion, the left panel's tab and the Properties sections left open or closed, never in source,
// history or the project.
// Browser storage is optional: without it the choices last until the tab closes.
import type {
    LeftTab,
    SourceFormat,
    ThemeChoice,
    WorkspaceName,
    WorkspaceState,
} from './workspace_state';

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
    | 'rulers'
    | 'wrapSource'
    | 'steadyCaret'
    | 'animateCaret'
    | 'leftTab'
    | 'toggled'
>;
/** At most this many sections are kept, each key at most `KEY_LENGTH` long. */
export const TOGGLED_KEPT = 64;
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
    for (const choice of ['rulers', 'wrapSource'] as const) {
        const each = kept[choice] as Record<string, unknown> | null | undefined;
        if (WORKSPACES.every((name) => typeof each?.[name] === 'boolean'))
            out[choice] = each as Kept[typeof choice];
    }
    if (typeof kept.steadyCaret === 'boolean') out.steadyCaret = kept.steadyCaret;
    if (typeof kept.animateCaret === 'boolean') out.animateCaret = kept.animateCaret;
    if (LEFT_TABS.includes(kept.leftTab as LeftTab)) out.leftTab = kept.leftTab as LeftTab;
    if (Array.isArray(kept.toggled))
        out.toggled = kept.toggled
            .filter((key): key is string => typeof key === 'string' && key.length <= KEY_LENGTH)
            .slice(-TOGGLED_KEPT);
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
                rulers: state.rulers,
                wrapSource: state.wrapSource,
                steadyCaret: state.steadyCaret,
                animateCaret: state.animateCaret,
                leftTab: state.leftTab,
                toggled: state.toggled,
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

/** This tab's own storage, which a reload keeps and another tab never reads, or null where the
 * page may not use it. */
export function tabStorage(): Storage | null {
    try {
        return globalThis.sessionStorage ?? null;
    } catch {
        return null;
    }
}
