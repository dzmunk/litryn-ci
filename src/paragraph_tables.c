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
 * extent than its body rows held back is placed again with it, once. A part whose first body row
 * has no room beside them in any region from there on has neither (litryn_optimizer_cut.bare), and
 * a row that has none alone stands past its region's end (litryn_optimizer_cut.over).
 *
 * A table that asks to stand whole (litryn_paragraph_keep.together) is one keep group, and so are
 * two rows of a pair (litryn_paragraph_keep.pair), as long as nothing shows that they cannot be:
 * such a group moves on once, to the next region, and where that does not hold it, or it opens its
 * region, its rows part where it stood (litryn_optimizer_table_gives). */

static litryn_optimizer_table *table_of(const builder *b)
{
    return (litryn_optimizer_table *)b->tables.data + b->tables.length - 1;
}

/* The row above the one paragraph pi opens: placed in this build, or held by a walk. */
static litryn_optimizer_foot row_above(const builder *b, size_t pi)
{
    const litryn_optimizer_foot *feet = b->result->feet.data;
    const size_t count = b->result->feet.length;
    return count && feet[count - 1].paragraph + 1 == pi ? feet[count - 1] : table_of(b)->above;
}

litryn_layout_unit litryn_optimizer_row_held(const builder *b, size_t pi)
{
    return row_above(b, pi).reserved;
}

/* What the body row that paragraph pi opens in `region` leaves free below it: nothing in a table
 * that opens in the last region, past which none stand again, nor in a part without repeated rows,
 * whose rows hold back what the one above them does, nor in one that stands whole. */
static litryn_layout_unit held_back(const builder *b, size_t pi, size_t region)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_optimizer_table *t = table_of(b);
    if (t->whole || t->region + 1 >= f->region_count || litryn_optimizer_cut_of(b, pi).bare)
    {
        return 0;
    }
    if (pi > t->first && litryn_paragraph_flow_row_role(f, pi - 1) == LITRYN_FLOW_ROW_BODY)
    {
        const litryn_optimizer_foot above = row_above(b, pi);
        return above.region == region ? above.reserved : t->reserve;
    }
    return t->reserve;
}

/* The row being placed is past `region`'s end where it takes `used` of it, or, being the first of
 * its keep group to be, is known by its first paragraph. */
static litryn_layout_unit row_extent(const builder *b, size_t region)
{
    return region == b->over ? INT64_MAX / 2
                             : litryn_paragraph_flow_region(b->request->flow, region).extent;
}

