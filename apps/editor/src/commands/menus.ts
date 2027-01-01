// The menu bar: each menu's commands in order, '-' between groups. Menus are the
// index of every command; a label, its keys, its state and its item's hook come from the
// registry, so a menu names nothing a command does not.

/** An item of a menu: its command, '-' between groups, or a command that opens a menu of others
 * beside it. */
export type MenuCommand = string | { readonly id: string; readonly items: readonly string[] };

interface MenuLayout {
    label: string;
    /** The hook of the menu's button in the menu bar. */
    test: string;
    items: readonly MenuCommand[];
}

/** How text wraps the object selected. */
const wrapMenu: MenuCommand = {
    id: 'object-menu.wrap',
    items: [
        'object-menu.wrap-none',
        'object-menu.wrap-bounds',
        'object-menu.wrap-outline',
        'object-menu.wrap-jump',
        'object-menu.wrap-jump-column',
    ],
};

/** How the text of the table cells selected stands. */
const turnMenu: MenuCommand = {
    id: 'table.cell-rotation',
    items: [
        'cell-rotation.upright',
        'cell-rotation.left',
        'cell-rotation.over',
        'cell-rotation.right',
    ],
};

export const menuBar: readonly MenuLayout[] = [
    {
        label: 'File',
        test: 'menu.file',
        items: [
            'file.new',
            'file.open',
            'file.examples',
            '-',
            'file.save',
            'file.download-source',
            'file.save-project',
            '-',
            'file.export',
            'file.document-settings',
            'file.document-info',
            '-',
            'file.project-files',
            'file.keep-languages-offline',
        ],
    },
    {
        label: 'Edit',
        test: 'menu.edit',
        items: [
            'edit.undo',
            'edit.redo',
            '-',
            'edit.cut',
            'edit.copy',
            'edit.paste',
            'edit.select-all',
            '-',
            'edit.find',
            'edit.replace',
            '-',
            'source.show-declaration',
        ],
    },
    {
        label: 'Insert',
        test: 'menu.insert',
        items: [
            'insert.heading-1',
            'insert.heading-2',
            'insert.heading-3',
            'insert.list',
            'insert.numbered-list',
            'insert.quote',
            'insert.code',
            '-',
            'insert.link',
            'link.edit',
            'link.remove',
            'link.open',
            'insert.reference',
            'insert.page-reference',
            'insert.footnote',
            'insert.endnote',
            'insert.endnotes',
            '-',
            'insert.figure',
            'insert.artwork-figure',
            'insert.inline-image',
            'insert.inline-artwork',
            'insert.inline-shape',
            'insert.table',
            'insert.math',
            'insert.equation',
            '-',
            'insert.tab',
            'insert.discretionary-hyphen',
            'insert.page-break',
            'insert.column-break',
            'insert.frame-break',
            '-',
            'insert.page-number',
            'insert.header',
            'insert.footer',
            'insert.title',
            'insert.date',
            '-',
            'insert.contents',
            'insert.figure-contents',
            'insert.table-contents',
        ],
    },
    {
        label: 'Type',
        test: 'menu.type',
        items: [
            'format.strong',
            'format.emphasis',
            'format.underline',
            'format.strike',
            'format.superscript',
            'format.subscript',
            '-',
            'type.single',
            'type.one-half',
            'type.double',
            '-',
            'style.edit',
            'style.new-from-preset',
            '-',
            'paragraph.body-text',
            'heading.promote',
            'heading.demote',
            'list.decrease-level',
            'list.increase-level',
            '-',
            'table.insert-row-above',
            'table.insert-row-below',
            'table.insert-column-left',
            'table.insert-column-right',
            'table.delete-row',
            'table.delete-column',
            'table.delete',
            'table.header-row',
            'table.keep-together',
            turnMenu,
            'table.merge-cells',
        ],
    },
    {
        label: 'Object',
        test: 'menu.object',
        items: [
            'object-menu.front',
            'object-menu.forward',
            'object-menu.backward',
            'object-menu.back',
            '-',
            'object-menu.rotate-left',
            'object-menu.rotate-right',
            'object-menu.flip-x',
            'object-menu.flip-y',
            '-',
            'object-menu.group',
            'object-menu.ungroup',
            '-',
            'object-menu.isolate',
            '-',
            wrapMenu,
            'object.float-in-text',
            'selection.show-in-source',
        ],
    },
    {
        label: 'Page',
        test: 'menu.page',
        items: [
            'page-menu.add',
            'page-menu.add-paginate',
            'page-menu.delete',
            '-',
            'page-menu.earlier',
            'page-menu.later',
            '-',
            'page-menu.decorations',
            '-',
            'page-menu.settings',
        ],
    },
    {
        label: 'View',
        test: 'menu.view',
        items: [
            'view.workspace-write',
            'view.workspace-design',
            'view.workspace-review',
            '-',
            'view.source-pane',
            'view.wrap-source',
            '-',
            'view.previous-page',
            'view.next-page',
            '-',
            'view.zoom-in',
            'view.zoom-out',
            'view.actual-size',
            'view.fit-page',
            'view.fit-width',
            'view.rulers',
            'view.baseline-grid',
            'view.steady-caret',
            'view.animate-caret',
            '-',
            'view.theme-system',
            'view.theme-light',
            'view.theme-dark',
            '-',
            'view.declarations-readable',
            'view.declarations-compact',
        ],
    },
    {
        label: 'Window',
        test: 'menu.window',
        items: [
            'window.pages',
            'window.layers',
            'window.outline',
            'window.properties',
            'window.styles',
            '-',
            'window.problems',
        ],
    },
    { label: 'Help', test: 'menu.help', items: ['help.about'] },
];

/** The Insert ▾ verb of the text action bar: the same inserts, listed again (no hooks). */
export const insertVerbItems: readonly string[] = menuBar
    .find((menu) => menu.label === 'Insert')!
    .items.filter((id) => typeof id === 'string')
    .filter((id) => id !== 'insert.link' && id !== 'insert.reference');

/** The menu a right click on an object on the page opens: what the Object menu and Edit do to the
 * object selected, from the same registry. */
export const objectContextMenu: readonly MenuCommand[] = [
    'object.duplicate',
    'object.delete',
    '-',
    'object-menu.front',
    'object-menu.forward',
    'object-menu.backward',
    'object-menu.back',
    '-',
    'object-menu.rotate-left',
    'object-menu.rotate-right',
    'object-menu.flip-x',
    'object-menu.flip-y',
    '-',
    'object-menu.group',
    'object-menu.ungroup',
    '-',
    wrapMenu,
    'object.float-in-text',
    'selection.show-in-source',
];

/** The menu a right click on text opens, before its link items and paragraph styles
 * (ui/shell/text_menu.ts): the clipboard, the formats, Link and Show in Source. */
export const textContextMenu: readonly string[] = [
    'edit.cut',
    'edit.copy',
    'edit.paste',
    'edit.select-all',
    '-',
    'format.strong',
    'format.emphasis',
    'format.underline',
    '-',
    'insert.link',
];

/** What a right click in a table cell offers besides (commands/table_commands.ts). */
export const tableContextMenu: readonly MenuCommand[] = [
    'table.insert-row-above',
    'table.insert-row-below',
    'table.insert-column-left',
    'table.insert-column-right',
    '-',
    'table.delete-row',
    'table.delete-column',
    'table.delete',
    '-',
    'table.merge-cells',
    turnMenu,
    'table.header-row',
    'table.keep-together',
];

/** What a right click on text in a link offers besides. */
export const linkContextMenu: readonly string[] = ['link.edit', 'link.remove', 'link.open'];
