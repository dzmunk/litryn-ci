// The Outline's tree (docs/EDITOR_APP.md "GUI controls"): the headings by level, each tagged H1 to
// H6 and open at first, then Tables and Figures as closed groups. The caret's entry is the
// selected row. A row's context menu (Shift+F10 on the tree) shows the entry in Source or inserts
// a reference to it at the caret, which stays where it was.
import { say } from '../../messages/say';
import { contextMenu } from '../kit/menu';
import { type TreeNode, tree } from '../kit/tree';

/** What the tree shows of an Outline entry. */
interface OutlineRow {
    kind: 'heading' | 'figure' | 'table';
    level: number;
    label: string;
    reading: boolean;
    generated: boolean;
}

interface OutlineTreeOptions {
    /** The entry at `index` chosen in the tree. */
    choose(index: number): void;
    /** The entry at `index` shown in Source. */
    reveal(index: number): void;
    /** A reference to the entry at `index` inserted at the caret. */
    refer(index: number): void;
}

function nodes(rows: readonly OutlineRow[]) {
    const top: TreeNode[] = [],
        groups = { table: [] as TreeNode[], figure: [] as TreeNode[] },
        open: { level: number; node: TreeNode }[] = [];
    rows.forEach((row, i) => {
        const tag = row.kind === 'heading' ? `H${Math.min(6, Math.max(1, row.level))}` : '';
        const node: TreeNode = {
            key: String(i),
            label: row.label,
            detail: row.reading ? tag : [tag, 'not in reading order'].filter(Boolean).join(' · '),
        };
        if (row.kind !== 'heading') return void groups[row.kind].push(node);
        // A heading goes under the nearest heading before it of a higher level.
        while (open.length && open.at(-1)!.level >= row.level) open.pop();
        const parent = open.at(-1)?.node;
        if (parent) {
            (parent.children ??= []).push(node);
            parent.open = true;
        } else top.push(node);
        open.push({ level: row.level, node });
    });
    for (const [key, label] of [
        ['table', 'Tables'],
        ['figure', 'Figures'],
    ] as const)
        if (groups[key].length)
            top.push({
                key: `${key}s`,
                label,
                detail: String(groups[key].length),
                children: groups[key],
            });
    return top;
}

const entry = (key: string | null | undefined) => (key && /^\d+$/.test(key) ? Number(key) : null);

/** A row's context menu: Show in Source, and Insert Reference unless the entry is generated. */
function entryMenu(
    box: ReturnType<typeof tree>,
    options: OutlineTreeOptions,
    generated: (index: number) => boolean,
) {
    // The row the menu is for: the one under the pointer, or the selected one from the keyboard.
    let menuFor: number | null = null;
    box.addEventListener(
        'contextmenu',
        (event) => {
            const row = (event.target as Element).closest<HTMLElement>('[role=treeitem]');
            menuFor = entry(row?.dataset.testKey);
        },
        true,
    );
    box.addEventListener('keydown', () => (menuFor = entry(box.selected)), true);
    contextMenu(
        box,
        'Outline entry',
        () => {
            const at = menuFor;
            if (at === null) return [];
            return [
                {
                    label: 'Show in Source',
                    test: 'outline.menu-reveal',
                    onSelect: () => options.reveal(at),
                },
                {
                    label: 'Insert Reference at the Caret',
                    test: 'outline.reference',
                    disabled: generated(at),
                    reason: say('outline.generated-reference'),
                    onSelect: () => options.refer(at),
                },
            ];
        },
        { test: 'outline.menu' },
    );
}

export function outlineTree(options: OutlineTreeOptions) {
    let rows: readonly OutlineRow[] = [];
    const box = tree({
        label: 'Outline',
        test: 'outline.list',
        rowTest: 'outline.entry',
        onSelect: (key) => {
            const at = entry(key);
            if (at !== null) options.choose(at);
        },
    });
    entryMenu(box, options, (at) => rows[at]!.generated);
    // Typing changes the entries' places, rarely what the tree shows: rows the same as those
    // drawn are not drawn again.
    let drawn = '';
    return {
        element: box,
        show(next: readonly OutlineRow[]) {
            rows = next;
            const signature = JSON.stringify(
                rows.map((r) => [r.kind, r.level, r.label, r.reading, r.generated]),
            );
            if (signature === drawn) return;
            drawn = signature;
            box.setNodes(nodes(rows));
        },
        /** The caret's entry, or none, as the selected row. */
        highlight(index: number | null) {
            const key = index === null ? null : String(index);
            if (box.selected !== key) box.selected = key;
        },
    };
}

export type OutlineTree = ReturnType<typeof outlineTree>;
