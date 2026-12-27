#include "paragraph_optimizer_internal.h"
#include <string.h>

typedef litryn_optimizer_builder builder;
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* A table's rows (litryn_paragraph_flow.cells; PARAGRAPH_OPTIMIZATION "Tables"). A row's cells
 * stand side by side from its top, and it ends at its deepest cell or its least height. Rows are
 * keep groups. From one group to the next the cursor says where the next row stands but for two
 * things of the table's own: its header rows' extent, which stand again at the top of each later
 * part, and what its body rows hold back for its footer rows, which stand again below each earlier
 * part. The footer rows come last, below others, and a cell's lines have one measure in every
 * region, so that they take the same wherever they stand: a table whose footer rows take another
 * extent than its body rows held back is placed again with it, once. */

static litryn_optimizer_table *table_of(const builder *b)
{
    return (litryn_optimizer_table *)b->tables.data + b->tables.length - 1;
}

/* What a body row leaves free below it: nothing in a table that opens in the last region, past
 * which none stand again. */
static litryn_layout_unit held_back(const builder *b)
{
    return table_of(b)->region + 1 < b->request->flow->region_count ? table_of(b)->reserve : 0;
}

void litryn_optimizer_tables_rewind(builder *b, size_t pi)
{
    while (b->tables.length && table_of(b)->first >= pi)
    {
        --b->tables.length;
    }
    const litryn_optimizer_foot *feet = b->result->feet.data;
    while (b->result->feet.length && feet[b->result->feet.length - 1].paragraph >= pi)
    {
        --b->result->feet.length;
    }
}

litryn_optimizer_table *litryn_optimizer_table_awaited(const builder *b, size_t last)
{
    const unsigned char cell = litryn_paragraph_flow_cell(b->request->flow, last);
    return cell && !(cell & LITRYN_FLOW_TABLE_CLOSES) && !table_of(b)->settled ? table_of(b) : NULL;
}

