// A word processor's table commands (EDITOR_APP "Tables from the page"): rows and columns put in or
// taken out, cells merged or turned, the header row, whether it stays in one column, the whole table, each a change the session
// makes of the table the selection stands in, one Undo step; and Tab on the page, which goes to the
// next cell (a new row after the last), changes a list item's level, or writes a tab.
import type { TableOperation } from '../protocol';
import type { CommandContext, CommandSpec } from './registry';
import { insertStructure, levelEdit } from './text_commands';
import { type Place, selectedEdit, showOnPage, textPlace } from './text_place';
import { headed, inTable, overCells, turned, whole } from './text_state';

/** The session's answer to `operation` on the table at the selection, which stands at `place`. */
const tableEdit = (context: CommandContext, place: Place, operation: TableOperation) =>
    selectedEdit(context, place, (selected) => ({ kind: 'table-edit', ...selected, operation }));

const tableCommand = (
    operation: TableOperation,
    spec: Pick<CommandSpec, 'id' | 'label' | 'menuTest' | 'available' | 'checked'> &
        Partial<Pick<CommandSpec, 'shows'>>,
): CommandSpec => ({
    scope: 'text',
    turn: 'waits',
    shows: true,
    available: inTable,
    ...spec,
    async run(context) {
        const place = await textPlace(context);
        if (typeof place === 'string') return context.notify(place);
        await tableEdit(context, place, operation);
    },
});

/** One of the four ways the text of the cells selected can stand, ticked while it does. */
const turnCells = (
    operation: TableOperation,
    degrees: number,
    label: string,
    hook: { menuTest: string },
) =>
    tableCommand(operation, {
        ...hook,
        id: hook.menuTest,
        label,
        shows: false,
        checked: turned(degrees),
    });

/** Tab (`back`: Shift+Tab) at the page's caret: in a table, the next (previous) cell's text
 * selected, as a word processor selects it, and after the last cell a new row; in a list item, the
 * item one level in (out); elsewhere Tab writes a tab and Shift+Tab nothing. */
async function tab(context: CommandContext, back: boolean) {
    const place = await textPlace(context);
    if (typeof place === 'string') return context.notify(place);
    const made = await tableEdit(context, place, back ? 'previous' : 'next');
    if (!made || made.committed) return;
    const cell = made.postSelection;
    if (cell) {
        const { from, to } = cell;
        // Before the first cell there is none: the selection stays.
        if (from === place.from && to === place.to) return;
        // Text that no one selection holds, a script's and what follows it, takes the caret.
        if (!(await showOnPage(context, from, to))) await showOnPage(context, from, from);
        return;
    }
    const item = await levelEdit(context, place, 'item', !back);
    if (item && !item.committed && !back) return insertStructure(context, 'tab');
}

export const tableSpecs: readonly CommandSpec[] = [
    tableCommand('row-above', {
        id: 'table.insert-row-above',
        label: 'Insert Row Above',
        menuTest: 'menu.row-above',
    }),
    tableCommand('row-below', {
        id: 'table.insert-row-below',
        label: 'Insert Row Below',
        menuTest: 'menu.row-below',
    }),
    tableCommand('column-before', {
        id: 'table.insert-column-left',
        label: 'Insert Column Left',
        menuTest: 'menu.column-left',
    }),
    tableCommand('column-after', {
        id: 'table.insert-column-right',
        label: 'Insert Column Right',
        menuTest: 'menu.column-right',
    }),
    tableCommand('rows-out', {
        id: 'table.delete-row',
        label: 'Delete Row',
        menuTest: 'menu.delete-row',
    }),
    tableCommand('columns-out', {
        id: 'table.delete-column',
        label: 'Delete Column',
        menuTest: 'menu.delete-column',
    }),
    tableCommand('out', {
        id: 'table.delete',
        label: 'Delete Table',
        menuTest: 'menu.delete-table',
    }),
    tableCommand('header', {
        id: 'table.header-row',
        label: 'Header Row',
        menuTest: 'menu.header-row',
        checked: headed,
    }),
    tableCommand('whole', {
        id: 'table.keep-together',
        label: 'Keep Table Together',
        menuTest: 'menu.keep-table',
        checked: whole,
    }),
    tableCommand('join', {
        id: 'table.merge-cells',
        label: 'Merge Table Cells',
        menuTest: 'menu.merge-cells',
        available: overCells,
    }),
    {
        id: 'table.cell-rotation',
        label: 'Turn Table Cell',
        menuTest: 'menu.cell-rotation',
        scope: 'text',
        shows: false,
        available: inTable,
    },
    turnCells('upright', 0, 'Upright', { menuTest: 'cell-rotation.upright' }),
    turnCells('turn-left', 90, 'To the Left (90°)', { menuTest: 'cell-rotation.left' }),
    turnCells('turn-over', 180, 'Upside Down (180°)', { menuTest: 'cell-rotation.over' }),
    turnCells('turn-right', 270, 'To the Right (270°)', { menuTest: 'cell-rotation.right' }),
    {
        id: 'text.tab',
        label: 'Next Cell, Deeper Item or Tab',
        scope: 'page',
        turn: 'waits',
        shows: false,
        keys: ['Tab'],
        run: (context) => tab(context, false),
    },
    {
        id: 'text.shift-tab',
        label: 'Previous Cell or Shallower Item',
        scope: 'page',
        turn: 'waits',
        shows: false,
        keys: ['Shift+Tab'],
        run: (context) => tab(context, true),
    },
];
