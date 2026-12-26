// A word processor's table commands at the caret (EDITOR_APP "Tables from the page"): rows and
// columns inserted or deleted, the header row turned on or off, the table deleted, each one source
// edit and one Undo step (edits/table_source.ts); and Tab on the page, which goes to the next cell
// (a new row after the last), changes a list item's level, or writes a tab.
import { say } from '../messages/say';
import { loadPart } from '../state/code_parts';
import type { CommandContext, CommandSpec } from './registry';
import { editHere, listLevel, insertStructure } from './text_commands';
import { type Maker, showOnPage, textPlace } from './text_place';

// The table edits load with the first table command or Tab on the page.
type Tables = typeof import('../edits/table_source');
const tables = () => loadPart(() => import('../edits/table_source'));

const inText = (state: Parameters<NonNullable<CommandSpec['available']>>[0]) =>
    state.selection.subject.kind === 'text' ? true : say('text.table-needs-caret');

const tableCommand = (
    spec: Pick<CommandSpec, 'id' | 'label' | 'menuTest'>,
    make: (t: Tables) => Maker,
): CommandSpec => ({
    ...spec,
    scope: 'text',
    turn: 'waits',
    shows: true,
    available: inText,
    run: async (context) => editHere(context, make(await tables()), 'input.vocabulary'),
});

/** Tab (`back`: Shift+Tab) at the page's caret: in a table, the next (previous) cell's text
 * selected, as a word processor selects it, and after the last cell a new row; in a list item,
 * its level one deeper (shallower); elsewhere Tab writes a tab and Shift+Tab nothing. */
async function tab(context: CommandContext, back: boolean) {
    const [t, read, { enclosingHeader }] = await Promise.all([
        tables(),
        loadPart(() => import('../edits/table_read')),
        loadPart(() => import('../edits/heading_source')),
    ]);
    const place = await textPlace(context);
    if (typeof place === 'string') return context.notify(place);
    const source = context.services.source.text();
    if (read.tableAt(source, place.from, place.to)) {
        try {
            const next = read.nextCell(source, place.from, place.to, back);
            if (next) return void (await showOnPage(context, next.from, next.to));
            if (!back)
                return editHere(
                    context,
                    (s, from, to) => t.insertRowChanges(s, from, to, true),
                    'input.vocabulary',
                );
        } catch {
            // A caret among the table's own syntax: nowhere to go.
        }
        return;
    }
    if (enclosingHeader(source, place.from, ['item']) >= 0) return listLevel(context, !back);
    if (!back) return insertStructure(context, 'tab');
}

export const tableSpecs: readonly CommandSpec[] = [
    tableCommand(
        { id: 'table.insert-row-above', label: 'Insert Row Above', menuTest: 'menu.row-above' },
        (t) => (s, from, to) => t.insertRowChanges(s, from, to, false),
    ),
    tableCommand(
        { id: 'table.insert-row-below', label: 'Insert Row Below', menuTest: 'menu.row-below' },
        (t) => (s, from, to) => t.insertRowChanges(s, from, to, true),
    ),
    tableCommand(
        {
            id: 'table.insert-column-left',
            label: 'Insert Column Left',
            menuTest: 'menu.column-left',
        },
        (t) => (s, from, to) => t.insertColumnChanges(s, from, to, false),
    ),
    tableCommand(
        {
            id: 'table.insert-column-right',
            label: 'Insert Column Right',
            menuTest: 'menu.column-right',
        },
        (t) => (s, from, to) => t.insertColumnChanges(s, from, to, true),
    ),
    tableCommand(
        { id: 'table.delete-row', label: 'Delete Row', menuTest: 'menu.delete-row' },
        (t) => t.deleteRowChanges,
    ),
    tableCommand(
        { id: 'table.delete-column', label: 'Delete Column', menuTest: 'menu.delete-column' },
        (t) => t.deleteColumnChanges,
    ),
    tableCommand(
        { id: 'table.header-row', label: 'Header Row On or Off', menuTest: 'menu.header-row' },
        (t) => t.headerRowChanges,
    ),
    tableCommand(
        { id: 'table.delete', label: 'Delete Table', menuTest: 'menu.delete-table' },
        (t) => t.deleteTableChanges,
    ),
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