/* Where among those learnt the table stands that paragraph `first` opens, or would. */
static size_t learnt_at(const builder *b, size_t first)
{
    const litryn_optimizer_table_learnt *all = b->learnt.data;
    size_t low = 0;
    size_t high = b->learnt.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (all[middle].first < first)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

/* The table is placed again from the keep group that opens it, its body rows holding back
 * `reserve`. Nothing of it holds, or of what was tried past it up to paragraph `last`; its objects
 * waited, but for those a walk held with it. */
static litryn_result table_again(builder *b, size_t last, litryn_layout_unit reserve, bool settled)
{
    const litryn_optimizer_table *t = table_of(b);
    const litryn_optimizer_table_learnt now = {
        .first = t->first, .reserve = reserve, .settled = settled};
    const size_t at = learnt_at(b, t->first);
    litryn_optimizer_table_learnt *all = b->learnt.data;
    if (at == b->learnt.length || all[at].first != t->first)
    {
        TRY(litryn_vector_append(&b->learnt, &now, 1));
        all = b->learnt.data;
        memmove(all + at + 1, all + at, (b->learnt.length - at - 1) * sizeof(*all));
    }
    all[at] = now;
    b->table_again = t->group;
    if (t->held)
    {
        size_t first = t->first;
        while (first && litryn_optimizer_kept_on(b, first - 1))
        {
            --first;
        }
        litryn_optimizer_held_group(b, first, &b->table_again);
    }
    b->table_redo = true;
    litryn_optimizer_text_again(b, &b->table_again, last, t->held);
    return LITRYN_OK;
}

/* Header and footer rows that leave no room for a row where the table goes on refuse it, unless
 * what it holds back is the last generation's, which may be more than they take now: then it is
 * placed again holding nothing back. */
static litryn_result no_room(builder *b, size_t pi)
{
    if (table_of(b)->reserve && !table_of(b)->settled && !table_of(b)->learnt)
    {
        return table_again(b, pi, 0, false);
    }
    b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_TABLE_ROWS;
    b->report.paragraph = table_of(b)->first;
    return LITRYN_OK;
}

bool litryn_optimizer_row_parts(const litryn_paragraph_flow *f, size_t pi)
{
    /* A header row's place is with the rows after it, and the last body row's with the footer
     * rows, in one keep group. */
    const unsigned char cell = litryn_paragraph_flow_cell(f, pi);
    return (cell & LITRYN_FLOW_ROW_OPENS) && !(cell & LITRYN_FLOW_TABLE_OPENS) && pi &&
           litryn_paragraph_flow_row_role(f, pi) == LITRYN_FLOW_ROW_BODY &&
           litryn_paragraph_flow_row_role(f, pi - 1) == LITRYN_FLOW_ROW_BODY &&
           !litryn_paragraph_flow_keep(f, pi - 1).with_next;
}

/* Whether the table that paragraph pi opens ends with footer rows below others. */
static bool footed(const litryn_paragraph_flow *f, size_t pi)
{
    if (!LITRYN_FLOW_HAS(f, row_roles, LITRYN_FLOW_HAS_ROW_ROLES) ||
        litryn_paragraph_flow_row_role(f, pi) == LITRYN_FLOW_ROW_FOOTER)
    {
        return false;
    }
    while (pi + 1 < f->cell_count &&
           !(litryn_paragraph_flow_cell(f, pi) & LITRYN_FLOW_TABLE_CLOSES))
    {
        ++pi;
    }
    return litryn_paragraph_flow_row_role(f, pi) == LITRYN_FLOW_ROW_FOOTER;
}

/* A row opens where the cursor stands, past a full region and at the paragraph's floor, a table's
 * first below its space above. One in another region than the row before it goes on with the table
 * there, below its header rows repeated at the region's top. */
static litryn_result row_opens(builder *b, size_t pi, const litryn_optimizer_group *group)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const bool opens = (litryn_paragraph_flow_cell(f, pi) & LITRYN_FLOW_TABLE_OPENS) != 0;
    /* Where the row before it ended: the cursor it closed at. */
    const size_t before = b->cursor.region;
    litryn_optimizer_skip_full(b, &b->cursor);
    /* A footnote area stays with the region it is in: the floor's region opens without it. */
    while (b->cursor.region < litryn_paragraph_flow_start_region(f, pi))
    {
        litryn_optimizer_next_region(b, &b->cursor);
    }
    if (opens && LITRYN_FLOW_HAS(f, table_spaces, LITRYN_FLOW_HAS_TABLE_SPACES) &&
        (b->cursor.used || b->cursor.region >= f->region_count ||
         litryn_optimizer_inner_top(b, b->cursor.region)))
    {
        /* Its space above, which may end its region. */
        TRY(litryn_optimizer_flow_spacing(b, litryn_paragraph_flow_table_space(f, pi, 0)));
        litryn_optimizer_skip_full(b, &b->cursor);
    }
    if (opens)
    {
        litryn_optimizer_table table = {.first = pi, .region = b->cursor.region, .group = *group};
        const litryn_optimizer_table_learnt *learnt = b->learnt.data;
        const size_t at = learnt_at(b, pi);
        if (at < b->learnt.length && learnt[at].first == pi)
        {
            table.reserve = learnt[at].reserve;
            table.settled = learnt[at].settled;
            table.learnt = table.reserve != 0;
        }
        else if (litryn_paragraph_flow_row_role(f, pi) == LITRYN_FLOW_ROW_FOOTER ||
                 !litryn_optimizer_table_was(b, &table))
        {
            table.settled = !footed(f, pi);
        }
        TRY(litryn_vector_append(&b->tables, &table, 1));
    }
    if (!b->tables.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_optimizer_row_parts(f, pi) && b->cursor.region != before &&
        b->cursor.region < f->region_count && !b->cursor.used)
    {
        const litryn_layout_unit extent = litryn_paragraph_flow_region(f, b->cursor.region).extent;
        const litryn_layout_unit header = table_of(b)->header;
        if ((header && header >= extent) || held_back(b) >= extent - header)
        {
            return no_room(b, pi);
        }
        b->cursor.used = header;
    }
    b->row_top = b->cursor;
    b->row_region = b->cursor.region;
    b->row_first = pi;
    b->row_line = b->result->line_count;
    if (opens || (litryn_paragraph_flow_row_role(f, pi) == LITRYN_FLOW_ROW_FOOTER &&
                  litryn_paragraph_flow_row_role(f, pi - 1) != LITRYN_FLOW_ROW_FOOTER))
    {
        b->table_rows_top = b->cursor; /* Its header rows', or its footer rows'. */
    }
    return LITRYN_OK;
}

