// A Layers row's controls (docs/EDITOR_APP.md "GUI controls"): its Hide and Lock icons, which
// stay in this workspace, and its context menu (Shift+F10 on its row), the verbs Layers' row of
// icons does not show, on that row's object.
import { button } from '../kit/button';
import { contextMenu } from '../kit/menu';

type LayerVerb = 'reveal' | 'front' | 'back' | 'rename' | 'move' | 'into';

const pressed = (control: HTMLButtonElement, on: boolean) => {
    control.setAttribute('aria-pressed', String(on));
    return control;
};

/** Hide `name`, or Show it while `hidden`. */
export function eyeButton(hidden: boolean, name: string, onToggle: () => void, title?: string) {
    const label = `${hidden ? 'Show' : 'Hide'} ${name}`;
    const icon = hidden ? 'eye-off' : 'eye';
    const variant = 'quiet';
    const control = button({
        test: 'layers.visibility',
        label,
        icon,
        iconOnly: true,
        variant,
        title,
    });
    control.addEventListener('click', onToggle);
    return pressed(control, hidden);
}

/** Lock `name`, or Unlock it while `locked`. */
export function lockButton(locked: boolean, name: string, onToggle: () => void, title?: string) {
    const label = `${locked ? 'Unlock' : 'Lock'} ${name}`;
    const icon = locked ? 'lock' : 'lock-open';
    const variant = 'quiet';
    const control = button({ test: 'layers.lock', label, icon, iconOnly: true, variant, title });
    control.addEventListener('click', onToggle);
    return pressed(control, locked);
}

/** Installs the menu on `pick`, the row's button; `act` chooses the row, then does the verb.
 * Rename… is off, `unnamed` its reason, for an object written without an id. */
export function layerRowMenu(
    pick: HTMLButtonElement,
    unnamed: string | undefined,
    act: (verb: LayerVerb) => void,
) {
    const verb = (name: LayerVerb) => ({ onSelect: () => act(name) });
    contextMenu(
        pick,
        pick.textContent ?? '',
        () => [
            { ...verb('reveal'), label: 'Show in Source', test: 'layers.menu-reveal' },
            { ...verb('front'), label: 'Bring to Front', test: 'layers.menu-front' },
            { ...verb('back'), label: 'Send to Back', test: 'layers.menu-back' },
            {
                ...verb('rename'),
                label: 'Rename…',
                test: 'layers.menu-rename',
                ...(unnamed ? { disabled: true, reason: unnamed } : {}),
            },
            { ...verb('move'), label: 'Move By…', test: 'layers.menu-move' },
            { ...verb('into'), label: 'Move Into Group…', test: 'layers.menu-into' },
        ],
        { test: 'layers.menu' },
    );
}

/* Front at the top: reverse sibling order at every level, keeping each subtree together. */
export function frontFirst<Layer extends { depth: number }>(rows: Layer[]) {
    type Item = { layer: Layer; children: Item[] };
    const top: Item[] = [];
    const stack: Item[] = [];
    for (const layer of rows) {
        const item: Item = { layer, children: [] };
        while (stack.length && stack[stack.length - 1].layer.depth >= layer.depth) stack.pop();
        (stack.length ? stack[stack.length - 1].children : top).push(item);
        stack.push(item);
    }
    const out: Layer[] = [];
    const visit = (items: Item[]) => {
        for (const item of [...items].reverse()) {
            out.push(item.layer);
            visit(item.children);
        }
    };
    visit(top);
    return out;
}
