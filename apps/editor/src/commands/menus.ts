// The menu bar: each menu's commands in order, '-' between groups. Menus are the
// index of every command; a label, its keys, its state and its item's hook come from the
// registry, so a menu names nothing a command does not.

interface MenuLayout {
    label: string;
    /** The hook of the menu's button in the menu bar. */
    test: string;
    items: readonly string[];
}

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
        items: ['edit.undo', 'edit.redo', '-', 'edit.find', 'edit.replace'],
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
            'style.edit',
            'style.new-from-preset',
            '-',
            'table.cell-rotation',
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
            'object-menu.group',
            'object-menu.ungroup',
            '-',
            'object-menu.isolate',
            '-',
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
            'page-menu.copy-layout',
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
            '-',
            'view.zoom-in',
            'view.zoom-out',
            'view.fit-page',
            'view.fit-width',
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
        items: ['window.pages', 'window.properties', 'window.styles', '-', 'window.problems'],
    },
    { label: 'Help', test: 'menu.help', items: ['help.about'] },
];

/** The Insert ▾ verb of the text action bar: the same inserts, listed again (no hooks). */
export const insertVerbItems: readonly string[] = menuBar
    .find((menu) => menu.label === 'Insert')!
    .items.filter((id) => id !== 'insert.link' && id !== 'insert.reference');