/* Each later cell of a row starts again at its top (LANGUAGE §8). Rows break apart between keep
 * groups: whether a row overflows is asked again where the table or a group opens. */
litryn_result litryn_optimizer_table_open(builder *b, size_t pi,
                                          const litryn_optimizer_group *group)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const unsigned char cell = f ? litryn_paragraph_flow_cell(f, pi) : 0;
    if ((cell & LITRYN_FLOW_TABLE_OPENS) ||
        ((cell & LITRYN_FLOW_ROW_OPENS) && pi && !litryn_paragraph_flow_keep(f, pi - 1).with_next))
    {
        b->table_overflow = false;
        litryn_vector_clear(&b->cells); /* No cell spans rows into a keep group's first. */
        b->note_rows = SIZE_MAX;
    }
    if (cell & LITRYN_FLOW_ROW_OPENS)
    {
        TRY(row_opens(b, pi, group));
        if (b->table_redo || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
    }
    else if (cell & LITRYN_FLOW_CELL_OPENS)
    {
        b->cursor = b->row_top;
    }
    if (!(cell & LITRYN_FLOW_CELL_OPENS))
    {
        return LITRYN_OK;
    }
    b->cell_first = pi;
    b->cell_line = b->result->line_count;
    /* A quarter-turned cell (litryn_paragraph_flow.cell_measures): its lines stack from the row's
     * top in the virtual overset suffix, unbounded, and stand in the row's region at its close,
     * where the cell ends its measure and its insets below the row's top. */
    b->turning = litryn_paragraph_flow_cell_measure(f, pi) != 0;
    if (b->turning)
    {
        b->turn_top = b->cursor;
        b->turn_inset = litryn_paragraph_flow_spacing(f, pi).before;
        b->cursor = (litryn_optimizer_cursor){.region = f->region_count, .used = b->cursor.used};
    }
    return LITRYN_OK;
}

/* The cell paragraph pi closes ends at `foot`, and the last row it spans no higher. */
static litryn_result cell_placed(builder *b, size_t pi, litryn_optimizer_cursor foot)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const unsigned rows = litryn_paragraph_flow_row_span(f, pi);
    const unsigned align = litryn_paragraph_flow_cell(f, pi) >> LITRYN_FLOW_CELL_ALIGN_SHIFT;
    const litryn_optimizer_cell cell = {.paragraph = b->cell_first,
                                        .past = pi + 1,
                                        .first = b->cell_line,
                                        .end = b->result->line_count,
                                        .foot = foot,
                                        .rows = rows ? rows : 1,
                                        .align = (unsigned char)(align ? align - 1 : 0)};
    return litryn_vector_append(&b->cells, &cell, 1);
}

/* A quarter-turned cell's lines stand in its row's region where they stacked. The cell stands its
 * top inset, its measure (the widest of its lines, which run along it) and its bottom inset (its
 * last paragraph's space after) deep from the row's top, which it ends no higher, as an upright
 * cell's end does, in its region above the region's footnote area. */
static litryn_result turned_closes(builder *b, size_t pi)
{
    const litryn_paragraph_flow *f = b->request->flow;
    litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    for (size_t i = b->cell_line; i < b->result->line_count; ++i)
    {
        litryn_paragraph_flow_line *l = &ls[litryn_optimizer_active_index(b->result, i)].flow;
        l->region = b->turn_top.region;
        l->area = 0;
    }
    litryn_optimizer_reuse_turned(b, b->cell_first, pi + 1, &b->turn_top);
    const litryn_layout_unit after = litryn_paragraph_flow_spacing(f, pi).after;
    const litryn_layout_unit measure = litryn_paragraph_flow_cell_measure(f, pi);
    if (b->turn_inset < 0 || after < 0 || measure <= 0 || b->turn_inset > INT64_MAX - measure ||
        after > INT64_MAX - measure - b->turn_inset ||
        b->turn_top.used > INT64_MAX - measure - b->turn_inset - after)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_optimizer_cursor end = b->turn_top;
    end.used += b->turn_inset + measure + after;
    b->table_overflow |=
        end.region < f->region_count &&
        end.used > litryn_paragraph_flow_region(f, end.region).extent - b->turn_top.area;
    b->turning = false;
    return cell_placed(b, pi, end);
}

