// Writing and Design are two workspaces on one document: a browser-local preference,
// never source, history, project data or a composition input.
export type WorkspaceView = 'writing' | 'design';
const KEY = 'litryn-workspace-view';
let view: WorkspaceView = 'design';
try {
    if (localStorage.getItem(KEY) === 'writing') view = 'writing';
} catch {
    /* Browser storage is optional. */
}
export function workspaceView() {
    return view;
}
function apply() {
    document.body.dataset.workspaceView = view;
    document
        .querySelectorAll<HTMLButtonElement>('[data-workspace-view]')
        .forEach((button) =>
            button.setAttribute('aria-pressed', String(button.dataset.workspaceView === view)),
        );
}
export function setWorkspaceView(value: WorkspaceView) {
    view = value;
    apply();
    try {
        localStorage.setItem(KEY, value);
    } catch {
        /* Keep this tab's choice. */
    }
}
export function initWorkspaceView(onChange: (view: WorkspaceView) => void) {
    apply();
    document.querySelectorAll<HTMLButtonElement>('[data-workspace-view]').forEach((button) =>
        button.addEventListener('click', () => {
            setWorkspaceView(button.dataset.workspaceView as WorkspaceView);
            onChange(view);
        }),
    );
}