static void row_past(builder *b, bool past)
{
    b->overflow_row = past && b->overflow_row == SIZE_MAX ? b->row_first : b->overflow_row;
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
    const litryn_optimizer_again *again = b->again.data;
    while (b->again.length && again[b->again.length - 1].paragraph >= pi)
    {
        --b->again.length;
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

/* What was learnt of the table that paragraph `first` opens, NULL for nothing. */
static const litryn_optimizer_table_learnt *learnt_of(const builder *b, size_t first)
{
    const litryn_optimizer_table_learnt *all = b->learnt.data;
    const size_t at = learnt_at(b, first);
    return at < b->learnt.length && all[at].first == first ? &all[at] : NULL;
}

/* The same, to be written before any other is made. */
static litryn_result learnt_make(builder *b, size_t first, litryn_optimizer_table_learnt **out)
{
    const size_t at = learnt_at(b, first);
    if (!learnt_of(b, first))
    {
        const litryn_optimizer_table_learnt none = {.first = first, .parted = {SIZE_MAX, SIZE_MAX}};
        TRY(litryn_vector_append(&b->learnt, &none, 1));
        litryn_optimizer_table_learnt *all = b->learnt.data;
        memmove(all + at + 1, all + at, (b->learnt.length - at - 1) * sizeof(*all));
        all[at] = none;
    }
    *out = (litryn_optimizer_table_learnt *)b->learnt.data + at;
    return LITRYN_OK;
}

void litryn_optimizer_tables_ask(builder *b, size_t from)
{
    litryn_optimizer_table_learnt *all = b->learnt.data;
    size_t at = learnt_at(b, from);
    for (size_t k = 0; at && k < 2; ++k)
    {
        /* A pair of the table round it. */
        size_t *const parted = &all[at - 1].parted[k];
        *parted = *parted >= from ? SIZE_MAX : *parted;
    }
    for (; at < b->learnt.length; ++at)
    {
        all[at].splits = false;
        all[at].told = 0;
        all[at].parted[0] = all[at].parted[1] = SIZE_MAX;
    }
}

/* The table that paragraph pi stands in, where this build opened that and placed the row before;
 * else NULL. */
static const litryn_optimizer_table *table_with(const builder *b, size_t pi)
{
    const litryn_optimizer_table *all = b->tables.data;
    size_t k = b->tables.length;
    while (k && all[k - 1].first > pi)
    {
        --k;
    }
    const litryn_optimizer_table *t = k ? &all[k - 1] : NULL;
    return t && !(t->held && pi <= t->above.paragraph) &&
                   litryn_optimizer_table_holds(b, t->first, pi)
               ? t
               : NULL;
}

bool litryn_optimizer_row_asks(const litryn_paragraph_flow *f, size_t pi)
{
    const unsigned char cell = f ? litryn_paragraph_flow_cell(f, pi) : 0;
    return (cell & LITRYN_FLOW_ROW_CLOSES) && !(cell & LITRYN_FLOW_TABLE_CLOSES) &&
           litryn_paragraph_flow_keep(f, pi).together;
}

bool litryn_optimizer_rows_kept(const builder *b, size_t pi)
{
    if (pi >= b->notes_from || !litryn_optimizer_row_asks(b->request->flow, pi))
    {
        return false;
    }
    const litryn_optimizer_table *t = table_with(b, pi);
    return t ? t->whole : litryn_optimizer_held_open(b, pi);
}

bool litryn_optimizer_pair_parts(const builder *b, size_t pi)
{
    const litryn_optimizer_table *t =
        litryn_paragraph_flow_keep(b->request->flow, pi).pair ? table_with(b, pi) : NULL;
    const litryn_optimizer_table_learnt *l = t ? learnt_of(b, t->first) : NULL;
    return l && (l->parted[0] == pi || l->parted[1] == pi);
}

bool litryn_optimizer_row_open(const builder *b, size_t pi)
{
    if (!b->tables.length || pi >= b->notes_from ||
        !litryn_optimizer_row_asks(b->request->flow, pi))
    {
        return false;
    }
    const litryn_optimizer_table *t = table_of(b);
    const litryn_optimizer_table_learnt *l = learnt_of(b, t->first);
    return t->first <= pi && (t->whole || (l && pi <= l->told));
}

/* The last pair that stands together in the keep group up to paragraph `last`, by the paragraph
 * that closes its first row; SIZE_MAX for none. */
static size_t pair_of(const builder *b, const litryn_optimizer_group *group, size_t last)
{
    const litryn_optimizer_table *t = table_of(b);
    const size_t first = t->first > group->paragraph ? t->first : group->paragraph;
    for (size_t pi = last; pi > first; --pi)
    {
        if (litryn_paragraph_flow_keep(b->request->flow, pi - 1).pair &&
            litryn_optimizer_kept_on(b, pi - 1))
        {
            return pi - 1;
        }
    }
    return SIZE_MAX;
}

bool litryn_optimizer_table_asks(const builder *b, const litryn_optimizer_group *group, size_t last)
{
    return b->tables.length && last < b->notes_from && table_of(b)->first <= last &&
           (table_of(b)->whole ? table_of(b)->first >= group->paragraph
                               : pair_of(b, group, last) != SIZE_MAX);
}

/* Whether the keep group from paragraph `first` on was placed in the region after its own too
 * (litryn_optimizer_cut.tried), and what notes that. */
static bool group_tried(const builder *b, size_t first)
{
    const litryn_optimizer_moved *moved = litryn_optimizer_moved_of(b, first);
    return moved && (moved->floor || moved->cut.tried);
}

static litryn_result tried_note(builder *b, size_t first)
{
    litryn_optimizer_moved *stood;
    TRY(litryn_optimizer_moved_make(b, first, &stood));
    stood->cut.tried = true;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_table_gives(builder *b, const litryn_optimizer_group *group,
                                           size_t last, bool *gives)
{
    const litryn_paragraph_flow *f = b->request->flow;
    *gives = group->line < b->result->line_count && litryn_optimizer_table_asks(b, group, last);
    if (!*gives)
    {
        return LITRYN_OK;
    }
    const size_t region = litryn_optimizer_line_region(b->result, group->line);
    const litryn_optimizer_table t = *table_of(b);
    const size_t pair = t.whole ? SIZE_MAX : pair_of(b, group, last);
    litryn_optimizer_table_learnt *learnt;
    TRY(learnt_make(b, t.first, &learnt));
    if (t.whole)
    {
        learnt->told = last > learnt->told ? last : learnt->told;
    }
    const bool opens =
        !group->line || litryn_optimizer_line_region(b->result, group->line - 1) != region;
    if (!opens && litryn_optimizer_break_region(f, litryn_paragraph_flow_break(f, group->paragraph),
                                                region + 1) < f->region_count)
    {
        return litryn_optimizer_group_on(b, group->paragraph, group->line,
                                         LITRYN_PARAGRAPH_KEEP_TOGETHER, t.whole ? t.first : pair);
    }
    if (t.whole)
    {
        learnt->splits = true;
    }
    else
    {
        learnt->parted[learnt->parted[0] != SIZE_MAX] = pair;
    }
    const bool tried = group_tried(b, group->paragraph);
    litryn_optimizer_moved_drop(b, group->paragraph, last + 1);
    return tried ? tried_note(b, group->paragraph) : LITRYN_OK;
}

/* The table is placed again from the first keep group it was placed in, its body rows holding back
 * `reserve`: nothing of that holds, or of what was tried past it up to paragraph `last`, but that
 * it parts, which the same place told. */
static litryn_result table_again(builder *b, size_t last, litryn_layout_unit reserve, bool settled)
{
    const litryn_optimizer_table *t = table_of(b);
    litryn_optimizer_table_learnt *learnt;
    TRY(learnt_make(b, t->first, &learnt));
    const bool splits = learnt->splits;
    const size_t told = learnt->told;
    learnt->reserve = reserve;
    learnt->measured = true;
    learnt->settled = settled;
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
    const bool tried = splits && group_tried(b, b->table_again.paragraph);
    litryn_optimizer_text_again(b, &b->table_again, last);
    learnt->splits = splits;
    learnt->told = told;
    return tried ? tried_note(b, b->table_again.paragraph) : LITRYN_OK;
}

bool litryn_optimizer_row_parts(const litryn_paragraph_flow *f, size_t pi, bool kept)
{
    /* A header row's place is with the rows after it, and the last body row's with the footer
     * rows, in one keep group. */
    const unsigned char cell = litryn_paragraph_flow_cell(f, pi);
    return (cell & LITRYN_FLOW_ROW_OPENS) && !(cell & LITRYN_FLOW_TABLE_OPENS) && pi && !kept &&
           litryn_paragraph_flow_row_role(f, pi) == LITRYN_FLOW_ROW_BODY &&
           litryn_paragraph_flow_row_role(f, pi - 1) == LITRYN_FLOW_ROW_BODY;
}

size_t litryn_optimizer_rows_again(const builder *b, size_t first, size_t last)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_optimizer_foot *feet = b->result->feet.data;
    size_t k = b->result->feet.length;
    while (k && feet[k - 1].paragraph >= first)
    {
        --k;
    }
    for (size_t pi = first; pi <= last && k < b->result->feet.length;)
    {
        if (!litryn_paragraph_flow_cell(f, pi))
        {
            ++pi;
            continue;
        }
        if (litryn_paragraph_flow_row_role(f, pi) == LITRYN_FLOW_ROW_BODY &&
            !litryn_optimizer_cut_of(b, pi).bare &&
            (feet[k].reserved ||
             (pi == first && table_of(b)->header &&
              litryn_optimizer_row_parts(f, pi, litryn_optimizer_kept_on(b, pi - 1)))))
        {
            return pi;
        }
        pi = feet[k++].paragraph + 1;
    }
    return SIZE_MAX;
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

/* A row opens where the cursor stands, past a full region, the break before its table and to the
 * paragraph's floor, a table's first below its space above. One in another region than the row
 * before it goes on with the table there, below its header rows repeated at the region's top. */
static litryn_result row_opens(builder *b, size_t pi, const litryn_optimizer_group *group)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const bool opens = (litryn_paragraph_flow_cell(f, pi) & LITRYN_FLOW_TABLE_OPENS) != 0;
    /* Where the row before it ended: the cursor it closed at. */
    const size_t before = b->row_entered = b->cursor.region;
    litryn_optimizer_skip_full(b, &b->cursor);
    litryn_optimizer_past_break(b, pi);
    /* A footnote area stays with the region it is in: the floor's region opens without it. */
    while (b->cursor.region < litryn_optimizer_floor(b, pi))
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
        b->tried = b->tried_table == pi ? b->tried : *group;
        b->tried_table = pi;
        litryn_optimizer_table table = {.first = pi,
                                        .region = b->cursor.region,
                                        .above = {.paragraph = SIZE_MAX - 1},
                                        .group = b->tried};
        const litryn_optimizer_table_learnt *learnt = learnt_of(b, pi);
        table.whole = pi < b->notes_from && litryn_paragraph_flow_keep(f, pi).together &&
                      !(learnt && learnt->splits);
        if (table.whole)
        {
            table.settled = true; /* Nothing stands again. */
        }
        else if (learnt && learnt->measured)
        {
            table.reserve = learnt->reserve;
            table.settled = learnt->settled;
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
    litryn_optimizer_table *t = table_of(b);
    if (b->cursor.region != before && b->cursor.region < f->region_count && !b->cursor.used &&
        litryn_optimizer_row_parts(f, pi, pi && litryn_optimizer_kept_on(b, pi - 1)))
    {
        const litryn_layout_unit extent = litryn_paragraph_flow_region(f, b->cursor.region).extent;
        const litryn_layout_unit below = held_back(b, pi, b->cursor.region);
        bool bare = litryn_optimizer_cut_of(b, pi).bare;
        if (!bare && (t->header >= extent || below >= extent - t->header) &&
            !litryn_optimizer_later_holds(b, b->cursor.region, extent + 1))
        {
            /* They alone fill every region from here on: no row need be tried between them. */
            litryn_optimizer_moved *moved;
            TRY(litryn_optimizer_moved_make(b, pi, &moved));
            moved->cut.bare = bare = true;
        }
        b->cursor.used = bare ? 0 : t->header;
    }
    b->row_top = b->cursor;
    b->row_region = b->cursor.region;
    b->row_first = pi;
    b->row_line = b->result->line_count;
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
        ((cell & LITRYN_FLOW_ROW_OPENS) && pi && !litryn_optimizer_kept_on(b, pi - 1)))
    {
        b->overflow_row = SIZE_MAX;
        litryn_vector_clear(&b->cells); /* No cell spans rows into a keep group's first. */
        b->note_rows = SIZE_MAX;
    }
    if (cell & LITRYN_FLOW_ROW_OPENS)
    {
        TRY(row_opens(b, pi, group));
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
    if (litryn_paragraph_flow_row_role(f, pi) != LITRYN_FLOW_ROW_BODY)
    {
        const litryn_layout_unit from = foot.region == b->row_top.region ? b->row_top.used : 0;
        const litryn_optimizer_again again = {.paragraph = pi,
                                              .rows = cell.rows,
                                              .height = foot.used - from,
                                              .top = !b->row_top.used};
        TRY(litryn_vector_append(&b->again, &again, 1));
    }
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
    row_past(b, end.region < f->region_count &&
                    end.used > row_extent(b, end.region) - b->turn_top.area);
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
        row_past(b, last->region < f->region_count &&
                        end > row_extent(b, last->region) - b->cursor.area);
    }
    return cell_placed(b, pi, b->cursor);
}

/* A row closes: at its top, or the lowest of the cells it is the last row of; where no row has to
 * stand with it after it (`parts`), of every cell, one that spans on too. */
static litryn_optimizer_cursor row_foot(builder *b, bool parts)
{
    litryn_optimizer_cursor foot = b->row_top;
    litryn_optimizer_cell *cells = b->cells.data;
    for (size_t k = 0; k < b->cells.length; ++k)
    {
        const litryn_optimizer_cursor at = cells[k].foot;
        cells[k].rows = parts ? 0 : cells[k].rows - 1;
        if (!cells[k].rows &&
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

/* The row's footnotes (litryn_paragraph_flow.notes), referenced from any of its cells, with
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
    if (!f->note_count || (b->cells.length && litryn_optimizer_kept_on(b, pi)) ||
        lines <= b->note_rows)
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
    TRY(litryn_optimizer_note_fits(b, end, &text, end->used, 0, opens ? end->used : -1, &claim,
                                   &fits));
    b->note_rows = SIZE_MAX;
    if (fits)
    {
        litryn_optimizer_note_place(b, end, &text, &claim);
    }
    else
    {
        bool yields;
        TRY(litryn_optimizer_notes_yield(b, group, pi, &yields));
        b->table_again = yields ? *group : b->table_again;
        b->table_redo |= yields;
    }
    row_past(b, !fits);
    end->used -= reserved;
    return LITRYN_OK;
}

/* Where the row opens its keep group and one of its cells began in a later region than it did: a
 * row stands in one region, so it opens in the last they began in. Its group is placed again from
 * that region (its floor), as a row moved there is, below repeated header rows, or, where no later
 * one has more room, in its own without what took it. */
static litryn_result row_goes_on(builder *b, const litryn_optimizer_group *group)
{
    if (group->paragraph != b->row_first || b->row_region <= b->row_top.region)
    {
        return LITRYN_OK;
    }
    bool gives;
    TRY(litryn_optimizer_group_gives(b, group, b->row_top.region, b->row_first, &gives));
    if (!gives && b->row_region > litryn_optimizer_floor(b, group->paragraph))
    {
        litryn_optimizer_moved *moved;
        TRY(litryn_optimizer_moved_make(b, group->paragraph, &moved));
        moved->floor = b->row_region;
    }
    b->table_again = *group;
    b->table_redo = true;
    return LITRYN_OK;
}

/* One extent below another. */
static litryn_layout_unit below(litryn_layout_unit top, litryn_layout_unit height)
{
    return top > INT64_MAX - height ? INT64_MAX : top + height;
}

/* What the table's header or footer rows, the last closed by paragraph `last`, take where they
 * stand again: one below another, however they part where they stand. *top, whether the first
 * stands at a region's top, where what is above it leaves nothing. */
static litryn_layout_unit rows_extent(builder *b, size_t last, bool *top_row)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const unsigned char role = litryn_paragraph_flow_row_role(f, last);
    litryn_optimizer_again *cells = b->again.data;
    const size_t count = b->again.length;
    size_t row = count;
    while (row && cells[row - 1].paragraph >= table_of(b)->first &&
           litryn_paragraph_flow_row_role(f, cells[row - 1].paragraph) == role)
    {
        cells[--row].low = 0;
    }
    *top_row = row < count && cells[row].top;
    litryn_layout_unit top = 0;
    for (size_t k = row; k < count; ++k)
    {
        const size_t ends = cells[k].rows <= count - row ? row + cells[k].rows - 1 : count - 1;
        const litryn_layout_unit foot = below(top, cells[k].height);
        cells[ends].low = foot > cells[ends].low ? foot : cells[ends].low;
        if (litryn_paragraph_flow_cell(f, cells[k].paragraph) & LITRYN_FLOW_ROW_CLOSES)
        {
            top = below(top, litryn_paragraph_flow_row_height(f, cells[k].paragraph));
            top = cells[row].low > top ? cells[row].low : top;
            ++row;
        }
    }
    return top;
}

/* The table closes. Unless its body rows are known to have held back its footer rows'
 * extent, it is placed again with that where they did not, or where objects waited for it. A keep
 * group still to be placed again is first. What stands again is below a row: at a region's top
 * they may take another extent, which is asked once more. */
static litryn_result table_closes(builder *b, size_t pi, const litryn_optimizer_group *group)
{
    const litryn_optimizer_table *t = table_of(b);
    size_t cause;
    litryn_optimizer_cut cut;
    if (t->settled || litryn_optimizer_keep_violation(b, group->paragraph, pi, &cause, &cut) !=
                          LITRYN_PARAGRAPH_KEEP_NONE)
    {
        return LITRYN_OK;
    }
    bool top = false;
    const litryn_layout_unit due =
        litryn_paragraph_flow_row_role(b->request->flow, pi) == LITRYN_FLOW_ROW_FOOTER
            ? rows_extent(b, pi, &top)
            : 0;
    return due != t->reserve || t->waiting
               ? table_again(b, pi, due, t->learnt || !top || due == t->reserve)
               : LITRYN_OK;
}

/* What the plans of paragraph pi, which closes a cell, and of its table's first hold of the row:
 * the next paragraph starts at the cursor, and a row it closes ends `used` down its region,
 * `reserved` held back below it. The first tells what its own keep group's rows do, and its header
 * rows, which may have parted from it. */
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
        row->open = litryn_optimizer_row_open(b, pi);
        row->ends =
            (litryn_paragraph_flow_cell(b->request->flow, pi) & LITRYN_FLOW_TABLE_CLOSES) != 0;
        row->next = litryn_optimizer_cursor_step(&start, &b->cursor);
        row->foot = used - (row->next.region ? 0 : start.used);
        row->reserved = reserved;
        TRY(litryn_optimizer_reuse_row_exits(
            b, pi, pi == b->row_first ? b->row_entered : b->row_top.region, &b->cursor));
    }
    if (t->first < group->paragraph &&
        litryn_paragraph_flow_row_role(b->request->flow, pi) != LITRYN_FLOW_ROW_HEADER)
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
 * cells take their alignment within it. It does not fit past the region's end
 * (litryn_paragraph_flow.cells), nor a body row past where its table's footer rows, held back,
 * would start; one that stands past the end all the same fills the region. */
static litryn_result row_closes(builder *b, size_t pi, const litryn_optimizer_group *group)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const bool closes = (litryn_paragraph_flow_cell(f, pi) & LITRYN_FLOW_TABLE_CLOSES) != 0;
    const unsigned char role = litryn_paragraph_flow_row_role(f, pi);
    litryn_optimizer_cursor end = row_foot(b, closes || !litryn_optimizer_kept_on(b, pi));
    const litryn_layout_unit least = litryn_paragraph_flow_row_height(f, pi);
    if (least && end.region == b->row_top.region)
    {
        if (least > INT64_MAX - b->row_top.used)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_layout_unit bottom = b->row_top.used + least;
        end.used = bottom > end.used ? bottom : end.used;
        if (end.region < f->region_count && end.used > row_extent(b, end.region) - end.area)
        {
            row_past(b, true);
            end.used = row_extent(b, end.region) - end.area;
        }
    }
    TRY(cells_stand(b, &end));
    const litryn_layout_unit reserved =
        role == LITRYN_FLOW_ROW_BODY ? held_back(b, b->row_first, b->row_top.region) : 0;
    const litryn_optimizer_foot foot = {.paragraph = pi,
                                        .end = b->result->line_count,
                                        .region = end.region,
                                        .used = end.used,
                                        .reserved = reserved};
    TRY(litryn_vector_append(&b->result->feet, &foot, 1));
    TRY(row_notes(b, pi, group, reserved, &end));
    end.used = foot.used;
    b->cursor = end;
    if (end.region < f->region_count)
    {
        const litryn_layout_unit full =
            litryn_paragraph_flow_region(f, end.region).extent - end.area;
        b->cursor.used = end.used < full ? end.used : full;
        row_past(b, reserved && end.used > full - reserved);
    }
    TRY(b->table_redo ? LITRYN_OK : row_goes_on(b, group));
    if (b->table_redo)
    {
        return LITRYN_OK;
    }
    if (role == LITRYN_FLOW_ROW_HEADER &&
        (closes || litryn_paragraph_flow_row_role(f, pi + 1) != role))
    {
        bool top;
        table_of(b)->header = rows_extent(b, pi, &top);
    }
    TRY(closes ? table_closes(b, pi, group) : LITRYN_OK);
    if (b->table_redo)
    {
        return LITRYN_OK;
    }
    if (closes && LITRYN_FLOW_HAS(f, table_spaces, LITRYN_FLOW_HAS_TABLE_SPACES) &&
        b->overflow_row == SIZE_MAX)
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
    if (cell && pi == b->row_first && b->row_entered < b->row_top.region)
    {
        /* The first of more in its cell: the row opened further on than the text before it ended.
         */
        litryn_optimizer_cursor start;
        litryn_optimizer_row *row;
        TRY(litryn_optimizer_reuse_row(b, pi, &start, &row));
        return row ? litryn_optimizer_reuse_row_exits(b, pi, b->row_entered, &b->row_top)
                   : LITRYN_OK;
    }
    return LITRYN_OK;
}
