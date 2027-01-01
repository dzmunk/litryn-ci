// The menu bar: the brand, the menus from the registry, the document's name and save state, Undo
// and Redo, and the view switches: source pane and workspace (the theme is View › Theme). Menus
// and buttons follow the state their commands show, so Undo is enabled as soon as the session can
// take it.
import './menu_bar.css';
import { menuBar as menuLayout, type MenuCommand } from '../../commands/menus';
import type { EditorState } from '../../state/slices';
import type { WorkspaceName } from '../../state/workspace_state';
import { type KitButton, button } from '../kit/button';
import { make } from '../kit/dom';
import { prependIcon } from '../kit/icons';
import type { MenuItem } from '../kit/menu';
import { menuBar, type KitMenuBar } from '../kit/menu_bar';
import { segmented } from '../kit/segmented';
import { saysWhole } from '../kit/tooltip';
import { type UiContext, runCommand } from './context';

interface MenuBarComponent {
    readonly root: HTMLElement;
    /** The document name, renamed in place (the file service owns its value). */
    readonly name: HTMLInputElement;
    readonly menus: KitMenuBar;
    destroy(): void;
}

/** The items of a menu of commands, each as the registry presents it now. */
export function menuItems(
    ui: UiContext,
    commands: readonly MenuCommand[],
    state: EditorState,
    toolbar = false,
): MenuItem[] {
    return commands.map((command) => {
        if (command === '-') return 'separator';
        const id = typeof command === 'string' ? command : command.id;
        const shown = ui.commands.present(id, state);
        const spec = ui.commands.spec(id);
        return {
            label: shown.label,
            shortcut: shown.shortcut,
            disabled: shown.disabled,
            says: shown.says,
            hidden: shown.hidden,
            ...(shown.checked === undefined ? {} : { checked: shown.checked }),
            ...(toolbar ? { returns: true } : { test: spec?.menuTest }),
            command: id,
            ...(typeof command === 'string'
                ? { onSelect: () => runCommand(ui, id) }
                : { items: menuItems(ui, command.items, state, toolbar) }),
        };
    });
}

const SAVE_STATES: Record<EditorState['session']['standing'], string> = {
    saved: 'Saved',
    exported: 'Exported copy · no linked file',
    new: 'No file yet',
    opened: 'No changes',
    changed: 'Unsaved changes',
};

function saveText(s: EditorState['session']) {
    if (!s.document) return 'Connecting…';
    return SAVE_STATES[s.pending ? 'changed' : s.standing];
}

function nameField() {
    const input = make('input', 'menu-bar__name');
    input.dataset.test = 'file.name';
    input.setAttribute('aria-label', 'Document filename');
    saysWhole(input);
    input.spellcheck = false;
    input.autocomplete = 'off';
    input.value = 'Untitled.litryn';
    return input;
}

function workspaceSwitch(ui: UiContext) {
    return segmented({
        label: 'Workspace',
        choices: [
            { value: 'write', label: 'Write', test: 'view.workspace-write' },
            { value: 'design', label: 'Design', test: 'view.workspace-design' },
            { value: 'review', label: 'Review', test: 'view.workspace-review' },
        ],
        value: ui.store.get().workspace.workspace,
        onChange: (value) => runCommand(ui, `view.workspace-${value as WorkspaceName}`),
    });
}

// The source pane beside the page: pressed while it is open.
function sourceToggle(ui: UiContext) {
    const toggle = button({
        label: 'Source Pane',
        icon: 'code-xml',
        iconOnly: true,
        variant: 'quiet',
        test: 'view.source-pane',
        title: ui.commands.title('view.source-pane'),
        onClick: () => runCommand(ui, 'view.source-pane'),
    });
    toggle.setAttribute('aria-pressed', 'false');
    return toggle;
}

/** Undo and Redo enabled as their commands are. */
function historyShown(ui: UiContext, undo: KitButton, redo: KitButton) {
    const state = ui.store.get();
    undo.setDisabled(ui.commands.present('edit.undo', state).disabled);
    redo.setDisabled(ui.commands.present('edit.redo', state).disabled);
}

/** The document's name, then its save state. */
function titleBlock() {
    const name = nameField();
    const saved = make('span', 'menu-bar__saved');
    saved.dataset.test = 'status.save-state';
    saved.setAttribute('role', 'status');
    const title = make('div', 'menu-bar__title');
    title.append(name, saved);
    return { title, name, saved };
}