/* A cell's end is its last line's end and its whole after-space, which must fit in its region. */
static litryn_result upright_closes(builder *b, size_t pi)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_paragraph_optimizer_paragraph *p =
        (const litryn_paragraph_optimizer_paragraph *)b->result->paragraphs.data +
        b->result->paragraphs.length - 1;
    if (litryn_optimizer_paragraph_count(b->result) != pi + 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (b->result->line_count > b->cell_line)
    {
        const size_t begins = litryn_optimizer_line_region(b->result, b->cell_line);
        b->row_region = begins > b->row_region ? begins : b->row_region;
    }
    if (p->line_count)
    {
        const litryn_paragraph_optimizer_line *ls =
            (const litryn_paragraph_optimizer_line *)b->result->lines.data +
            litryn_optimizer_active_index(b->result, p->first_line);
        const litryn_paragraph_flow_line *last = &ls[p->line_count - 1].flow;
        /* Its lowest line in that region: a split paragraph's longest lane's last. */
        litryn_layout_unit rest;
        TRY(litryn_optimizer_cap_rest(f, pi, p->line_count, &rest));
        litryn_layout_unit end = last->block_start + last->above + last->below + rest;
        for (size_t i = 0; i < p->line_count; ++i)
        {
            const litryn_paragraph_flow_line *l = &ls[i].flow;
            const litryn_layout_unit bottom = l->block_start + l->above + l->below;
            end = l->region == last->region && bottom > end ? bottom : end;
        }
        end += litryn_paragraph_flow_spacing(f, pi).after;
        /* Above its region's footnote area (the row's carried notes). */
        b->table_overflow |=
            last->region < f->region_count &&
            end > litryn_paragraph_flow_region(f, last->region).extent - b->cursor.area;
    }
    return cell_placed(b, pi, b->cursor);
}

/* A row closes: at its top, or the lowest of the cells it is the last row of. */
static litryn_optimizer_cursor row_foot(builder *b)
{
    litryn_optimizer_cursor foot = b->row_top;
    litryn_optimizer_cell *cells = b->cells.data;
    for (size_t k = 0; k < b->cells.length; ++k)
    {
        const litryn_optimizer_cursor at = cells[k].foot;
        if (!--cells[k].rows &&
            (at.region > foot.region || (at.region == foot.region && at.used > foot.used)))
        {
            foot = at;
        }
    }
    return foot;
}

/* The cells whose last row ends at `end` take their alignment in the rows they span: their lines
 * stand lower by the room below them, or by half of it. The others span on. */
static litryn_result cells_stand(builder *b, const litryn_optimizer_cursor *end)
{
    litryn_optimizer_cell *cells = b->cells.data;
    litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    size_t open = 0;
    for (size_t k = 0; k < b->cells.length; ++k)
    {
        const litryn_optimizer_cell cell = cells[k];
        if (cell.rows)
        {
            cells[open++] = cell;
            continue;
        }
        const litryn_layout_unit room =
            cell.foot.region == end->region ? end->used - cell.foot.used : 0;
        const litryn_layout_unit down = cell.align == 2 ? room : cell.align == 1 ? room / 2 : 0;
        for (size_t i = cell.first; down > 0 && i < cell.end; ++i)
        {
            ls[litryn_optimizer_active_index(b->result, i)].flow.block_start += down;
        }
        for (size_t pi = cell.paragraph; down > 0 && pi < cell.past; ++pi)
        {
            litryn_optimizer_cursor start;
            litryn_optimizer_row *row;
            TRY(litryn_optimizer_reuse_row(b, pi, &start, &row));
            if (row)
            {
                row->down = down;
            }
        }
    }
    b->cells.length = open;
    return LITRYN_OK;
}

/* The row's footnotes (litryn_paragraph_flow.note_bodies), referenced from any of its cells, with
 * those of the rows before it a cell spans into it, as one: below them in their region's area, as
 * a line's are below it, and below the footer rows that may stand again there, `reserved`; rows
 * they do not fit beside, or that would follow an unfinished carry, overflow. */
