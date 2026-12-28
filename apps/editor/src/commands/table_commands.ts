// A word processor's table commands (EDITOR_APP "Tables from the page"): rows and columns put in or
// taken out, cells merged, the header row, the whole table, each a change the session makes of the
// table the selection stands in, one Undo step; and Tab on the page, which goes to the next cell (a
// new row after the last), changes a list item's level, or writes a tab.
import { refusal, shown } from '../messages/say';
import type { TableOperation } from '../protocol';
import { loadPart } from '../state/code_parts';
import type { CommandContext, CommandSpec } from './registry';
import { insertStructure, listLevel } from './text_commands';
import { type Place, selectionKept, showOnPage, textPlace } from './text_place';
import { headed, inTable, overCells } from './text_state';

/** The session's answer to `operation` on the table at the selection, which stands at `place`; null
 * where it is refused, which says why. */
async function tableEdit(context: CommandContext, place: Place, operation: TableOperation) {
    const { session, input, source } = context.services;
    const selection = input.selectionCommand();
    const live = session.current;
    const old = source.text();
    try {
        if (!selection || !live) throw refusal('text.no-caret');
        const change = { kind: 'table-edit' as const, ...selection, operation };
        const made = await session.changePublishing(change, live.document, live.revision);
        if (place.page && made.committed) await selectionKept(context, place, old);
        return made;
    } catch (error) {
        context.notify(shown(error));
        return null;
    }
}

const tableCommand = (
    operation: TableOperation,
    spec: Pick<CommandSpec, 'id' | 'label' | 'menuTest' | 'available' | 'checked'>,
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

/** Tab (`back`: Shift+Tab) at the page's caret: in a table, the next (previous) cell's text
 * selected, as a word processor selects it, and after the last cell a new row; in a list item,
 * its level one deeper (shallower); elsewhere Tab writes a tab and Shift+Tab nothing. */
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
    const { enclosingHeader } = await loadPart(() => import('../edits/heading_source'));
    if (enclosingHeader(context.services.source.text(), place.from, ['item']) >= 0)
        return listLevel(context, !back);
    if (!back) return insertStructure(context, 'tab');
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
    tableCommand('join', {
        id: 'table.merge-cells',
        label: 'Merge Table Cells',
        menuTest: 'menu.merge-cells',
        available: overCells,
    }),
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