/** Undo or Redo as an icon; it keeps the keyboard where it was. */
function historyButton(ui: UiContext, id: 'edit.undo' | 'edit.redo') {
    const b = button({
        label: ui.commands.spec(id)!.label,
        icon: id === 'edit.undo' ? 'undo' : 'redo',
        iconOnly: true,
        variant: 'quiet',
        title: ui.commands.title(id),
        onClick: () => runCommand(ui, id),
    });
    b.addEventListener('pointerdown', (event) => event.preventDefault());
    return b;
}

/** Gives the title its own row while, centred over the bar, it would touch the menus or the view
 * switches: the extents compared are the same in either layout, so the choice never flips back. */
function placeTitle(
    root: HTMLElement,
    menus: HTMLElement,
    views: HTMLElement,
    name: HTMLElement,
    saved: HTMLElement,
) {
    const gap = 8;
    const place = () => {
        const bar = root.getBoundingClientRect();
        const width = saved.getBoundingClientRect().right - name.getBoundingClientRect().left;
        const left = bar.left + (bar.width - width) / 2;
        const touches =
            left < menus.getBoundingClientRect().right + gap ||
            left + width > (views.firstElementChild ?? views).getBoundingClientRect().left - gap;
        root.classList.toggle('menu-bar--title-row', touches);
    };
    const watch = new ResizeObserver(place);
    for (const e of [root, menus, name, saved]) watch.observe(e);
    return () => watch.disconnect();
}

/** The brand, a link home. */
function brandLink() {
    const brand = make('a', 'menu-bar__brand', 'Litryn');
    prependIcon(brand, 'brand');
    brand.dataset.test = 'app.home';
    brand.href = './';
    brand.setAttribute('aria-label', 'Litryn Editor');
    return brand;
}

/** Undo, Redo, the source pane and the workspace switch, at the bar's end. */
function viewSwitches(ui: UiContext) {
    const views = make('div', 'menu-bar__views');
    const work = workspaceSwitch(ui);
    work.classList.add('menu-bar__work');
    const source = sourceToggle(ui);
    const undo = historyButton(ui, 'edit.undo');
    undo.dataset.test = 'menu-bar.undo';
    const redo = historyButton(ui, 'edit.redo');
    redo.dataset.test = 'menu-bar.redo';
    views.append(undo, redo, make('span', 'menu-bar__rule'), source, work);
    return { views, work, source, undo, redo };
}

/** Keeps the menus' items, Undo and Redo as their commands' states are. */
function followCommands(ui: UiContext, menus: KitMenuBar, undo: KitButton, redo: KitButton) {
    const shown = () => {
        menus.refresh();
        historyShown(ui, undo, redo);
    };
    return [
        // The facts the commands' states read: not the publication, which changes most often.
        ui.store.watch(
            (s) => [s.session, s.selection, s.workspace] as const,
            shown,
            (a, b) => a.every((part, k) => part === b[k]),
        ),
        // What an object chosen is, is read after the choice: an open menu follows that too, and
        // one that opens asks for it.
        ui.store.watch(
            (s) => s.model,
            () => {
                if (menus.isOpen) menus.refresh();
            },
        ),
    ];
}

export function createMenuBar(ui: UiContext): MenuBarComponent {
    const root = make('div', 'menu-bar');
    root.setAttribute('role', 'banner');
    const menus = menuBar({
        label: 'Application',
        menus: menuLayout.map((menu) => ({
            label: menu.label,
            test: menu.test,
            items: () => menuItems(ui, menu.items, ui.store.get()),
        })),
    });
    const { title, name, saved } = titleBlock();
    const { views, work, source, undo, redo } = viewSwitches(ui);
    root.append(brandLink(), menus, title, views);
    const unwatch = [
        placeTitle(root, menus, views, name, saved),
        ...followCommands(ui, menus, undo, redo),
        ui.store.watch(
            (s) => s.workspace.workspace,
            (value) => (work.value = value),
        ),
        ui.store.watch(
            (s) => s.workspace.sourcePane,
            (open) => source.setAttribute('aria-pressed', String(open)),
        ),
        ui.store.watch(
            (s) => s.session,
            (s) => {
                const text = saveText(s);
                if (saved.textContent !== text) saved.textContent = text;
            },
        ),
    ];
    return { root, name, menus, destroy: () => unwatch.forEach((stop) => stop()) };
}