static litryn_result row_notes(builder *b, size_t pi, const litryn_optimizer_group *group,
                               litryn_layout_unit reserved, litryn_optimizer_cursor *end)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    const size_t lines = b->result->line_count;
    b->note_rows = f->note_count && b->note_rows == SIZE_MAX ? b->row_line : b->note_rows;
    if (!f->note_count || b->cells.length || lines <= b->note_rows)
    {
        return LITRYN_OK;
    }
    if (reserved > INT64_MAX - end->used)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_paragraph_optimizer_line *top =
        &ls[litryn_optimizer_active_index(b->result, b->note_rows)];
    const bool opens = !b->note_rows || litryn_optimizer_line_region(b->result, b->note_rows - 1) !=
                                            top->flow.region;
    const litryn_note_text text = {
        .start = top->selected.logical_start,
        .end = ls[litryn_optimizer_active_index(b->result, lines - 1)].selected.consumed_boundary,
        .paragraph = pi,
        .lines = 1,
        .last = true,
        .row = true};
    litryn_note_claim claim;
    bool fits;
    end->used += reserved;
    TRY(litryn_optimizer_note_fits(b, end, &text, end->used, 0, opens, &claim, &fits));
    b->note_rows = SIZE_MAX;
    if (fits)
    {
        litryn_optimizer_note_place(b, end, &text, &claim);
    }
    else if (litryn_optimizer_notes_yield(b, group, pi))
    {
        b->table_again = *group;
        b->table_redo = true;
    }
    b->table_overflow |= !fits;
    end->used -= reserved;
    return LITRYN_OK;
}

/* Whether the row opens its keep group and one of its cells began in a later region than it did: a
 * row stands in one region, so it opens in the last they began in. Its group is placed again from
 * that region (its floor), as a row moved there is, below repeated header rows. */
static bool row_goes_on(builder *b, const litryn_optimizer_group *group)
{
    if (group->paragraph != b->row_first || b->row_region <= b->row_top.region ||
        group->paragraph >= b->floors.length)
    {
        return false;
    }
    size_t *floor = (size_t *)b->floors.data + group->paragraph;
    *floor = b->row_region > *floor ? b->row_region : *floor;
    b->table_again = *group;
    b->table_redo = true;
    return true;
}

/* The header rows close at `end`, their extent learnt: they stand again at each later part's top.
 * Taller than a region from its top, or leaving no room in theirs beside what is held back, no
 * part could hold a body row. */
static litryn_result header_closes(builder *b, size_t pi, const litryn_optimizer_cursor *end)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_optimizer_cursor top = b->table_rows_top;
    const litryn_layout_unit extent =
        end->region == top.region && !b->table_overflow ? end->used - top.used : 0;
    litryn_optimizer_table *t = table_of(b);
    t->header = extent;
    const bool taller = !extent && !top.used && top.region < f->region_count;
    const bool full = extent && held_back(b) && end->region < f->region_count &&
                      held_back(b) >= litryn_paragraph_flow_region(f, end->region).extent - extent;
    return taller || full ? no_room(b, pi) : LITRYN_OK;
}

/* The table closes at `end`. Unless its body rows are known to have held back its footer rows'
 * extent, it is placed again with that where they did not, or where objects waited for it. Rows
 * still to move on are placed again first. What stands again is below a row: at a region's top
 * they may take another extent, which is asked once more. */
static litryn_result table_closes(builder *b, size_t pi, const litryn_optimizer_cursor *end)
{
    const litryn_optimizer_table *t = table_of(b);
    const bool footers =
        litryn_paragraph_flow_row_role(b->request->flow, pi) == LITRYN_FLOW_ROW_FOOTER;
    if (t->settled || b->table_overflow || (footers && end->region != b->table_rows_top.region))
    {
        return LITRYN_OK;
    }
    const litryn_layout_unit due = footers ? end->used - b->table_rows_top.used : 0;
    if (due == t->reserve && !t->waiting)
    {
        return LITRYN_OK;
    }
    return table_again(b, pi, due,
                       t->learnt || !footers || due == t->reserve || b->table_rows_top.used > 0);
}

/* What the plans of paragraph pi, which closes a cell, and of its table's first, if the keep group
 * has it, hold of the row: the next paragraph starts at the cursor, and a row it closes ends
 * `used` down its region, `reserved` held back below it. */
