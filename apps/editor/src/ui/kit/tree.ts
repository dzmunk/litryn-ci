// A tree (role=tree) of rows: each a list row with a disclosure and an indent per level. Up and
// Down move, Right expands or enters, Left collapses or goes to the parent, Home and End jump,
// Enter or a double click opens. Rows keep their key in data-test-key. With `onMove`, rows drag
// with a before, after or into indicator (tree_drop.ts).
import treeCss from './tree.css?text';
import { adoptSheet } from './adopt_sheet';
import { type Hooked, hooked, make, uid } from './dom';
import { prependIcon } from './icons';
import { saysWhole } from './tooltip';
import { type DropPosition, dropPosition } from './tree_drop';

// Only lazily loaded parts use this, so the shell's style.css does not carry its sheet.
adoptSheet(treeCss);

export type TreeNode = {
    key: string;
    label: string;
    detail?: string;
    icon?: string;
    /** Shown open, unless the person closed it. */
    open?: boolean;
    children?: TreeNode[];
};
type KitTree = HTMLElement & { setNodes(nodes: TreeNode[]): void; selected: string | null };
type TreeOptions = Hooked & {
    label: string;
    rowTest?: string;
    onSelect?: (key: string) => void;
    onOpen?: (key: string) => void;
    onMove?: (key: string, target: string, position: DropPosition) => void;
};
type Visible = { node: TreeNode; level: number; parent: string | null };
type TreeState = {
    box: KitTree;
    nodes: TreeNode[];
    open: Set<string>;
    /** The keys the person closed: a node given `open` stays closed. */
    shut: Set<string>;
    rows: Visible[];
    current: string | null;
    dragged: string | null;
    options: TreeOptions;
};

function visible(s: TreeState) {
    const out: Visible[] = [];
    const walk = (nodes: TreeNode[], level: number, parent: string | null) => {
        for (const node of nodes) {
            out.push({ node, level, parent });
            if (node.children?.length && s.open.has(node.key))
                walk(node.children, level + 1, node.key);
        }
    };
    walk(s.nodes, 1, null);
    return out;
}

function treeRow(s: TreeState, { node, level }: Visible) {
    const row = hooked(make('div', 'kit-tree__row'), s.options.rowTest);
    row.setAttribute('role', 'treeitem');
    row.setAttribute('aria-level', String(level));
    row.style.setProperty('--level', String(level - 1));
    row.dataset.testKey = node.key;
    row.id = uid('treeitem');
    row.setAttribute('aria-selected', String(node.key === s.current));
    const disclosure = make('span', 'kit-tree__disclosure');
    if (node.children?.length) {
        row.setAttribute('aria-expanded', String(s.open.has(node.key)));
        prependIcon(disclosure, 'chevron-right');
        disclosure.addEventListener('click', (event) => {
            event.stopPropagation();
            toggle(s, node.key);
        });
    }
    row.append(disclosure);
    if (node.icon) prependIcon(row, node.icon);
    const label = make('span', 'kit-tree__label', node.label);
    saysWhole(label);
    row.append(label);
    if (node.detail) row.append(make('span', 'kit-tree__detail', node.detail));
    row.addEventListener('click', () => select(s, node.key, true));
    row.addEventListener('dblclick', () => s.options.onOpen?.(node.key));
    if (s.options.onMove) dragRow(s, row, node);
    return row;
}

function render(s: TreeState) {
    s.rows = visible(s);
    s.box.replaceChildren(...s.rows.map((v) => treeRow(s, v)));
    select(s, s.current, false);
}

function toggle(s: TreeState, key: string, open = !s.open.has(key)) {
    if (open) {
        s.open.add(key);
        s.shut.delete(key);
    } else {
        s.open.delete(key);
        s.shut.add(key);
    }
    render(s);
}

function select(s: TreeState, key: string | null, person: boolean) {
    s.current = key;
    // Focus stays on the tree; the selected row is its active descendant, as in list.ts.
    s.box.removeAttribute('aria-activedescendant');
    for (const row of s.box.children as HTMLCollectionOf<HTMLElement>) {
        const on = row.dataset.testKey === key;
        row.setAttribute('aria-selected', String(on));
        if (on) {
            s.box.setAttribute('aria-activedescendant', row.id);
            row.scrollIntoView({ block: 'nearest' });
        }
    }
    if (person && key !== null) s.options.onSelect?.(key);
}

function keys(s: TreeState, event: KeyboardEvent) {
    const at = s.rows.findIndex((v) => v.node.key === s.current);
    const here = s.rows[at];
    const go = (k: number) =>
        select(s, s.rows[Math.max(0, Math.min(k, s.rows.length - 1))]?.node.key ?? null, true);
    if (event.key === 'ArrowDown') go(at + 1);
    else if (event.key === 'ArrowUp') go(Math.max(at - 1, 0));
    else if (event.key === 'Home') go(0);
    else if (event.key === 'End') go(s.rows.length - 1);
    else if (event.key === 'ArrowRight' && here?.node.children?.length)
        s.open.has(here.node.key) ? go(at + 1) : toggle(s, here.node.key, true);
    else if (event.key === 'ArrowLeft' && here)
        here.node.children?.length && s.open.has(here.node.key)
            ? toggle(s, here.node.key, false)
            : here.parent !== null && select(s, here.parent, true);
    else if (event.key === 'Enter' && here) s.options.onOpen?.(here.node.key);
    else return;
    event.preventDefault();
}

function dragRow(s: TreeState, row: HTMLElement, node: TreeNode) {
    row.draggable = true;
    row.addEventListener('dragstart', (event) => {
        s.dragged = node.key;
        event.dataTransfer?.setData('text/plain', node.key);
    });
    const position = (event: DragEvent) =>
        dropPosition(event.offsetY, row.offsetHeight, !!node.children);
    row.addEventListener('dragover', (event) => {
        if (s.dragged === null || s.dragged === node.key) return;
        event.preventDefault();
        row.dataset.drop = position(event);
    });
    row.addEventListener('dragleave', () => delete row.dataset.drop);
    row.addEventListener('drop', (event) => {
        delete row.dataset.drop;
        if (s.dragged === null || s.dragged === node.key) return;
        event.preventDefault();
        s.options.onMove?.(s.dragged, node.key, position(event));
        s.dragged = null;
    });
}

export function tree(options: TreeOptions): KitTree {
    const box = hooked(make('div', 'kit-tree'), options.test) as unknown as KitTree;
    box.setAttribute('role', 'tree');
    box.setAttribute('aria-label', options.label);
    box.tabIndex = 0;
    const s: TreeState = {
        box,
        nodes: [],
        open: new Set(),
        shut: new Set(),
        rows: [],
        current: null,
        dragged: null,
        options,
    };
    box.setNodes = (nodes) => {
        s.nodes = nodes;
        const learn = (list: TreeNode[]) =>
            list.forEach((node) => {
                if (node.open && !s.shut.has(node.key)) s.open.add(node.key);
                learn(node.children ?? []);
            });
        learn(nodes);
        render(s);
    };
    Object.defineProperty(box, 'selected', {
        get: () => s.current,
        set: (key: string | null) => select(s, key, false),
    });
    box.addEventListener('keydown', (event) => keys(s, event));
    return box;
}