static litryn_result rows_keep(builder *b, size_t pi, const litryn_optimizer_group *group,
                               litryn_layout_unit used, litryn_layout_unit reserved)
{
    const litryn_optimizer_table *t = table_of(b);
    litryn_optimizer_cursor start;
    litryn_optimizer_row *row;
    TRY(litryn_optimizer_reuse_row(b, pi, &start, &row));
    if (row)
    {
        row->closes = true;
        row->ends =
            (litryn_paragraph_flow_cell(b->request->flow, pi) & LITRYN_FLOW_TABLE_CLOSES) != 0;
        row->next = litryn_optimizer_cursor_step(&start, &b->cursor);
        row->foot = used - (row->next.region ? 0 : start.used);
        row->reserved = reserved;
    }
    if (t->first < group->paragraph)
    {
        return LITRYN_OK;
    }
    TRY(litryn_optimizer_reuse_row(b, t->first, &start, &row));
    if (row)
    {
        row->opens = true;
        row->header = t->header;
        row->reserve = t->reserve;
    }
    return LITRYN_OK;
}

/* A row ends at its tallest cell or its least height below its top, whichever is lower, and its
 * cells take their alignment within it. Past the region's end the table does not fit
 * (litryn_paragraph_flow.cells), and a body row does not fit past where its table's footer rows,
 * held back, would start. */
static litryn_result row_closes(builder *b, size_t pi, const litryn_optimizer_group *group)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const bool closes = (litryn_paragraph_flow_cell(f, pi) & LITRYN_FLOW_TABLE_CLOSES) != 0;
    const unsigned char role = litryn_paragraph_flow_row_role(f, pi);
    litryn_optimizer_cursor end = row_foot(b);
    const litryn_layout_unit least = litryn_paragraph_flow_row_height(f, pi);
    if (least && end.region == b->row_top.region)
    {
        if (least > INT64_MAX - b->row_top.used)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_layout_unit bottom = b->row_top.used + least;
        end.used = bottom > end.used ? bottom : end.used;
        if (end.region < f->region_count &&
            end.used > litryn_paragraph_flow_region(f, end.region).extent - end.area)
        {
            b->table_overflow = true;
            end.used = litryn_paragraph_flow_region(f, end.region).extent - end.area;
        }
    }
    TRY(cells_stand(b, &end));
    const litryn_layout_unit reserved = role == LITRYN_FLOW_ROW_BODY ? held_back(b) : 0;
    const litryn_optimizer_foot foot = {.paragraph = pi,
                                        .end = b->result->line_count,
                                        .region = end.region,
                                        .used = end.used,
                                        .reserved = reserved};
    TRY(litryn_vector_append(&b->result->feet, &foot, 1));
    TRY(row_notes(b, pi, group, reserved, &end));
    b->cursor = end;
    if (b->table_redo || row_goes_on(b, group))
    {
        return LITRYN_OK;
    }
    b->table_overflow |=
        reserved && end.region < f->region_count &&
        end.used + end.area > litryn_paragraph_flow_region(f, end.region).extent - reserved;
    if (role == LITRYN_FLOW_ROW_HEADER &&
        (closes || litryn_paragraph_flow_row_role(f, pi + 1) != role))
    {
        TRY(header_closes(b, pi, &end));
    }
    if (closes && !b->table_redo && b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        TRY(table_closes(b, pi, &end));
    }
    if (b->table_redo || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    if (closes && LITRYN_FLOW_HAS(f, table_spaces, LITRYN_FLOW_HAS_TABLE_SPACES) &&
        !b->table_overflow)
    {
        TRY(litryn_optimizer_flow_spacing(b, litryn_paragraph_flow_table_space(f, pi, 1)));
    }
    return rows_keep(b, pi, group, end.used, reserved);
}

litryn_result litryn_optimizer_table_close(builder *b, size_t pi,
                                           const litryn_optimizer_group *group)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const unsigned char cell = f ? litryn_paragraph_flow_cell(f, pi) : 0;
    if (cell & LITRYN_FLOW_CELL_CLOSES)
    {
        TRY(b->turning ? turned_closes(b, pi) : upright_closes(b, pi));
    }
    if (cell & LITRYN_FLOW_ROW_CLOSES)
    {
        return row_closes(b, pi, group);
    }
    if (cell & LITRYN_FLOW_CELL_CLOSES)
    {
        b->cursor = b->row_top; /* The next cell starts there. */
        return rows_keep(b, pi, group, b->cursor.used, 0);
    }
    return LITRYN_OK;
}
