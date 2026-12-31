#include "edit_general_internal.h"

#include "command_names.h"
#include "edit_fragment.h"
#include "litryn/source.h"
#include "litryn/vector.h"
#include "prose_group.h"
#include "syntax_internal.h"

#include <string.h>

/* Only the scopes on the path were read. */
static void copy_path(scope_path *to, const scope_path *from)
{
    to->depth = from->depth;
    to->margin = from->margin;
    to->overflow = from->overflow;
    memcpy(to->at, from->at, from->depth * sizeof(*from->at));
}

static bool any_kind(const scope_path *p, size_t from, scope_kind a, scope_kind b, scope_kind d)
{
    for (size_t i = from; i < p->depth; ++i)
    {
        if (p->at[i].kind == a || p->at[i].kind == b || p->at[i].kind == d)
        {
            return true;
        }
    }
    return false;
}

/* Whether a scope from `from` on is prose written as a literal group: what changes its text is
 * planned with the group opened (litryn_general_edit_groups_open). */
static bool prose_group(const scope_path *p, size_t from)
{
    for (size_t i = from; i < p->depth; ++i)
    {
        if (p->at[i].literal && p->at[i].kind != SCOPE_LITERAL && p->at[i].kind != SCOPE_VERBATIM)
        {
            return true;
        }
    }
    return false;
}

/* The text the table cells' parts in [a, b) hold, as deletions in order: every row, cell and
 * separator stays, as do the spacing and comments between them and a caption the range starts or
 * ends in; a wrapper or call the range holds whole goes whole, and one it holds part of keeps its
 * header and closer. */
static litryn_result clear_cells(const general_context *c, size_t body, size_t a, size_t b,
                                 litryn_vector *out)
{
    for (size_t child = child_reaching(c, body, a); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK)
        {
            return r;
        }
        const size_t start = info.start;
        const size_t end = info.start + info.length;
        if (start >= b)
        {
            break;
        }
        if (end <= a || !info.length)
        {
            continue;
        }
        if (info.kind == LITRYN_SYNTAX_TOKEN || info.kind == LITRYN_SYNTAX_CELL_SEPARATOR ||
            info.kind == LITRYN_SYNTAX_TRIVIA || info.kind == LITRYN_SYNTAX_SOFT_NEWLINE ||
            info.kind == LITRYN_SYNTAX_BLANK_LINE || info.kind == LITRYN_SYNTAX_COMMENT)
        {
            continue;
        }
        scope sc;
        if (litryn_general_scope_of(c, child, &info, &sc))
        {
            const bool cells = sc.kind == SCOPE_TABLE || sc.kind == SCOPE_ROW ||
                               sc.kind == SCOPE_CELL ||
                               (sc.caption && ((sc.open_end <= a && a <= sc.close_start) ||
                                               (sc.open_end <= b && b <= sc.close_start)));
            /* Held whole, or its body is: it goes with its header and closer. */
            if (!cells && ((start >= a && end <= b) || (a <= sc.open_end && sc.close_start <= b)))
            {
                const span d = {start, end};
                r = litryn_vector_push(out, &d, sizeof(d));
            }
            else if (!cells && sc.kind != SCOPE_INLINE && sc.kind != SCOPE_LITERAL && !sc.caption)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* Part of a block in a cell: not cleared. */
            }
            else
            {
                r = clear_cells(c, sc.body, a, b, out);
            }
        }
        else if (info.kind == LITRYN_SYNTAX_PARAGRAPH ||
                 info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT ||
                 info.kind == LITRYN_SYNTAX_CONTENT)
        {
            r = clear_cells(c, child, a, b, out);
        }
        else if (info.child_count && (start < a || end > b))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Part of a call or value: not cleared. */
        }
        else
        {
            const span d = {start > a ? start : a, end < b ? end : b};
            r = litryn_vector_push(out, &d, sizeof(d));
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return LITRYN_OK;
}

/* Whether text of its cell stands at the end `at` of a range, on the side of it that stays: the
 * byte `beside` there is none of the cell's edge. */
static bool cell_text(const general_context *c, size_t beside)
{
    unsigned char x = 0;
    return byte_at(c, beside, &x) && !blank(x) && x != '|' && x != '{' && x != '}';
}

/* The deletions clearing the text in [a, b) of a table's cells (clear_cells), in order, into
 * `spans`: spacing at a cell's edge stays, as each deletion loses the blank bytes it starts or
 * ends with beside a kept part (never at a or b). Those of one cell are one, with what is blank
 * between them, and between them and an end of the range within text. INVALID_ARGUMENT: not
 * cleared. */
static litryn_result table_spans(const general_context *c, size_t body, size_t a, size_t b,
                                 litryn_vector *spans, size_t *count)
{
    *count = 0;
    litryn_result r = clear_cells(c, body, a, b, spans);
    if (r != LITRYN_OK)
    {
        return r;
    }
    span *all = spans->data;
    for (size_t i = 0; i < spans->length; ++i)
    {
        span d = all[i];
        unsigned char x;
        while (d.start < d.end && d.start != a && byte_at(c, d.start, &x) && blank(x))
        {
            ++d.start;
        }
        while (d.end > d.start && d.end != b && byte_at(c, d.end - 1, &x) && blank(x))
        {
            --d.end;
        }
        if (d.start == d.end)
        {
            continue;
        }
        d.start = !*count && a && cell_text(c, a - 1) && blank_between(c, a, d.start) ? a : d.start;
        if (*count && blank_between(c, all[*count - 1].end, d.start))
        {
            all[*count - 1].end = d.end;
        }
        else
        {
            all[(*count)++] = d;
        }
    }
    span *const last = *count ? &all[*count - 1] : NULL;
    if (last && cell_text(c, b) && blank_between(c, last->end, b))
    {
        last->end = b;
    }
    return LITRYN_OK;
}

/* Whether the spans deleted from all[i] on, up to all[*last], take all the text of the cell all[i]
 * is in, the first of them there: *bare for a cell of a bare row, else that of a `\\cell` or the
 * table's caption, *cell. */
static bool cell_emptied(const general_context *c, const span *all, size_t count, size_t i,
                         bool *bare, size_t *last, scope *cell)
{
    scope_path path;
    if (litryn_general_path_of(c, all[i].start, &path) != LITRYN_OK || path.overflow || !path.depth)
    {
        return false;
    }
    *cell = path.at[path.depth - 1];
    *bare = cell->kind == SCOPE_ROW;
    *last = i;
    if (!*bare && cell->kind != SCOPE_CELL && !cell->caption)
    {
        return false;
    }
    const size_t left = litryn_general_noted_start(c, all[i].start, cell->open_end);
    size_t right = litryn_general_noted_end(c, all[i].end, cell->close_start);
    while (*last + 1 < count && all[*last + 1].start == right)
    {
        right = litryn_general_noted_end(c, all[++*last].end, cell->close_start);
    }
    unsigned char x = 0;
    return (left == cell->open_end || (*bare && byte_at(c, left - 1, &x) && x == '|' &&
                                       (!byte_at(c, left - 2, &x) || x != '\\'))) &&
           (right == cell->close_start || (*bare && byte_at(c, right, &x) && x == '|'));
}

/* The deletions `all` of the text of a table's cells (table_spans) as planned edits, what is typed,
 * `typed` bytes from `text`, where the range starts at `a`, in the first of them or alone. A cell
 * left with no text keeps a caret: a bare one, which has none, is written `\\cell{}`. *caret is
 * after the text typed, or in the cell the range starts in, `own`, where that is empty then,
 * *vacant. */
static litryn_result cleared_cells(const general_context *c, const scope *own, const span *all,
                                   size_t count, size_t a, size_t text, size_t typed,
                                   litryn_vector *bytes, litryn_vector *plan, size_t *caret,
                                   bool *vacant)
{
    static const char empty[] = "\\cell{}";
    /* Where the range starts, or the start of a wrapper it empties there. */
    const size_t at = count && all[0].start < a ? all[0].start : a;
    const bool carried = count && all[0].start == at;
    size_t below = SIZE_MAX; /* The line below the comments that cell keeps, where the caret is. */
    *caret = at + typed;
    *vacant = !typed && blank_between(c, own->open_end, own->close_start);
    litryn_result r = LITRYN_OK;
    if (typed && !carried)
    {
        const planned_edit lone = {at, at, text, typed};
        r = litryn_vector_push(plan, &lone, sizeof(lone));
    }
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const bool holds = typed && carried && i == 0;
        const bool starts = carried && i == 0;
        bool bare = false;
        size_t last = i;
        scope cell;
        const bool emptied = cell_emptied(c, all, count, i, &bare, &last, &cell);
        planned_edit e = {all[i].start, all[i].end, holds ? text : bytes->length,
                          holds ? typed : 0};
        /* Its paragraphs go as one, and with nothing typed the lines round them. */
        for (; emptied && i < last && blank_between(c, all[i].end, all[i + 1].start); ++i)
        {
            e.end = all[i + 1].end;
        }
        if (emptied && !holds && !bare)
        {
            e.start = blank_between(c, cell.open_end, e.start) ? cell.open_end : e.start;
            e.end = blank_between(c, e.end, cell.close_start) ? cell.close_start : e.end;
        }
        else if (emptied && !holds)
        {
            r = append(bytes, empty, sizeof(empty) - 1);
            e.length = bytes->length - e.offset;
        }
        r = r == LITRYN_OK ? litryn_vector_push(plan, &e, sizeof(e)) : r;
        if (emptied && !holds && starts)
        {
            *vacant = true;
            *caret = e.start + (bare ? sizeof(empty) - 2 : 0);
            size_t from = cell.open_end;
            for (size_t k = 0; !bare && k <= last + 1; ++k)
            {
                span notes;
                const size_t to = k <= last ? all[k].start : cell.close_start;
                if (litryn_general_notes_alone(c, from, to, &notes) && notes.start < notes.end)
                {
                    below = notes.end;
                }
                from = k <= last ? all[k].end : to;
            }
        }
    }
    *caret = below != SIZE_MAX ? below : *caret;
    const planned_edit *const edits = plan->data;
    for (size_t i = 0; below != SIZE_MAX && i < plan->length; ++i)
    {
        *caret -= edits[i].end <= below ? edits[i].end - edits[i].start - edits[i].length : 0;
    }
    return r;
}

/* cleared_cells for the range [a, b) of the table `body`, `text` typed where it starts, or a line
 * break with `breaks` and no text, as what stays round that place takes it: a `\\verb` as it is,
 * its delimiters written again where they would end in it, and a bare cell with its `|` escaped.
 * INVALID_ARGUMENT: not cleared. */
static litryn_result cells_typed(const general_context *c, const scope_path *pa, size_t body,
                                 size_t a, size_t b, const unsigned char *text, size_t length,
                                 bool breaks, litryn_general_edit *g, litryn_vector *plan,
                                 size_t *caret, bool *vacant)
{
    static const unsigned char line[] = "\n";
    litryn_vector *const bytes = &g->bytes;
    litryn_vector spans = {0};
    size_t count = 0;
    litryn_result r = litryn_vector_init(&spans, c->allocator, sizeof(span), _Alignof(span));
    r = r == LITRYN_OK ? table_spans(c, body, a, b, &spans, &count) : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&spans);
        return r;
    }
    const span *const all = spans.data;
    const size_t at = count && all[0].start < a ? all[0].start : a;
    const scope *into = &pa->at[pa->depth - 1];
    while (into > pa->at && into->open_end > at)
    {
        --into; /* It goes with its text. */
    }
    const size_t typed = bytes->length;
    respelling own;
    const respelling *spelled = NULL;
    size_t doubled = 0;
    if (into->literal && (length || breaks))
    {
        text = length ? text : line;
        length = length ? length : 1;
        r = into->kind == SCOPE_LITERAL
                ? litryn_general_kept_spelling(c, pa, 0, 0, a, text, length, &own, &spelled)
                : LITRYN_ERROR_INVALID_ARGUMENT;
        r = r == LITRYN_OK ? append(bytes, text, length) : r;
        doubled = litryn_general_ending_taken(c, into, text, length, false);
        r = r == LITRYN_OK && doubled ? append(bytes, line, 1) : r;
    }
    else if (length)
    {
        /* The cell ends behind it, where a space shows nothing. */
        r = litryn_general_append_typed(g, text, length, c->hides && c->hides[0], true,
                                        into->kind == SCOPE_ROW);
    }
    else if (breaks)
    {
        r = litryn_general_atom(g, "\\newline");
    }
    const size_t written = bytes->length - typed;
    planned_edit delimiters[2] = {0};
    for (size_t i = 0; r == LITRYN_OK && spelled && i < 2; ++i)
    {
        delimiters[i] = i ? (planned_edit){into->close_start, spelled->close_end, bytes->length, 0}
                          : (planned_edit){spelled->open, into->open_end, bytes->length, 0};
        r = litryn_general_literal_delimiter(bytes, i ? ']' : '[', spelled->level);
        delimiters[i].length = bytes->length - delimiters[i].offset;
    }
    r = r == LITRYN_OK ? cleared_cells(c, &pa->at[pa->depth - 1], all, count, a, typed, written,
                                       bytes, plan, caret, vacant)
                       : r;
    *caret -= doubled;
    for (size_t i = 0; r == LITRYN_OK && spelled && i < 2; ++i)
    {
        /* Before what is typed, the plan's first, and right after it. */
        r = litryn_vector_push(plan, &delimiters[i], sizeof(delimiters[i]));
        planned_edit *const edits = plan->data;
        for (size_t k = plan->length - 1; r == LITRYN_OK && k > 2 * i; --k)
        {
            edits[k] = edits[k - 1];
            edits[k - 1] = delimiters[i];
        }
    }
    *caret += spelled ? delimiters[0].length - (delimiters[0].end - delimiters[0].start) : 0;
    litryn_vector_destroy(&spans);
    return r;
}

/* Whether an edit of [a, b), in the body of the row `row`, is one of the text of a bare cell there
 * that goes on holding text: no other cell is met, and with nothing typed some of it stays. */
static bool in_bare_cell(const general_context *c, const scope *row, size_t a, size_t b, bool typed)
{
    litryn_syntax_node_info info;
    scope cell;
    for (size_t id = child_reaching(c, row->body, a + 1);
         id != LITRYN_SYNTAX_NONE && node(c, id, &info) == LITRYN_OK && info.start < b;
         id = next_sibling(c, id))
    {
        if (info.kind == LITRYN_SYNTAX_CELL_SEPARATOR || info.kind == LITRYN_SYNTAX_COMMENT ||
            (litryn_general_scope_of(c, id, &info, &cell) && cell.kind == SCOPE_CELL))
        {
            return false;
        }
    }
    const span all = {a, b};
    bool bare = false;
    size_t last;
    return typed || !cell_emptied(c, &all, 1, 0, &bare, &last, &cell);
}

/* Delete, Backspace, typing or Enter over a range from one table cell to another of one table,
 * pa->at[table - 1] (EDITING "Clearing cells"): the cells' text goes and the table stays; what is
 * typed (Enter: a line break) goes into the first cell, where the range starts. */
static litryn_result plan_clear(const general_context *c, const scope_path *pa, size_t table,
                                size_t a, size_t b, const unsigned char *text, size_t length,
                                bool line_break, litryn_general_edit *g, bool *planned)
{
    litryn_vector plan = {0};
    litryn_result r =
        litryn_vector_init(&plan, c->allocator, sizeof(planned_edit), _Alignof(planned_edit));
    size_t caret = 0;
    bool vacant = false;
    r = r == LITRYN_OK ? cells_typed(c, pa, pa->at[table - 1].body, a, b, text, length, line_break,
                                     g, &plan, &caret, &vacant)
                       : r;
    *planned = r == LITRYN_OK && !plan.length; /* The range holds no text: nothing to delete. */
    if (r == LITRYN_OK && plan.length)
    {
        r = litryn_general_commit(
            c, plan.data, plan.length, caret,
            vacant ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
            vacant ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START : LITRYN_AUTHORED_EDIT_POST_TEXT, g,
            planned);
    }
    litryn_vector_destroy(&plan);
    return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
}

static litryn_result plan_edits(const general_context *c, size_t a, size_t b,
                                const unsigned char *text, size_t length,
                                litryn_general_edit_kind kind, bool apart, litryn_general_edit *g,
                                bool *planned);

/* Delete, Backspace, typing or Enter over a range with an end in a table's cell and the other
 * outside that table (EDITING "The general edit"): the cells' text in the range is cleared as
 * between two cells, and the text outside the tables is edited as a range of its own, no paragraph
 * joined to a table's. What is typed (Enter: a line break in a cell) goes where the range starts.
 */
static litryn_result plan_across(const general_context *c, const scope_path *pa,
                                 const scope_path *pb, size_t common, size_t a, size_t b,
                                 const unsigned char *text, size_t length,
                                 litryn_general_edit_kind kind, litryn_general_edit *g,
                                 bool *planned)
{
    size_t ta = pa->depth;
    size_t tb = pb->depth;
    for (size_t k = common; k < pa->depth && ta == pa->depth; ++k)
    {
        ta = pa->at[k].kind == SCOPE_TABLE ? k : ta;
    }
    for (size_t k = common; k < pb->depth && tb == pb->depth; ++k)
    {
        tb = pb->at[k].kind == SCOPE_TABLE ? k : tb;
    }
    const bool in_a = ta < pa->depth;
    const bool in_b = tb < pb->depth;
    if (!in_a && !in_b)
    {
        return LITRYN_OK;
    }
    /* The text outside: past the table the range starts in, and past the blocks that end after
     * it, to the end of what stands before the one it ends in. */
    size_t from = a;
    size_t to = b;
    size_t past = a;
    size_t next = b;
    size_t limit = a;
    const scope *round = NULL; /* What the first table stands in, but for what holds both ends. */
    for (size_t k = ta; in_a && k >= common && (k == ta || from == limit); --k)
    {
        round = k == common ? NULL : &pa->at[k - 1];
        limit = round ? round->close_start : b;
        past = pa->at[k].end;
        from = litryn_general_noted_end(c, past, limit);
    }
    for (size_t k = tb; in_b && k >= common && (k == tb || to == limit); --k)
    {
        limit = k == common ? from : pb->at[k - 1].open_end;
        next = pb->at[k].start;
        to = litryn_general_noted_start(c, next, limit);
    }
    const bool split = kind == LITRYN_GENERAL_EDIT_SPLIT;
    size_t caret = a;
    litryn_authored_edit_affinity affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    litryn_authored_edit_post_kind post_kind = LITRYN_AUTHORED_EDIT_POST_TEXT;
    litryn_result r = LITRYN_OK;
    if (from < to || (!in_a && (length || split)))
    {
        /* What stands after a table has no paragraph to join: it keeps its own blocks, and what
         * ends the first table's own stays as it is where no more goes. */
        const bool within =
            round && round->end <= next && litryn_general_noted_end(c, round->end, next) == next;
        /* What is typed before a table ends its paragraph, where a space shows nothing. */
        const bool hides[2] = {c->hides && c->hides[0], true};
        general_context before = *c;
        before.hides = hides;
        r = in_a ? plan_edits(c, past, within ? litryn_general_closer_line(c, round) : next, NULL,
                              0, LITRYN_GENERAL_EDIT_REPLACE, !within, g, planned)
                 : plan_edits(&before, from, to, text, length, kind, false, g, planned);
        if (r != LITRYN_OK || !*planned || !g->edits.length)
        {
            return r;
        }
        *planned = false;
        caret = g->post.start;
        affinity = g->post.start_affinity;
        post_kind = g->post.kind;
        litryn_vector_clear(&g->atoms);
    }
    /* The edits in order: the first table's cells, the text between, the last table's cells. */
    litryn_vector spans = {0};
    litryn_vector plan = {0};
    r = litryn_vector_init(&spans, c->allocator, sizeof(span), _Alignof(span));
    r = r == LITRYN_OK
            ? litryn_vector_init(&plan, c->allocator, sizeof(planned_edit), _Alignof(planned_edit))
            : r;
    bool vacant = false;
    size_t count = 0;
    if (r == LITRYN_OK && in_a)
    {
        r = cells_typed(c, pa, pa->at[ta].body, a, pa->at[ta].close_start, text, length, split, g,
                        &plan, &caret, &vacant);
        affinity = vacant ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        post_kind =
            vacant ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START : LITRYN_AUTHORED_EDIT_POST_TEXT;
    }
    const litryn_source_edit *const outer = g->edits.data;
    for (size_t i = 0; r == LITRYN_OK && i < g->edits.length; ++i)
    {
        const planned_edit e = {outer[i].start, outer[i].start + outer[i].delete_length,
                                ((const size_t *)g->offsets.data)[i], outer[i].insert_length};
        r = litryn_vector_push(&plan, &e, sizeof(e));
    }
    if (r == LITRYN_OK && in_b)
    {
        size_t unused = 0;
        litryn_vector_clear(&spans);
        r = table_spans(c, pb->at[tb].body, pb->at[tb].open_end, b, &spans, &count);
        r = r == LITRYN_OK
                ? cleared_cells(c, &pb->at[pb->depth - 1], spans.data, count, pb->at[tb].open_end,
                                0, 0, &g->bytes, &plan, &unused, &vacant)
                : r;
    }
    *planned = r == LITRYN_OK && !plan.length; /* The range holds no text: nothing to delete. */
    if (r == LITRYN_OK && plan.length)
    {
        litryn_vector_clear(&g->edits);
        litryn_vector_clear(&g->offsets);
        r = litryn_general_commit(c, plan.data, plan.length, caret, affinity, post_kind, g,
                                  planned);
    }
    litryn_vector_destroy(&plan);
    litryn_vector_destroy(&spans);
    return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
}

/* Whether the body of `s` holds nothing outside [start, end) but blanks, comments and objects
 * standing free, one of these at least: a story's caret stands behind them. ends[0] is the end of
 * the last one before `start`, else the body's start, ends[1] that of the last of all. */
static bool free_alone(const general_context *c, const scope *s, size_t start, size_t end,
                       size_t ends[2])
{
    bool any = false;
    ends[0] = ends[1] = s->open_end;
    for (part_walk w = litryn_general_part_beside(c, s->body, s->open_end, true);
         w.id != LITRYN_SYNTAX_NONE; litryn_general_part_next(c, &w))
    {
        const bool closes = w.info.start >= s->close_start;
        const bool gone = w.info.start >= start && w.info.start + w.info.length <= end;
        const bool blank_part = w.info.kind == LITRYN_SYNTAX_BLANK_LINE ||
                                w.info.kind == LITRYN_SYNTAX_COMMENT ||
                                blank_between(c, w.info.start, w.info.start + w.info.length);
        if (closes)
        {
            break;
        }
        if (!gone && !blank_part && !litryn_general_stands_free(c, w.id, &w.info))
        {
            return false;
        }
        if (!gone && !blank_part)
        {
            any = true;
            ends[1] = w.info.start + w.info.length;
            ends[0] = w.info.start < start ? ends[1] : ends[0];
        }
    }
    return any;
}

/* Deleting [a, b), nothing but blank lines and comments between two paragraphs of one body, makes
 * one paragraph of them that keeps each comment on the line of its own it has (LANGUAGE "Comments
 * and escapes"): of each run of white space beside a comment one line ending stays, with the
 * indentation after it. *taken, whether the range is that. */
static litryn_result plan_noted(const general_context *c, const scope_path *pa,
                                const scope_path *pb, size_t common, size_t a, size_t b,
                                litryn_general_edit *g, bool *planned, bool *taken)
{
    size_t from = a;
    size_t to = b;
    size_t i = pa->depth;
    size_t k = pb->depth;
    for (; i > common && pa->at[i - 1].kind == SCOPE_INLINE &&
           blank_between(c, from, pa->at[i - 1].close_start);
         --i)
    {
        from = pa->at[i - 1].end;
    }
    for (; k > common && pb->at[k - 1].kind == SCOPE_INLINE &&
           blank_between(c, pb->at[k - 1].open_end, to);
         --k)
    {
        to = pb->at[k - 1].start;
    }
    litryn_vector edits = {0};
    litryn_result r = LITRYN_OK;
    bool noted = false;
    bool blank_line = false;
    if (i == common && k == common && from < to)
    {
        r = litryn_vector_init(&edits, c->allocator, sizeof(planned_edit), _Alignof(planned_edit));
    }
    for (size_t at = from; r == LITRYN_OK && i == common && k == common && at < to;)
    {
        size_t comment[2];
        if (litryn_general_comment_at(c, at, comment))
        {
            noted = true;
            at = comment[1];
            continue;
        }
        const size_t end = skip_blank(c, at, to);
        size_t first = SIZE_MAX; /* Past the run's first line ending, and past its last. */
        size_t last = at;
        unsigned char x = 0;
        unsigned char next = 0;
        for (size_t p = at; p < end && byte_at(c, p, &x); ++p)
        {
            if (x == '\n' || x == '\r')
            {
                p += x == '\r' && p + 1 < end && byte_at(c, p + 1, &next) && next == '\n';
                last = p + 1;
                first = first == SIZE_MAX ? last : first;
            }
        }
        if (end == at || first == SIZE_MAX)
        {
            noted = false;
            break; /* Text, or a comment that no line ending parts from what is beside it. */
        }
        if (first < last)
        {
            const planned_edit gone = {first, last, 0, 0};
            blank_line = true;
            r = litryn_vector_push(&edits, &gone, sizeof(gone));
        }
        at = end;
    }
    *taken = r == LITRYN_OK && noted && blank_line;
    if (*taken)
    {
        r = litryn_general_commit(c, edits.data, edits.length, a,
                                  LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                                  LITRYN_AUTHORED_EDIT_POST_TEXT, g, planned);
    }
    litryn_vector_destroy(&edits);
    return r;
}

/* The text of the command `s` in a line: what its braces hold, or code as its lines are. */
static span text_of(const general_context *c, const scope *s)
{
    span text = {s->open_end, s->close_start};
    if (s->kind == SCOPE_LITERAL)
    {
        litryn_general_payload(c, s, &text.start, &text.end);
    }
    return text;
}

/* Whether [a, b) is all the text of the inline command or `\\verb` `s`. */
static bool takes_whole(const general_context *c, const scope *s, size_t a, size_t b)
{
    const span text = text_of(c, s);
    return (s->kind == SCOPE_INLINE || s->kind == SCOPE_LITERAL) && a == text.start &&
           b == text.end && s->close_start != s->end;
}

bool litryn_general_edit_endings(const unsigned char *text, size_t length)
{
    size_t endings = 0;
    while (endings < length && (text[endings] == '\n' || text[endings] == '\r'))
    {
        ++endings;
    }
    return endings == length;
}

/* The inline command of the body `body` that ends at `at`, or, `after`, starts there. */
static bool format_beside(const general_context *c, size_t body, size_t at, bool after, scope *out)
{
    const part_walk w = litryn_general_part_beside(c, body, at, after);
    return w.id != LITRYN_SYNTAX_NONE && litryn_general_scope_of(c, w.id, &w.info, out) &&
           (after ? out->start : out->end) == at;
}

/* Whether `s` is a link, which no text beside it is of. */
static bool is_link(const general_context *c, const scope *s)
{
    char name[GENERAL_NAME];
    return litryn_general_command_name(c, s->node, name) == 4 && !memcmp(name, "link", 4);
}

/* Whether text, or an object in its line, stands before `at` in its paragraph, which stands in the
 * scopes `path`. */
static bool text_stands(const general_context *c, const scope_path *path, size_t at)
{
    const size_t text = paragraph_scopes(path, path->depth);
    for (size_t i = path->depth; i && i >= text; at = path->at[--i].start)
    {
        for (part_walk w = litryn_general_part_beside(c, path->at[i - 1].body, at, false);
             w.id != LITRYN_SYNTAX_NONE && !litryn_general_paragraph_stop(c, w.id, &w.info);
             litryn_general_part_next(c, &w))
        {
            const size_t end = w.info.start + w.info.length;
            if (w.info.kind != LITRYN_SYNTAX_TOKEN && w.info.kind != LITRYN_SYNTAX_MISSING &&
                !litryn_general_part_bare(c, w.id, &w.info, w.info.start, end < at ? end : at,
                                          false))
            {
                return true;
            }
        }
    }
    return false;
}

/* Whether the body `body` has text of its own right before `at`, or `after` it: no format's, and no
 * object. */
static bool own_text(const general_context *c, size_t body, size_t at, bool after)
{
    const part_walk w = litryn_general_part_beside(c, body, at, after);
    return w.id != LITRYN_SYNTAX_NONE &&
           (w.info.kind == LITRYN_SYNTAX_RAW_CONTENT || w.info.kind == LITRYN_SYNTAX_SOFT_NEWLINE ||
            w.info.kind == LITRYN_SYNTAX_TRIVIA || w.info.kind == LITRYN_SYNTAX_PROSE_ESCAPE ||
            w.info.kind == LITRYN_SYNTAX_SPACE);
}

/* Where the text right before `at`, which stands in the scopes `path`, ends, in the formats that
 * end there, a space before a format that begins at `at` too: SIZE_MAX where `at` starts a text or
 * a line, or stands behind a space of its own text. *code: where the text of the code that ends
 * there does, which what is typed next is not; SIZE_MAX for none. */
static size_t text_before(const general_context *c, const scope_path *path, size_t at, size_t *code)
{
    *code = SIZE_MAX;
    const size_t place = at;
    const size_t text = paragraph_scopes(path, path->depth);
    size_t i = path->depth;
    for (; i > text && at == path->at[i - 1].open_end; --i)
    {
        at = path->at[i - 1].start;
    }
    unsigned char x = 0;
    if (!i || at <= path->at[i - 1].open_end || !byte_at(c, at - 1, &x))
    {
        return SIZE_MAX;
    }
    scope s = path->at[i - 1];
    if (blank(x) && s.kind != SCOPE_LITERAL)
    {
        const size_t line = line_start(c, at);
        const bool begins =
            line <= s.open_end || (byte_at(c, line - 1, &x) && (x == '\n' || x == '\r'));
        return at == place || begins ? SIZE_MAX : at;
    }
    for (scope next; format_beside(c, s.body, at, false, &next); s = next, at = s.close_start)
    {
        *code = next.kind == SCOPE_LITERAL ? text_of(c, &next).end : SIZE_MAX;
        if (next.kind != SCOPE_INLINE || next.close_start == next.end || is_link(c, &next))
        {
            break;
        }
    }
    return at;
}

/* Where the text that goes on at `at` in the scope `in` starts, in the formats that begin there.
 * *code: it is code. */
static size_t text_ahead(const general_context *c, const scope *in, size_t at, bool *code)
{
    scope s;
    bool begins = format_beside(c, in->body, at, true, &s);
    for (; begins && s.kind == SCOPE_INLINE && !s.note;
         begins = format_beside(c, s.body, at, true, &s))
    {
        at = s.open_end;
    }
    *code = in->kind == SCOPE_LITERAL || (begins && s.kind == SCOPE_LITERAL);
    return at;
}

/* Whether two formats are one, or two pieces of code: their headers are the same bytes, but for
 * code's delimiters, and code starts on its opener's line in both or in neither. */
static bool format_same(const general_context *c, const scope *a, const scope *b)
{
    scope both[2] = {*a, *b};
    const bool code = a->kind == SCOPE_LITERAL && b->kind == SCOPE_LITERAL;
    const bool text = a->kind == SCOPE_INLINE && b->kind == SCOPE_INLINE && !a->note && !b->note &&
                      !a->literal && !b->literal;
    bool lined[2] = {false, false};
    bool same = (code || text) && a->close_start < a->end && !is_link(c, a);
    for (size_t i = 0; same && code && i < 2; ++i)
    {
        litryn_syntax_node_info body;
        lined[i] = text_of(c, &both[i]).start > both[i].open_end;
        same = node(c, both[i].body, &body) == LITRYN_OK;
        both[i].open_end = same ? body.start : both[i].open_end; /* Its delimiters may differ. */
    }
    return same && lined[0] == lined[1] && litryn_general_header_same(c, &both[0], &both[1]);
}

/* How many formats go on over the seam [*start, *end) as one, outermost first (EDITING "Joins"),
 * the last of them code where `codes` are two pieces of it. `left` and `right` are the bodies its
 * two sides stand in, each with the `lefts` and `rights` inline commands after it whose text is
 * kept there. A format that ends or starts at the seam is opened for it, *start and *end moved into
 * it, but none on the left where text is `typed`. */
static size_t formats_on(const general_context *c, const scope *left, size_t lefts,
                         const scope *right, size_t rights, bool typed, size_t *start, size_t *end,
                         scope codes[2])
{
    scope a = *left;
    scope b = *right;
    size_t on = 0;
    for (bool code = false; !code; ++on)
    {
        scope next[2];
        const bool found =
            (on < lefts || (!typed && format_beside(c, a.body, *start, false, &next[0]))) &&
            (on < rights || format_beside(c, b.body, *end, true, &next[1]));
        if (!found)
        {
            return on;
        }
        a = on < lefts ? left[on + 1] : next[0];
        b = on < rights ? right[on + 1] : next[1];
        if (!format_same(c, &a, &b))
        {
            return on;
        }
        *start = on < lefts ? *start : text_of(c, &a).end;
        *end = on < rights ? *end : text_of(c, &b).start;
        code = a.kind == SCOPE_LITERAL;
        codes[0] = a;
        codes[1] = b;
    }
    return on;
}

/* Whether a deletion of [*a, *b) that takes all the text of a command's call, `c->call` or one
 * within it, leaves more of the paragraph beside that call, and whether text of it *follows. One
 * that is all a heading, a caption or a note holds, which have no empty line for its caret, goes
 * too: the range is the call's then, in the scopes round it. */
static bool call_in_line(const general_context *c, scope_path *pa, scope_path *pb, size_t *a,
                         size_t *b, bool *follows)
{
    if (!c->call || c->call_blank || !litryn_general_emptied(c, pa, pb, *a, *b))
    {
        return false;
    }
    for (size_t i = pa->depth; i-- > 1 && pa->at[i].start >= c->call;)
    {
        const scope *const call = &pa->at[i];
        scope_path round = *pa;
        round.depth = i;
        const scope *const holder =
            call->kind == SCOPE_BLOCK
                ? litryn_general_emptied(c, &round, &round, call->start, call->end)
                : call;
        if (!holder)
        {
            *follows = litryn_general_text_follows(c, &round, call->end);
            return true;
        }
        if (holder->single || holder->caption || holder->note)
        {
            *a = call->start;
            *b = call->end;
            pa->depth = pb->depth = i;
            return false;
        }
    }
    return false;
}

/* Text typed where a paragraph holds nothing, at its marker [a, b) or at the caret of the body
 * `in` that shows nothing, a == b: that paragraph's. *taken is false elsewhere. */
static litryn_result plan_first(const general_context *c, const scope *in, size_t a, size_t b,
                                const unsigned char *text, size_t length, litryn_general_edit *g,
                                bool *planned, bool *taken)
{
    litryn_form_spot spot;
    litryn_result r = litryn_general_empty_paragraph(c, in, a, b, &spot, taken);
    if (r != LITRYN_OK || !*taken)
    {
        return r;
    }
    planned_edit e = {a, b, g->bytes.length, 0};
    r = litryn_general_append_typed(g, text, length, !c->hides || c->hides[0],
                                    !c->hides || c->hides[1], in->kind == SCOPE_ROW);
    size_t caret = g->bytes.length - e.offset;
    e.length = g->bytes.length - e.offset;
    r = r == LITRYN_OK ? litryn_general_stand_alone(c, g, in, spot, e.end, &e, &caret) : r;
    return r == LITRYN_OK
               ? litryn_general_commit(c, &e, 1, caret, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                                       LITRYN_AUTHORED_EDIT_POST_TEXT, g, planned)
               : r;
}

/* `apart`: a deletion or typing whose two ends' paragraphs cannot join (literal text taking
 * what it cannot hold, a table) leaves them apart, as Enter does, the typed text at the first's
 * end. */
static litryn_result plan_edits(const general_context *c, size_t a, size_t b,
                                const unsigned char *text, size_t length,
                                litryn_general_edit_kind kind, bool apart, litryn_general_edit *g,
                                bool *planned)
{
    *planned = false;
    const size_t a0 = a;
    const size_t b0 = b;
    /* A typed line feed is a line break (Shift+Enter), written as a line ending in code and
     * `\newline` in prose. A carriage return is no typed text. */
    for (size_t i = 0; i < length; ++i)
    {
        if (text[i] == '\r')
        {
            return LITRYN_OK;
        }
    }
    scope_path pa;
    scope_path pb;
    litryn_result r = litryn_general_path_of(c, a, &pa);
    if (r != LITRYN_OK || pa.overflow)
    {
        return r;
    }
    if (a == b)
    {
        copy_path(&pb, &pa);
    }
    else
    {
        r = litryn_general_path_of(c, b, &pb);
        if (r != LITRYN_OK || pb.overflow)
        {
            return r;
        }
    }
    size_t past = a;
    r = kind == LITRYN_GENERAL_EDIT_SPLIT && !c->selected ? litryn_general_past_marker(c, a, &past)
                                                          : r;
    const bool marker = a < b && past == b; /* An empty paragraph's caret. */
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (marker)
    {
        copy_path(&pa, &pb); /* Not in an unfinished command that ends where it starts. */
    }
    size_t common = litryn_general_scopes_common(&pa, &pb);
    if (!common)
    {
        return r;
    }
    /* In one code its own bytes change, Enter in a listing writing a line ending. */
    const scope *const within = &pa.at[common - 1];
    const bool in_code = common == pa.depth && common == pb.depth && !within->maths &&
                         (within->kind == SCOPE_VERBATIM ||
                          (within->kind == SCOPE_LITERAL && kind != LITRYN_GENERAL_EDIT_SPLIT));
    if (in_code)
    {
        const bool line = kind == LITRYN_GENERAL_EDIT_SPLIT;
        bool whole = false;
        r = litryn_general_plan_code(c, within, &a, &b, line ? (const unsigned char *)"\n" : text,
                                     line ? 1 : length, g, planned, &whole);
        if (r != LITRYN_OK || !whole)
        {
            return r;
        }
    }
    if (kind == LITRYN_GENERAL_EDIT_REPLACE && length && !apart && !c->occupied)
    {
        bool first = false;
        r = plan_first(c, &pb.at[pb.depth - 1], a, b, text, length, g, planned, &first);
        if (r != LITRYN_OK || first)
        {
            return r;
        }
    }
    /* A range leaving a `\\verbatim` starts no later than its text's end: the closer's own line
     * stays the closer's. */
    if (common < pa.depth && pa.at[pa.depth - 1].kind == SCOPE_VERBATIM)
    {
        size_t payload = 0;
        size_t payload_end = 0;
        litryn_general_payload(c, &pa.at[pa.depth - 1], &payload, &payload_end);
        a = payload_end < a && a <= pa.at[pa.depth - 1].close_start ? payload_end : a;
    }
    const bool deletes = kind == LITRYN_GENERAL_EDIT_REPLACE && !length && !apart && a < b;
    bool text_after = false;
    const bool in_line = deletes && call_in_line(c, &pa, &pb, &a, &b, &text_after);
    common = pa.depth < common ? pa.depth : common;
    /* A wrapper or `\\verb` whose whole text a deletion takes goes with it, and so does a wrapper
     * at an end of the range that holds none but its text; a `\\verb` whose whole text Enter or
     * line breaks take. */
    const bool breaks = kind == LITRYN_GENERAL_EDIT_SPLIT
                            ? a < b
                            : length && litryn_general_edit_endings(text, length);
    for (bool goes = !length || breaks; goes;)
    {
        const bool replaced = kind == LITRYN_GENERAL_EDIT_REPLACE && !length;
        const scope *const first = &pa.at[pa.depth - 1];
        const scope *const last = &pb.at[pb.depth - 1];
        const bool whole = common > 1 && pa.depth == common && pb.depth == common &&
                           (replaced || (breaks && first->kind == SCOPE_LITERAL)) &&
                           takes_whole(c, first, a, b);
        const bool left = whole || (replaced && a == first->open_end && pa.depth > common &&
                                    first->kind == SCOPE_INLINE);
        const bool right = whole || (replaced && b == last->close_start && pb.depth > common &&
                                     last->kind == SCOPE_INLINE);
        a = left ? first->start : a;
        b = right ? last->end : b;
        pa.depth -= left;
        pb.depth -= right;
        common -= whole;
        goes = left || right;
    }
    /* Enter parts a `\\verb` as it does any command in a line. */
    if (kind == LITRYN_GENERAL_EDIT_SPLIT && common > 1 && pa.at[common - 1].kind == SCOPE_LITERAL)
    {
        --common;
    }
    /* A deletion leaving its line blank takes the line where the text goes on after it, which a
     * blank line would part, and beside a comment's line; the line of a paragraph it empties is
     * the empty paragraph's, which a heading, a caption and a format have none of. */
    size_t free_ends[2] = {0, 0};
    const bool beside =
        deletes && pa.depth == 1 && pb.depth == 1 && free_alone(c, &pa.at[0], a, b, free_ends);
    const scope *const emptied = deletes && !beside && !in_line && !c->call_blank
                                     ? litryn_general_emptied(c, &pa, &pb, a, b)
                                     : NULL;
    const bool empties =
        emptied && emptied->kind != SCOPE_INLINE && !emptied->single && !emptied->caption;
    if (deletes && !empties && !(beside && free_ends[0] != pa.at[0].open_end))
    {
        const size_t range[2] = {a, b};
        litryn_general_blank_line(c, pb.at[pb.depth - 1].close_start,
                                  litryn_general_brace_written(&pa, common, a, false) ||
                                      litryn_general_brace_written(&pb, common, b, true),
                                  &a, &b);
        r = a != range[0] ? litryn_general_path_of(c, a, &pa) : r;
        r = r == LITRYN_OK && b != range[1] ? litryn_general_path_of(c, b, &pb) : r;
        if (r != LITRYN_OK || pa.overflow || pb.overflow)
        {
            return r;
        }
    }
    /* Both ends in one table, in different cells, or round all of a bare one: they are cleared. */
    size_t table = common;
    while (table > 0 && pa.at[table - 1].kind != SCOPE_TABLE)
    {
        --table;
    }
    const bool cells = table > 1 && (any_kind(&pa, common, SCOPE_ROW, SCOPE_CELL, SCOPE_TABLE) ||
                                     any_kind(&pb, common, SCOPE_ROW, SCOPE_CELL, SCOPE_TABLE));
    const bool bare_cell = !cells && table > 1 && pa.at[common - 1].kind == SCOPE_ROW &&
                           kind == LITRYN_GENERAL_EDIT_REPLACE &&
                           in_bare_cell(c, &pa.at[common - 1], a, b, length != 0);
    if (cells || (table > 1 && !bare_cell &&
                  (pa.at[common - 1].kind == SCOPE_ROW || pa.at[common - 1].kind == SCOPE_TABLE)))
    {
        return plan_clear(c, &pa, table, a, b, text, length, kind == LITRYN_GENERAL_EDIT_SPLIT, g,
                          planned);
    }
    if (common > 1 && pa.at[common - 1].kind == SCOPE_VERBATIM && !pa.at[common - 1].maths &&
        !length && kind == LITRYN_GENERAL_EDIT_REPLACE &&
        blank_between(c, pa.at[common - 1].open_end, a) &&
        blank_between(c, b, pa.at[common - 1].close_start))
    {
        /* A `\\verbatim` left with no text goes, an empty paragraph in its place. */
        const size_t offset = g->bytes.length;
        r = litryn_general_atom(g, "\\blankline");
        const planned_edit gone = {pa.at[common - 1].start, pa.at[common - 1].end, offset,
                                   g->bytes.length - offset};
        return r == LITRYN_OK
                   ? litryn_general_commit(c, &gone, 1, gone.start,
                                           LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                           LITRYN_AUTHORED_EDIT_POST_BLANKLINE, g, planned)
                   : r;
    }
    if (in_code && pa.at[common - 1].literal)
    {
        return litryn_general_plan_code(c, &pa.at[common - 1], &a, &b, text, length, g, planned,
                                        NULL);
    }
    /* Both ends in one declaration's text; maths takes no text. */
    if ((pa.at[common - 1].kind == SCOPE_ROW && !bare_cell) ||
        pa.at[common - 1].kind == SCOPE_TABLE || pa.at[common - 1].literal)
    {
        return LITRYN_OK;
    }
    if (prose_group(&pa, common) || prose_group(&pb, common))
    {
        return LITRYN_OK;
    }
    if (any_kind(&pa, common, SCOPE_TABLE, SCOPE_ROW, SCOPE_CELL) ||
        any_kind(&pb, common, SCOPE_TABLE, SCOPE_ROW, SCOPE_CELL))
    {
        return plan_across(c, &pa, &pb, common, a, b, text, length, kind, g, planned);
    }
    for (size_t i = common; i < pa.depth || i < pb.depth; ++i)
    {
        if ((i < pa.depth && pa.at[i].maths) || (i < pb.depth && pb.at[i].maths))
        {
            return LITRYN_OK;
        }
    }
    if (kind == LITRYN_GENERAL_EDIT_REPLACE && !length && !apart)
    {
        bool taken = false;
        r = plan_noted(c, &pa, &pb, common, a, b, g, planned, &taken);
        if (r != LITRYN_OK || taken)
        {
            return r;
        }
    }
    /* Each side's scopes below the common ones: blocks first, then inline wrappers. */
    size_t a_blocks = common;
    size_t b_blocks = common;
    while (a_blocks < pa.depth &&
           (pa.at[a_blocks].kind == SCOPE_BLOCK || pa.at[a_blocks].kind == SCOPE_VERBATIM))
    {
        ++a_blocks;
    }
    while (b_blocks < pb.depth &&
           (pb.at[b_blocks].kind == SCOPE_BLOCK || pb.at[b_blocks].kind == SCOPE_VERBATIM))
    {
        ++b_blocks;
    }
    for (size_t i = a_blocks; i < pa.depth; ++i)
    {
        if (pa.at[i].kind == SCOPE_BLOCK || pa.at[i].kind == SCOPE_VERBATIM)
        {
            return LITRYN_OK;
        }
    }
    for (size_t i = b_blocks; i < pb.depth; ++i)
    {
        if (pb.at[i].kind == SCOPE_BLOCK || pb.at[i].kind == SCOPE_VERBATIM)
        {
            return LITRYN_OK;
        }
    }
    /* Every scope the rewrite closes or opens again has its closer written; Enter's result is read
     * before it is made, which says why it is not. */
    const size_t closed = kind == LITRYN_GENERAL_EDIT_SPLIT ? SIZE_MAX : common;
    for (size_t i = closed; i < pa.depth; ++i)
    {
        if (pa.at[i].close_start == pa.at[i].end)
        {
            return LITRYN_OK;
        }
    }
    for (size_t i = closed; i < pb.depth; ++i)
    {
        if (pb.at[i].close_start == pb.at[i].end)
        {
            return LITRYN_OK;
        }
    }
    litryn_vector *bytes = &g->bytes;
    planned_edit edits[4];
    size_t count = 0;
    size_t caret = 0;
    litryn_authored_edit_affinity affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    litryn_authored_edit_post_kind post_kind = LITRYN_AUTHORED_EDIT_POST_TEXT;
    /* The innermost scope the typed text lands in: a literal body takes it as written, a bare
     * row's body escapes a `|`. */
    const scope_kind landing = pa.depth ? pa.at[pa.depth - 1].kind : SCOPE_BLOCK;
    const bool barred = landing == SCOPE_ROW; /* The spaces beside its `|` are none of its text. */
    const bool literal_landing = pa.depth && pa.at[pa.depth - 1].literal;
    const bool listing = length && !g->pasted && landing == SCOPE_VERBATIM && pa.depth > common &&
                         !pa.at[pa.depth - 1].maths && !memchr(text, '\r', length);
    if (literal_landing && !listing && length &&
        !litryn_general_literal_fits(c, &pa.at[pa.depth - 1], text, length))
    {
        return LITRYN_OK;
    }
    respelling left_spelling;
    respelling right_spelling;
    const respelling *left_spelled = NULL;
    const respelling *right_spelled = NULL;
    r = litryn_general_kept_spelling(c, &pa, common, 0, a, text, literal_landing ? length : 0,
                                     &left_spelling, &left_spelled);
    r = r == LITRYN_OK ? litryn_general_kept_spelling(c, &pb, common, b, SIZE_MAX, NULL, 0,
                                                      &right_spelling, &right_spelled)
                       : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* The scopes the edit's paragraphs stand in. */
    if (kind == LITRYN_GENERAL_EDIT_SPLIT || apart)
    {
        paragraph_break k = {.c = c,
                             .g = g,
                             .paths = {&pa, &pb},
                             .common = common,
                             .marker = marker,
                             .spelled = {left_spelled, right_spelled},
                             .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                             .planned = planned};
        litryn_vector pasted = {0};
        if (listing && apart)
        {
            r = litryn_vector_init(&pasted, c->allocator, 1, 1);
            r = r == LITRYN_OK ? litryn_general_listing_paste(c, &pa.at[pa.depth - 1], &a, text,
                                                              length, g->ending, NULL, &pasted,
                                                              &left_spelling, &left_spelled)
                               : r;
            text = pasted.data;
            length = pasted.length;
            k.spelled[0] = left_spelled;
        }
        r = r != LITRYN_OK ? r
            : apart        ? litryn_general_plan_apart(&k, a, b, text, length)
                           : litryn_general_plan_break(&k, a, b, a_blocks, b_blocks);
        litryn_vector_destroy(&pasted);
        if (r != LITRYN_OK || !k.count)
        {
            return r;
        }
        memcpy(edits, k.edits, sizeof(k.edits));
        count = k.count;
        caret = k.caret;
        affinity = k.affinity;
        post_kind = k.kind;
    }
    else
    {
        /* A wrapper the selection empties goes with its header: the kept start's when nothing is
         * typed into it, the kept end's when it keeps none of its text. */
        size_t start = a;
        size_t end = b;
        size_t a_inline = pa.depth;
        while (!length && a_inline > a_blocks && start == text_of(c, &pa.at[a_inline - 1]).start)
        {
            start = pa.at[--a_inline].start;
        }
        size_t b_inline = pb.depth;
        while (b_inline > b_blocks && end == text_of(c, &pb.at[b_inline - 1]).end)
        {
            end = pb.at[--b_inline].end;
        }
        const bool keeps = litryn_general_free_within(c, start, end);
        /* Formats go on from the one side to the other, unless something is kept between. */
        const bool parted = keeps || c->past_kept || c->kept[0] < c->kept[1];
        scope codes[2] = {{0}, {0}};
        const size_t whole =
            parted ? 0
                   : formats_on(c, &pa.at[a_blocks - 1], a_inline - a_blocks, &pb.at[b_blocks - 1],
                                b_inline - b_blocks, length != 0, &start, &end, codes);
        if (codes[0].kind == SCOPE_LITERAL)
        {
            respelling joined[2];
            const respelling *spelled[2];
            r = litryn_general_codes_joined(c, codes, start, end, text, length, joined, spelled);
            if (r != LITRYN_OK)
            {
                return r;
            }
            left_spelling = joined[0];
            right_spelling = joined[1];
            left_spelled = spelled[0] ? &left_spelling : NULL;
            right_spelled = spelled[1] ? &right_spelling : NULL;
        }
        const size_t a_on = whole < a_inline - a_blocks ? a_blocks + whole : a_inline;
        const size_t b_on = whole < b_inline - b_blocks ? b_blocks + whole : b_inline;
        /* The empty line of a paragraph left with formats round nothing that shows stands before
         * them. */
        const size_t a_own = paragraph_scopes(&pa, a_blocks);
        const bool outside = empties && !keeps && !length &&
                             (a_inline > a_own || b_inline > paragraph_scopes(&pb, b_blocks));
        const size_t outer = a_inline > a_own ? pa.at[a_own].start : start;
        if (outside)
        {
            const size_t offset = bytes->length;
            r = litryn_general_atom(g, "\\blankline");
            edits[count] = (planned_edit){outer, outer, offset, bytes->length - offset};
            count += outer < start;
        }
        planned_edit e = {start, end,
                          outside && outer == start ? edits[count].offset : bytes->length, 0};
        unsigned char ahead = 0;
        if (keeps && (literal_landing || (b_inline == b_blocks && byte_at(c, end, &ahead) &&
                                          (ahead == '[' || ahead == '{' || ahead == '('))))
        {
            return LITRYN_OK; /* Literal text holds no object, and one's call would take these. */
        }
        const bool more = a_inline > a_on || keeps || b_inline > b_on;
        if (r == LITRYN_OK && length)
        {
            unsigned char before = 0;
            unsigned char after = 0;
            const bool left = c->hides ? c->hides[0]
                                       : start && byte_at(c, start - 1, &before) &&
                                             (before == ' ' || before == '\t');
            const bool right =
                c->hides ? c->hides[1]
                         : !more && byte_at(c, end, &after) && (after == ' ' || after == '\t');
            if (literal_landing)
            {
                r = append(bytes, text,
                           length); /* As written. A listing may need new delimiters. */
            }
            else
            {
                r = litryn_general_append_typed(g, text, length, left, right, barred);
                caret = e.start + (bytes->length - e.offset);
            }
        }
        g->goes_on = !length && litryn_general_text_follows(c, &pb, e.end);
        const bool stands = length || !g->goes_on || text_stands(c, &pa, start);
        size_t coded = SIZE_MAX;
        size_t text_end = length || !stands ? SIZE_MAX : text_before(c, &pa, start, &coded);
        bool code = coded != SIZE_MAX;
        size_t text_next = end;
        if (code)
        {
            /* Between two pieces of code it stands in the first. */
            bool piece;
            text_next = text_ahead(c, &pb.at[b_inline - 1], end, &piece);
            text_end = piece ? coded : text_end;
            code = !piece;
        }
        /* What is typed next has the formats of what the deletion took: the caret stands before the
         * text that goes on in them where none of theirs stands before it. */
        const bool onward = !length && g->goes_on &&
                            (code || (a_on == a_inline && b_on == b_inline &&
                                      own_text(c, pb.at[b_inline - 1].body, end, true) &&
                                      !own_text(c, pa.at[a_inline - 1].body, start, false)));
        if (!length || literal_landing)
        {
            caret = e.start + (bytes->length - e.offset);
            if (bytes->length == e.offset)
            {
                /* Straight after a comment's line the text goes on past the commands ending there.
                 */
                size_t on = e.end;
                size_t comment[2];
                const size_t before = litryn_general_blank_start(c, start);
                for (size_t i = pb.depth;
                     before < start && litryn_general_comment_at(c, before - 1, comment) &&
                     i > b_blocks && pb.at[i - 1].kind == SCOPE_INLINE &&
                     blank_between(c, on, pb.at[i - 1].close_start);
                     --i)
                {
                    on = pb.at[i - 1].end;
                }
                /* It stays behind the text it stands at, before the space there. */
                caret = !g->goes_on                       ? litryn_general_text_end(c, caret)
                        : text_end != SIZE_MAX && !onward ? text_end
                        : code                            ? caret + (text_next - e.end)
                        : text_end != SIZE_MAX && on == e.end
                            ? caret
                            : caret + (litryn_general_text_start(c, on) - e.end);
            }
        }
        unsigned char left_of = 0; /* The blanks a line begins with are none of its text. */
        const size_t margin = line_start(c, start);
        const bool begins =
            margin && byte_at(c, margin - 1, &left_of) && (left_of == '\n' || left_of == '\r');
        const bool kept_start =
            length || text_end != SIZE_MAX ||
            (stands && margin && !begins && left_of != '{' && !(barred && left_of == '|'));
        affinity = kept_start && !onward ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                         : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        if (r == LITRYN_OK && a_inline > a_on && literal_landing &&
            litryn_general_ending_taken(c, &pa.at[pa.depth - 1], text, length, true))
        {
            r = append(bytes, "\n", 1);
        }
        for (size_t i = a_inline; r == LITRYN_OK && i > a_on; --i)
        {
            r = litryn_general_close_scope(c, &pa.at[i - 1], i == pa.depth ? left_spelled : NULL, a,
                                           false, bytes);
        }
        const size_t before_kept = bytes->length;
        r = r == LITRYN_OK ? litryn_general_kept_free(c, start, end, bytes) : r;
        r = r == LITRYN_OK ? append_source(c, bytes, c->kept[0], c->kept[1]) : r;
        if (c->past_kept || (!stands && bytes->length > before_kept))
        {
            /* With no text before it the caret stands at the text behind what stays. */
            caret = e.start + (bytes->length - e.offset);
            affinity = c->past_kept ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                    : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        }
        for (size_t i = b_on; r == LITRYN_OK && i < b_inline; ++i)
        {
            r = litryn_general_open_scope(c, &pb.at[i], i + 1 == pb.depth ? right_spelled : NULL,
                                          true, bytes);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
        e.length = bytes->length - e.offset;
        const bool vacant = empties && !e.length && !keeps && !outside;
        /* The kept start's blocks close after the kept end's paragraph; the kept end's blocks
         * open again before what they keep, or go when they keep nothing. A comment the selection
         * held stays in the block it stands in where that stays, or goes below the paragraph. */
        size_t comment[2];
        bool comments = litryn_general_comment_in(c, pa.at[common - 1].body, start, end, comment);
        const bool one_block = a_blocks == common && b_blocks == common;
        for (; one_block && comments && common > 1 && pa.at[common - 1].kind == SCOPE_INLINE;
             --common)
        {
            a_blocks = b_blocks = common - 1; /* Theirs is the paragraph, no part of its text. */
        }
        if (one_block && !comments)
        {
            /* All of a paragraph's text among others leaves its empty paragraph (EDITING
             * "Clearing"); a body's only text leaves its braces empty, as it does a block's, and
             * so does that of a command in a line. */
            const scope *holder = &pa.at[common - 1];
            const bool bare = !length && !e.length;
            const size_t noted = bare && (holder->single || holder->caption || in_line)
                                     ? litryn_general_noted_line(
                                           c, holder, start, end) /* It takes no `\\blankline`. */
                                     : SIZE_MAX;
            const bool only = bare && (common == 1 || holder->line || in_line) &&
                              blank_between(c, holder->open_end, start) &&
                              blank_between(c, end, holder->close_start);
            if (noted != SIZE_MAX || only)
            {
                /* The line its caret stands on is a story's or a block's (LANGUAGE "Empty
                 * blocks"). */
                e.start = only ? holder->open_end : e.start;
                e.end = only ? holder->close_start : e.end;
                caret = only ? e.start : noted - (noted > start ? end - start : 0);
                affinity = in_line && !text_after ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                                  : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
                post_kind = LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
            }
            else if (beside && !e.length)
            {
                /* Beside objects standing free only they stay, with nothing between. */
                const bool first = blank_between(c, holder->open_end, start);
                e.start = free_ends[0] == holder->open_end ? start : free_ends[0];
                e.end = first ? skip_blank(c, end, holder->close_start) : end;
                caret = e.start + (free_ends[1] > e.end ? free_ends[1] - e.end : 0);
                affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
            }
            else if (vacant)
            {
                caret = start;
                r = litryn_general_atom(g, "\\blankline");
                if (r != LITRYN_OK)
                {
                    return r;
                }
                e.length = bytes->length - e.offset;
                affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
                post_kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
            }
            edits[count++] = e;
        }
        else
        {
            const scope *inner = b_blocks > common ? &pb.at[b_blocks - 1] : &pb.at[common - 1];
            size_t joined = 0;
            if (inner->literal)
            {
                size_t unused_start = 0;
                litryn_general_payload(c, inner, &unused_start,
                                       &joined); /* Its literal text is one paragraph. */
            }
            else if (one_block)
            {
                /* Below the line the text goes on, which is the next one where none stands before
                 * it. */
                joined = litryn_general_line_below(
                    c, &pb, common,
                    kept_start ? end : skip_blank(c, end, pb.at[pb.depth - 1].close_start));
            }
            else
            {
                joined = litryn_general_paragraph_edge(c, inner->body, b, true);
                joined = pa.at[a_blocks - 1].single || pa.at[a_blocks - 1].caption
                             ? litryn_general_before_figure(c, inner->body, b, joined)
                             : joined;
            }
            if (r != LITRYN_OK)
            {
                return r;
            }
            size_t lined = joined;
            unsigned char trail = 0;
            for (; !inner->literal && lined > end && byte_at(c, lined - 1, &trail) && blank(trail);
                 --lined)
            {
                joined = trail == '\n' || trail == '\r' ? lined - 1 : joined;
            }
            if (joined < end)
            {
                joined = end;
            }
            /* The joined paragraph is left with no text. */
            const scope *const holder = &pa.at[a_blocks - 1];
            const bool textual = !inner->literal && !holder->literal;
            const bool bare = !length && !e.length && !keeps && textual &&
                              blank_between(c, e.end, joined) &&
                              blank_between(c, holder->open_end, e.start);
            /* Two items of a list, or two headings, become one, which goes on with what the second
             * one keeps. */
            const scope *const pair[2] = {&pa.at[common], &pb.at[common]};
            const bool one =
                a_blocks > common && b_blocks > common &&
                ((pair[0]->item && pair[1]->item) || (pair[0]->single && pair[1]->single));
            /* The deepest of the kept end's blocks keeping something after the paragraph. One that
             * would keep comments alone goes, and they stand below the joined paragraph; in the one
             * of two they stay, unless it is left empty or others stand below it. */
            size_t keeping = common;
            size_t from = joined;
            for (size_t i = b_blocks; i > common; --i)
            {
                const scope *s = &pb.at[i - 1];
                span notes = {0, 0};
                if (s->literal || (one && i == common + 1 && !comments && !bare)
                        ? !blank_between(c, from, s->close_start)
                        : !litryn_general_notes_alone(c, from, s->close_start, &notes))
                {
                    keeping = i;
                    break;
                }
                comments = comments || notes.start < notes.end;
                from = s->end;
            }
            size_t to = keeping < b_blocks ? pb.at[keeping].end : joined;
            /* Behind the last of the blocks that go, on its line: gone with it from a block that
             * opens again. */
            span behind = {to, to};
            if (keeping < b_blocks && litryn_general_comment_behind(c, to, comment))
            {
                behind.end = comment[1];
            }
            if (keeping > common)
            {
                to = skip_blank(c, behind.end, pb.at[keeping - 1].close_start);
            }
            const size_t kept = common + (one && keeping > common ? 1 : 0);
            for (; kept > common && keeping == kept && to > joined && byte_at(c, to - 1, &trail) &&
                   (trail == ' ' || trail == '\t');
                 --to)
            {
            }
            /* A block that holds nothing but the paragraph left without text keeps its braces
             * empty. */
            const bool empty_body =
                bare && (!comments || a_blocks > kept) && (a_blocks == 1 || holder->line) &&
                (a_blocks > kept ||
                 (keeping == common && blank_between(c, to, holder->close_start)));
            const bool empty_line = vacant && textual && !empty_body;
            if (empty_body)
            {
                e.start = holder->open_end;
                joined = a_blocks > common ? joined : e.end;
                to = a_blocks > common ? to : holder->close_start;
            }
            if (empty_body || empty_line)
            {
                caret = e.start;
                affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
                post_kind = empty_body ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                                       : LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
            }
            else if (!length && !e.length && !comments && textual &&
                     (holder->single || holder->caption) && blank_between(c, e.end, joined))
            {
                /* It takes no `\\blankline`: the caret is on the line below its comments. */
                const size_t noted =
                    litryn_general_noted_line(c, holder, e.start, holder->close_start);
                caret = noted != SIZE_MAX ? noted : caret;
                affinity = noted != SIZE_MAX ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : affinity;
                post_kind =
                    noted != SIZE_MAX ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START : post_kind;
            }
            /* The text the join moves, [e.end, joined), written for the body it comes into: a
             * `\\verbatim`'s as text, text as a `\\verbatim`'s when it is text alone. */
            const scope *into = a_blocks > common ? &pa.at[a_blocks - 1] : NULL;
            const bool into_literal = into && into->literal;
            const size_t moved = e.end < joined ? e.end : joined;
            litryn_vector converted = {0};
            r = litryn_vector_init(&converted, c->allocator, 1, 1);
            bool fits = true;
            if (r == LITRYN_OK && into_literal)
            {
                fits = inner->literal || b_inline == b_blocks;
                if (fits && inner->literal)
                {
                    r = listing ? litryn_general_listing_text(c, inner, moved, joined, &converted)
                                : append_source(c, &converted, moved, joined);
                }
                else if (fits)
                {
                    r = litryn_general_text_to_literal(c, inner->body, moved, joined, &converted,
                                                       &fits);
                }
                fits = fits && (listing || litryn_general_literal_fits(c, into, converted.data,
                                                                       converted.length));
            }
            else if (r == LITRYN_OK && inner->literal)
            {
                unsigned char x = 0;
                const unsigned char *own = (const unsigned char *)bytes->data + e.offset;
                const bool left = e.length ? own[e.length - 1] == ' '
                                           : e.start && byte_at(c, e.start - 1, &x) && x == ' ';
                size_t line = e.start;
                while (!e.length && line && byte_at(c, line - 1, &x) && (x == ' ' || x == '\t'))
                {
                    --line;
                }
                const bool line_start =
                    !e.length && (!line || (byte_at(c, line - 1, &x) && (x == '\n' || x == '\r')));
                r = litryn_general_listing_to_text(c, inner, moved, joined, left, line_start,
                                                   &converted);
            }
            fits = fits && !(into_literal && keeps);
            /* A `\\verbatim` left with no text goes, unless it takes what the range leaves. */
            const scope *const first = &pa.at[pa.depth - 1];
            const bool goes =
                !length && first->kind == SCOPE_VERBATIM && blank_between(c, first->open_end, a);
            if (r != LITRYN_OK || !fits || (goes && blank_between(c, moved, joined)))
            {
                litryn_vector_destroy(&converted);
                if (r != LITRYN_OK || keeps)
                {
                    return r; /* Apart, they would leave the object in neither. */
                }
                /* Literal text cannot take it: the two paragraphs stay apart. */
                bytes->length = 0;
                g->atoms.length = 0;
                g->comment_start = g->comment_end = 0;
                return plan_edits(c, goes ? first->start : a0, b0, text, length, kind, !goes, g,
                                  planned);
            }
            if (listing)
            {
                /* Now the tail is known, the complete payload decides the delimiters. */
                bytes->length = e.offset;
                r = litryn_general_listing_paste(c, &pa.at[pa.depth - 1], &e.start, text, length,
                                                 g->ending, &converted, bytes, &left_spelling,
                                                 &left_spelled);
                caret = e.start + (bytes->length - e.offset);
            }
            r = r == LITRYN_OK && empty_line ? litryn_general_atom(g, "\\blankline") : r;
            e.length = bytes->length - e.offset;
            const size_t at_offset = bytes->length;
            const bool nothing = !e.length && blank_between(c, moved, joined);
            g->begins =
                begins && nothing && e.start == start && joined == e.end ? at_offset + 1 : 0;
            /* The comments of a block that goes follow its words into the one that takes them,
             * below its own, or below that where it is left with none. */
            const scope *const below = &pa.at[kept - 1];
            const bool takes = a_blocks > kept && !bare && litryn_general_takes_notes(c, holder);
            const span parts[2] = {
                {keeping < b_blocks ? pb.at[keeping].start : end, end},
                {joined, keeping < b_blocks ? pb.at[keeping].close_start : joined}};
            span indent = litryn_general_level_indent(c, &pa, a_blocks, a);
            size_t gone = start; /* Past what of the comments that go is written. */
            if (r == LITRYN_OK && takes)
            {
                gone = holder->close_start < end ? holder->close_start : end;
                r = litryn_general_write_notes(c, g, holder, start, gone, &indent, NOTES_BELOW);
            }
            for (size_t i = 0; r == LITRYN_OK && takes && i < 2; ++i)
            {
                r = litryn_general_write_notes(c, g, holder, parts[i].start, parts[i].end, &indent,
                                               NOTES_BELOW);
            }
            /* A list of the same header right after the joined paragraph goes on with this one's
             * items. */
            scope next = {0};
            const bool list =
                keeping == common && a_blocks > common && !comments &&
                litryn_general_is_list(c, &pa.at[common]) &&
                litryn_general_list_beside(c, pa.at[common - 1].body, to, true, &next) &&
                litryn_general_header_same(c, &pa.at[common], &next);
            r = r == LITRYN_OK
                    ? litryn_general_close_blocks(c, g, &pa, a_blocks, kept + list, a, nothing,
                                                  bare, &gone, end, left_spelled)
                    : r;
            if (list)
            {
                size_t item = to = next.open_end;
                r = r == LITRYN_OK && !litryn_general_lines_past(c, next.close_start, true, &item)
                        ? append(bytes, g->ending, strlen(g->ending))
                        : r;
            }
            /* What follows the joined paragraph where it is stays as it is written. */
            const bool follows = kept > common && !comments && a_blocks == kept && b_blocks == kept;
            indent = litryn_general_level_indent(c, &pa, kept, a);
            r = r == LITRYN_OK
                    ? litryn_general_write_notes(c, g, below, gone,
                                                 kept < b_blocks ? pb.at[kept].start : end, &indent,
                                                 gone != start ? NOTES_BEHIND : NOTES_BELOW)
                    : r;
            for (size_t i = 0; r == LITRYN_OK && !takes && i < 2; ++i)
            {
                r = litryn_general_write_notes(c, g, below, parts[i].start, parts[i].end, &indent,
                                               NOTES_BELOW);
            }
            if (keeping > common || (bytes->length > at_offset && litryn_general_ends_noted(g)))
            {
                r = r == LITRYN_OK ? litryn_general_write_notes(c, g, below, behind.start,
                                                                behind.end, &indent, NOTES_BELOW)
                                   : r;
                to = keeping > common ? to : to < behind.end ? behind.end : to;
            }
            bool ended = true; /* The line of a comment written last. */
            unsigned char after = 0;
            if (r == LITRYN_OK && bytes->length > at_offset && litryn_general_ends_noted(g) &&
                keeping == common)
            {
                /* Blanks its line ends with would stand behind the comment. */
                for (lined = to; byte_at(c, lined, &after) && (after == ' ' || after == '\t');
                     ++lined)
                {
                }
                ended = !byte_at(c, lined, &after) || after == '\n' || after == '\r';
                to = ended ? lined : to;
            }
            const size_t written = bytes->length;
            if (r == LITRYN_OK && keeping == common && a_blocks == common && b_blocks > common &&
                !empty_body)
            {
                /* The text behind the last of the blocks that go stays a paragraph of its own. */
                const paragraph_break k = {.c = c, .g = g};
                r = litryn_general_line_after(&k, below, !empty_line,
                                              litryn_general_level_indent(c, &pa, common, a), &to);
            }
            r = r == LITRYN_OK && !ended && bytes->length == written
                    ? append(bytes, g->ending, strlen(g->ending))
                    : r;
            for (int k = 0; r == LITRYN_OK && keeping > common && !follows && k < 2; ++k)
            {
                r = append(bytes, g->ending, strlen(g->ending));
            }
            for (size_t i = kept; r == LITRYN_OK && i < keeping; ++i)
            {
                const scope *const s = &pb.at[i];
                bool held = false;
                r = litryn_general_open_noted(c, g, s, i + 1 < b_blocks ? pb.at[i + 1].start : end,
                                              litryn_general_level_indent(c, &pb, i + 1, b), &held);
                r = r == LITRYN_OK && !held ? litryn_general_open_scope(c, s, NULL, true, bytes)
                                            : r;
                if (r == LITRYN_OK && !held && i + 1 == keeping &&
                    litryn_general_opener_line(c, s) == s->open_end &&
                    litryn_general_comment_at(c, to, comment))
                {
                    r = append(bytes, g->ending,
                               strlen(g->ending)); /* The comment it begins with has a line. */
                    to = line_start(c, to);
                }
            }
            planned_edit closing = {joined, follows ? joined : to, at_offset,
                                    bytes->length - at_offset};
            const bool convert = into_literal || inner->literal;
            if (convert && ((!listing && left_spelled) || right_spelled))
            {
                litryn_vector_destroy(&converted);
                return r; /* A respelled inline literal would move to another body. */
            }
            if (r == LITRYN_OK && convert)
            {
                /* One edit from the kept start to the closing, the moved text converted in it. */
                const size_t shift = converted.length;
                r = litryn_vector_append(&converted, (const unsigned char *)bytes->data + at_offset,
                                         bytes->length - at_offset);
                bytes->length = at_offset;
                r = r == LITRYN_OK ? append(bytes, converted.data, converted.length) : r;
                /* The atoms written before move with their bytes; a listing's text written as text
                 * holds new ones. */
                litryn_general_move_atoms(g, at_offset, SIZE_MAX, shift);
                r = r == LITRYN_OK && !into_literal
                        ? litryn_general_written(g, at_offset, at_offset + shift)
                        : r;
                g->comment_start += shift;
                g->comment_end += shift;
                e = (planned_edit){e.start, to, e.offset, bytes->length - e.offset};
                closing = (planned_edit){to, to, bytes->length, 0};
            }
            litryn_vector_destroy(&converted);
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (closing.start == e.end)
            {
                e.end = closing.end;
                e.length += closing.length;
                edits[count++] = e;
            }
            else
            {
                edits[count++] = e;
                edits[count++] = closing;
            }
        }
        if (outside)
        {
            caret = outer;
            affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
            post_kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
        }
    }
    /* A respelled literal's other delimiter, before what the edit writes or after it. */
    if (left_spelled)
    {
        const size_t offset = bytes->length;
        r = litryn_general_literal_delimiter(bytes, '[', left_spelled->level);
        const char *const line = left_spelled->add_open;
        r = r == LITRYN_OK && line ? append(bytes, line, strlen(line)) : r;
        memmove(edits + 1, edits, count * sizeof(*edits));
        edits[0] = (planned_edit){left_spelled->open, left_spelled->open_end, offset,
                                  bytes->length - offset};
        caret = caret + edits[0].length - (left_spelled->open_end - left_spelled->open);
        ++count;
    }
    if (r == LITRYN_OK && right_spelled)
    {
        const size_t offset = bytes->length;
        const size_t after = left_spelled ? 2 : 1;
        r = litryn_general_literal_delimiter(bytes, ']', right_spelled->level);
        memmove(edits + after + 1, edits + after, (count - after) * sizeof(*edits));
        edits[after] = (planned_edit){right_spelled->close, right_spelled->close_end, offset,
                                      bytes->length - offset};
        ++count;
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    return litryn_general_commit(c, edits, count, caret, affinity, post_kind, g, planned);
}

litryn_result litryn_general_edit_plan(litryn_allocator allocator, const litryn_source *source,
                                       litryn_u64 revision, const litryn_syntax_tree *syntax,
                                       size_t start, size_t end, const void *text, size_t length,
                                       litryn_general_edit_kind kind,
                                       const litryn_general_edit_shown *shown,
                                       litryn_authored_edit_line_ending ending,
                                       litryn_general_edit **out)
{
    if (!out || !source || !syntax || (!text && length) || start > end ||
        (start == end && kind != LITRYN_GENERAL_EDIT_SPLIT && !length) ||
        end > litryn_source_length(source) || ending > LITRYN_AUTHORED_EDIT_LINE_CR ||
        (kind == LITRYN_GENERAL_EDIT_SPLIT && length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_general_edit *g = NULL;
    litryn_result r = litryn_general_create(allocator, source, revision, ending, &g);
    const general_context c = {.allocator = allocator,
                               .source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source),
                               .free = shown ? shown->free : NULL,
                               .hides = shown ? shown->hides : NULL,
                               .kept = {shown ? shown->kept[0] : 0, shown ? shown->kept[1] : 0},
                               .past_kept = shown && shown->past_kept,
                               .selected = shown && shown->selected,
                               .from_before = shown && shown->from_before,
                               .call = shown ? shown->call : 0,
                               .call_blank = shown && shown->call_blank,
                               .occupied = shown && shown->occupied};
    bool planned = false;
    if (r == LITRYN_OK)
    {
        r = plan_edits(&c, start, end, text, length, kind, false, g, &planned);
    }
    if (r == LITRYN_OK && planned && kind == LITRYN_GENERAL_EDIT_REPLACE && !length)
    {
        r = litryn_general_shown_caret(&c, start, g);
    }
    if (r != LITRYN_OK || !planned)
    {
        litryn_general_edit_destroy(g);
        return r;
    }
    *out = g;
    return LITRYN_OK;
}

litryn_result litryn_general_edit_stand_alone(litryn_allocator allocator,
                                              const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t start,
                                              size_t end, litryn_source_edit edit, size_t caret,
                                              litryn_authored_edit_line_ending ending,
                                              litryn_general_edit **out)
{
    if (!out || !source || !syntax || !edit.insert || start > end ||
        end > litryn_source_length(source) || caret > edit.insert_length ||
        edit.start > litryn_source_length(source) ||
        edit.delete_length > litryn_source_length(source) - edit.start ||
        ending > LITRYN_AUTHORED_EDIT_LINE_CR)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    general_context c;
    scope_path path;
    litryn_general_edit *g = NULL;
    litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
    c.allocator = allocator;
    r = r == LITRYN_OK ? litryn_general_path_of(&c, end, &path) : r;
    bool planned = r == LITRYN_OK && !path.overflow && path.depth;
    litryn_form_spot spot = {.at = start};
    const scope *const in = planned ? &path.at[path.depth - 1] : NULL;
    r = planned && start == end
            ? litryn_general_empty_paragraph(&c, in, start, end, &spot, &planned)
            : r;
    r = r == LITRYN_OK && planned ? litryn_general_create(allocator, source, revision, ending, &g)
                                  : r;
    planned_edit e = {edit.start, edit.start + edit.delete_length, 0, edit.insert_length};
    r = r == LITRYN_OK && planned ? append(&g->bytes, edit.insert, edit.insert_length) : r;
    r = r == LITRYN_OK && planned ? litryn_general_stand_alone(&c, g, in, spot, end, &e, &caret)
                                  : r;
    r = r == LITRYN_OK && planned
            ? litryn_general_commit(&c, &e, 1, caret, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                    LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START, g, &planned)
            : r;
    if (r != LITRYN_OK || !planned)
    {
        litryn_general_edit_destroy(g);
        return r;
    }
    *out = g;
    return LITRYN_OK;
}

/* Where the paragraph round [a, b) in the body of pa->at[level - 1] starts and ends when nothing
 * of it is left before a (*before) or after b (*after): past the scopes that empty with it. */
static void empty_sides(const general_context *c, const scope_path *pa, const scope_path *pb,
                        size_t level, size_t a, size_t b, size_t *from, size_t *to, bool *before,
                        bool *after)
{
    const scope *holder = &pa->at[level - 1];
    size_t unused = 0;
    *from = a;
    *to = b;
    *before = *after = true;
    for (size_t i = pa->depth; *before && i > level; --i)
    {
        *before = blank_between(c, pa->at[i - 1].open_end, *from);
        *from = pa->at[i - 1].start;
    }
    for (size_t i = pb->depth; *after && i > level; --i)
    {
        *after = blank_between(c, *to, pb->at[i - 1].close_start);
        *to = pb->at[i - 1].end;
    }
    *before = *before && litryn_general_paragraph_left(c, holder->open_end, *from, &unused);
    *after = *after && litryn_general_paragraph_right(c, holder->close_start, *to, &unused);
}

/* Whether a place takes text of one paragraph alone: a heading, which `parted` splits in two, a
 * caption or a table's cell. */
static bool one_paragraph(const scope_path *path, size_t common, bool parted)
{
    for (size_t i = 0; i < path->depth; ++i)
    {
        const scope *s = &path->at[i];
        if ((s->single && !parted && i < common) || s->caption || s->kind == SCOPE_TABLE ||
            s->kind == SCOPE_ROW || s->kind == SCOPE_CELL)
        {
            return true;
        }
    }
    return false;
}

/* The place a paste goes to: the scopes round its ends, how many hold both, the one whose body its
 * paragraphs go into, whether its ends stand in two items of that list (`parted`), and whether what
 * goes in are items of the list the place is in. */
typedef struct paste_place
{
    scope_path pa, pb;
    size_t common, level;
    bool one, items, own, between, parted;
} paste_place;

/* `breaks`: a `\\break` goes there, which parts a heading or a title as Enter does. */
static litryn_result place_of(const general_context *c, size_t a, size_t b, bool items, bool breaks,
                              paste_place *out, bool *found)
{
    *found = false;
    litryn_result r = litryn_general_path_of(c, a, &out->pa);
    r = r == LITRYN_OK ? litryn_general_path_of(c, b, &out->pb) : r;
    if (r != LITRYN_OK || out->pa.overflow || out->pb.overflow)
    {
        return r;
    }
    out->common = litryn_general_scopes_common(&out->pa, &out->pb);
    if (!out->common)
    {
        return r;
    }
    for (size_t k = 0; k < 2; ++k)
    {
        const scope_path *path = k ? &out->pb : &out->pa;
        for (size_t i = 0; i < path->depth; ++i)
        {
            /* Literal text and maths take no other source. */
            if (path->at[i].literal || path->at[i].close_start == path->at[i].end)
            {
                return r;
            }
        }
    }
    out->level = out->common;
    for (const scope *s = &out->pa.at[out->level - 1];
         out->level > 1 && (s->kind == SCOPE_INLINE || (breaks && (s->single || s->title))); --s)
    {
        --out->level;
    }
    out->one = one_paragraph(&out->pa, out->common, breaks) ||
               one_paragraph(&out->pb, out->common, breaks);
    const bool item = out->level > 1 && out->pa.at[out->level - 1].item;
    out->parted = out->level < out->pa.depth && out->level < out->pb.depth &&
                  out->pa.at[out->level].item && out->pb.at[out->level].item;
    out->items = items && !out->one && (item || out->parted);
    out->own = out->items || item || out->pa.at[out->level - 1].flow;
    out->level -= out->items && item;
    *found = true;
    return r;
}

/* The line endings missing between a paste between blocks and what stands beside it in [from, to),
 * after it or before it: a blank line parts them. */
static litryn_result apart(const general_context *c, size_t from, size_t to, bool after,
                           litryn_general_edit *g)
{
    size_t lines = 0;
    unsigned char x = 0;
    while (from < to && byte_at(c, after ? from : to - 1, &x) && blank(x))
    {
        /* A CRLF is one line ending. */
        unsigned char beside = 0;
        const bool pair = to - from > 1 && byte_at(c, after ? from + 1 : to - 2, &beside) &&
                          (after ? x == '\r' && beside == '\n' : x == '\n' && beside == '\r');
        lines += x == '\n' || x == '\r';
        from += after ? 1U + pair : 0;
        to -= after ? 0 : 1U + pair;
    }
    litryn_result r = LITRYN_OK;
    for (; r == LITRYN_OK && from < to && lines < 2; ++lines)
    {
        r = append(&g->bytes, g->ending, strlen(g->ending));
    }
    return r;
}

static void keep_shed(litryn_general_edit *g, size_t which, const litryn_fragment_part *joined)
{
    g->shed[which][0] = joined ? joined->start : 0;
    g->shed[which][1] = joined ? joined->text_start : 0;
}

bool litryn_general_edit_in_code(const litryn_general_edit *g)
{
    return g && g->code;
}

bool litryn_general_edit_sheds(const litryn_general_edit *g, size_t at)
{
    return g && ((at >= g->shed[0][0] && at < g->shed[0][1]) ||
                 (at >= g->shed[1][0] && at < g->shed[1][1]));
}

/* Whether a heading, a quote or a `\\block` opens as the bytes [from, to) of a fragment do. */
static bool opens_as(const general_context *c, const scope *s, const unsigned char *bytes,
                     size_t from, size_t to)
{
    bool same = s->flow && s->open_end - s->start == to - from;
    for (size_t at = s->start; same && at < s->open_end; ++at)
    {
        unsigned char x = 0;
        same = byte_at(c, at, &x) && x == bytes[from + (at - s->start)];
    }
    return same;
}

/* Where a list, a quote or a `\\block` at the edge of a paste goes on in the one the place stands
 * in: 1 + the scope of `path` from `level` on that is of its kind, a list or opened the same, whose
 * item or paragraph at the place takes the text of the part `edge`, outside a block that opens as
 * that part's own does; 0 for none. */
static size_t continued(const general_context *c, const scope_path *path, size_t level,
                        const unsigned char *bytes, const litryn_fragment_part *part,
                        const litryn_fragment_part *edge)
{
    if (part->text || !part->inner_count || !edge->text)
    {
        return 0;
    }
    size_t own = path->depth;
    while (own > level &&
           !(edge->header && opens_as(c, &path->at[own - 1], bytes, edge->start, edge->text_start)))
    {
        --own;
    }
    for (size_t i = own > level ? own - 1 : path->depth; i > level; --i)
    {
        if (part->list ? i < path->depth && path->at[i].item
                       : opens_as(c, &path->at[i - 1], bytes, part->start, part->open_end))
        {
            return i;
        }
    }
    return 0;
}

/* The wrappers in force at the end of `path`, innermost first, as litryn_fragment_text reads them:
 * their openings' bytes in `bytes`, `around` over those. One that sets a value hides what is round
 * it. */
static litryn_result in_force(const general_context *c, const scope_path *path, size_t level,
                              litryn_vector *bytes, litryn_vector *around)
{
    static const char *const simple[] = {"\\strong{", "\\emph{", "\\strike{", "\\underline{"};
    litryn_result r = litryn_vector_init(bytes, c->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_init(around, c->allocator, sizeof(litryn_fragment_opening),
                                            _Alignof(litryn_fragment_opening))
                       : r;
    bool sets = false;
    for (size_t i = path->depth; r == LITRYN_OK && !sets && i > level; --i)
    {
        const scope *s = &path->at[i - 1];
        if (s->kind != SCOPE_INLINE || s->note || s->caption)
        {
            break;
        }
        const size_t at = bytes->length;
        r = append_source(c, bytes, s->start, s->open_end);
        const litryn_fragment_opening opening = {NULL, bytes->length - at};
        r = r == LITRYN_OK ? litryn_vector_append(around, &opening, 1) : r;
        sets = true;
        for (size_t k = 0; r == LITRYN_OK && k < sizeof(simple) / sizeof(*simple); ++k)
        {
            sets = sets && (strlen(simple[k]) != opening.length ||
                            memcmp((const char *)bytes->data + at, simple[k], opening.length) != 0);
        }
    }
    litryn_fragment_opening *opening = around->data;
    for (size_t i = 0, at = 0; r == LITRYN_OK && i < around->length; at += opening[i++].length)
    {
        opening[i].bytes = (const unsigned char *)bytes->data + at;
    }
    return r;
}

/* A part's text as it goes in at the end of `path`, appended to `out`: without the wrappers in
 * force there. */
static litryn_result text_there(const general_context *c, const scope_path *path, size_t level,
                                const litryn_fragment *f, const litryn_fragment_part *part,
                                litryn_vector *out, size_t *after)
{
    litryn_vector bytes = {0};
    litryn_vector around = {0};
    litryn_result r = in_force(c, path, level, &bytes, &around);
    r = r == LITRYN_OK ? litryn_fragment_text(f, part, around.data, around.length, out, after) : r;
    litryn_vector_destroy(&around);
    litryn_vector_destroy(&bytes);
    return r;
}

/* `lines` line endings and, with any, the spaces `indent` the line then begun starts with. */
static litryn_result append_breaks(const general_context *c, litryn_general_edit *g, int lines,
                                   span indent)
{
    litryn_result r = LITRYN_OK;
    for (int i = 0; r == LITRYN_OK && i < lines; ++i)
    {
        r = append(&g->bytes, g->ending, strlen(g->ending));
    }
    return r == LITRYN_OK && lines ? append_source(c, &g->bytes, indent.start, indent.end) : r;
}

/* A half of a paragraph that nothing joins: how many of the scopes of `path` below `level` keep any
 * of it, *at past the spaces that end it at the place and past the inline scopes that keep none. */
static size_t scopes_kept(const general_context *c, const scope_path *path, size_t level,
                          bool after, size_t *at)
{
    size_t depth = path->depth;
    for (;; --depth)
    {
        const scope *const s = &path->at[depth - 1];
        *at = after ? skip_blank(c, *at, s->close_start) : litryn_general_blank_start(c, *at);
        if (depth <= level || s->kind != SCOPE_INLINE ||
            (after ? *at < s->close_start : *at > s->open_end))
        {
            return depth;
        }
        *at = after ? s->end : s->start;
    }
}

/* A fragment's paragraphs and blocks in place of [a, b): the paragraph there ends after the
 * first's text and goes on after the last's, each half keeping its own kind; a first or last part
 * that is no paragraph, or a paragraph of its own kind where the half beside it is empty, stands
 * whole, but one of the kind the place stands in goes on there (EDITING "Copied source"). */
static litryn_result plan_parts(const general_context *c, const paste_place *place, size_t a,
                                size_t b, const litryn_fragment *f,
                                const litryn_fragment_part *parts, size_t count,
                                litryn_general_edit *g, bool *planned)
{
    const size_t level = place->level;
    const scope_path *pa = &place->pa;
    const scope_path *pb = &place->pb;
    litryn_vector *bytes = &g->bytes;
    size_t length = 0;
    const unsigned char *source = litryn_fragment_bytes(f, &length);
    bool lead = false;
    bool tail = false;
    litryn_fragment_spaces(f, &lead, &tail);
    size_t from = 0;
    size_t to = 0;
    bool before = false;
    bool after = false;
    empty_sides(c, pa, pb, level, a, b, &from, &to, &before, &after);
    before = before || place->between;
    after = after || place->between;
    const litryn_fragment_part *last = &parts[count - 1];
    /* The parts whose text joins the halves: the first and the last, or those within them. */
    const litryn_fragment_part *inner = litryn_fragment_inner(f);
    const litryn_fragment_part *head = parts->inner_count ? inner + parts->inner : parts;
    const litryn_fragment_part *foot =
        last->inner_count ? inner + last->inner + last->inner_count - 1 : last;
    const size_t into = place->between ? 0 : continued(c, pa, level, source, parts, head);
    const size_t out_of = place->between || (into && count == 1 && foot == head)
                              ? 0
                              : continued(c, pb, level, source, last, foot);
    head = into ? head : parts;
    foot = out_of ? foot : last;
    const bool joins_first = into || (parts->text && (place->own || !(before && parts->header)));
    const bool joins_last =
        out_of || (count > 1 && last->text && (place->own || !(after && last->header)));
    keep_shed(g, 0, joins_first ? head : NULL);
    keep_shed(g, 1, joins_last ? foot : NULL);
    const bool in_items = place->items || place->parted;
    const bool keeps_left = !before || into || (in_items && joins_first);
    const bool keeps_right = !after || out_of || (in_items && joins_last);
    const int lines = in_items ? 1 : 2;
    const span indent = litryn_general_level_indent(c, pa, level, a);
    const size_t closed =
        keeps_left && !joins_first ? scopes_kept(c, pa, level, false, &a) : pa->depth;
    const size_t opened =
        keeps_right && !joins_last ? scopes_kept(c, pb, level, true, &b) : pb->depth;
    /* A break moves nothing where its text starts the page: an empty paragraph goes before it. */
    const bool parted = !keeps_left && !joins_first && parts->breaks &&
                        litryn_general_break_beside(c, pa->at[level - 1].body, from);
    planned_edit e = {keeps_left ? a : from, keeps_right ? b : to, bytes->length, 0};
    litryn_authored_edit_affinity affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    litryn_authored_edit_post_kind post_kind = LITRYN_AUTHORED_EDIT_POST_TEXT;
    size_t caret = 0;
    litryn_result r =
        place->between ? apart(c, pa->at[level - 1].open_end, a, false, g) : LITRYN_OK;
    if (joins_first && head->text_end > head->text_start)
    {
        r = lead && keeps_left ? litryn_general_append_pasted(g, (const unsigned char *)" ", 1,
                                                              false, false, false)
                               : r;
        litryn_vector text = {0};
        size_t behind = 0;
        r = r == LITRYN_OK ? litryn_vector_init(&text, c->allocator, 1, 1) : r;
        r = r == LITRYN_OK
                ? text_there(c, pa, keeps_left ? level : pa->depth, f, head, &text, &behind)
                : r;
        r = r == LITRYN_OK
                ? litryn_general_append_pasted(g, text.data, text.length, false, false, false)
                : r;
        litryn_vector_destroy(&text);
        caret = bytes->length + (head->end - head->text_end);
    }
    else if (joins_first && !keeps_left)
    {
        r = litryn_general_atom(g, "\\blankline"); /* A break pasted at its paragraph's start. */
    }
    r = r == LITRYN_OK && parted ? litryn_general_atom(g, "\\blankline") : r;
    /* The rest of a first part going on where the place stands, before that scope closes. */
    const litryn_fragment_part *rest = head + parts->inner_count - (out_of && count == 1);
    for (size_t i = closed; r == LITRYN_OK && keeps_left && i > level; --i)
    {
        if (i == into && head + 1 < rest)
        {
            r = append_breaks(c, g, parts->list ? 1 : 2, litryn_general_level_indent(c, pa, i, a));
            r = r == LITRYN_OK
                    ? litryn_general_append_lines(bytes, source + head[1].start,
                                                  rest[-1].end - head[1].start, g->ending)
                    : r;
            caret = bytes->length;
        }
        r = r == LITRYN_OK ? litryn_general_close_scope(c, &pa->at[i - 1], NULL, a, false, bytes)
                           : r;
    }
    span noted = indent;
    r = r == LITRYN_OK ? litryn_general_write_notes(c, g, &pa->at[level - 1], e.start, e.end,
                                                    &noted, NOTES_BELOW)
                       : r;
    const size_t first = joins_first;
    const size_t end = count > first ? count - joins_last : first;
    bool begun = joins_first || keeps_left || parted;
    if (r == LITRYN_OK && first < end)
    {
        r = append_breaks(c, g, begun ? lines : 0, indent);
        r = r == LITRYN_OK
                ? litryn_general_append_lines(bytes, source + parts[first].start,
                                              parts[end - 1].end - parts[first].start, g->ending)
                : r;
        begun = true;
        caret = bytes->length;
    }
    const bool stands = !joins_last && !keeps_right; /* The last part ends the paste. */
    if (stands && last->caret && !into)
    {
        litryn_vector after_text = {0};
        r = r == LITRYN_OK ? litryn_vector_init(&after_text, c->allocator, 1, 1) : r;
        r = r == LITRYN_OK ? litryn_general_append_lines(&after_text, source + last->caret,
                                                         last->end - last->caret, g->ending)
                           : r;
        caret -= after_text.length;
        litryn_vector_destroy(&after_text);
    }
    else
    {
        r = r == LITRYN_OK ? append_breaks(c, g, begun ? lines : 0, indent) : r;
        for (size_t i = level; r == LITRYN_OK && keeps_right && i <= opened; ++i)
        {
            if (i == out_of)
            {
                /* What comes before it in a last part going on where the place stands, but what
                 * the first half has taken of it. */
                const litryn_fragment_part *own = inner + last->inner;
                const bool more = own < foot && !(into && count == 1);
                r = more ? litryn_general_append_lines(bytes, source + own->start,
                                                       foot[-1].end - own->start, g->ending)
                         : r;
                r = r == LITRYN_OK && more ? append_breaks(c, g, last->list ? 1 : 2,
                                                           litryn_general_level_indent(c, pb, i, b))
                                           : r;
            }
            const scope *const s = &pb->at[i];
            r = r != LITRYN_OK || i == opened    ? r
                : i < place->common && s->single ? litryn_general_reopen_heading(c, s, true, bytes)
                                                 : litryn_general_reopen_scope(c, s, b, bytes);
        }
        caret = bytes->length;
        const bool text = joins_last && foot->text_end > foot->text_start;
        if (r == LITRYN_OK && text)
        {
            litryn_vector shown = {0};
            size_t behind = 0;
            r = litryn_vector_init(&shown, c->allocator, 1, 1);
            r = r == LITRYN_OK
                    ? text_there(c, pb, keeps_right ? level : pb->depth, f, foot, &shown, &behind)
                    : r;
            r = r == LITRYN_OK
                    ? litryn_general_append_pasted(g, shown.data, shown.length, false, false, false)
                    : r;
            litryn_vector_destroy(&shown);
            r = r == LITRYN_OK && tail && keeps_right
                    ? litryn_general_append_pasted(g, (const unsigned char *)" ", 1, false, false,
                                                   false)
                    : r;
            caret = bytes->length - (tail && keeps_right ? 0 : behind);
        }
        else if (r == LITRYN_OK)
        {
            affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
            if (!keeps_right)
            {
                r = litryn_general_atom(g, "\\blankline");
                post_kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
            }
        }
    }
    r = r == LITRYN_OK && place->between ? apart(c, b, pa->at[level - 1].close_start, true, g) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    e.length = bytes->length - e.offset;
    caret -= e.offset;
    litryn_form_spot spot;
    bool alone = !keeps_left && !keeps_right && !place->between;
    const scope *const in = &pa->at[level - 1];
    r = alone ? litryn_general_empty_paragraph(c, in, e.start, e.end, &spot, &alone) : r;
    caret += alone ? 0 : e.start;
    r = r == LITRYN_OK && alone ? litryn_general_stand_alone(c, g, in, spot, e.end, &e, &caret) : r;
    return r == LITRYN_OK ? litryn_general_commit(c, &e, 1, caret, affinity, post_kind, g, planned)
                          : r;
}

/* A delimiter may stand between the parts of a paragraph and in ordinary text.
 * It would split a call, comment or escape if put inside one. The body of a
 * call in which we may write is itself the starting point of this walk. */
static bool code_edge(const general_context *c, size_t body, size_t at)
{
    while (at < c->length)
    {
        const size_t child = child_reaching(c, body, at + 1);
        litryn_syntax_node_info part;
        if (child == LITRYN_SYNTAX_NONE)
        {
            break;
        }
        if (node(c, child, &part) != LITRYN_OK)
        {
            return false;
        }
        if (part.start >= at)
        {
            break;
        }
        if (part.kind != LITRYN_SYNTAX_PARAGRAPH &&
            part.kind != LITRYN_SYNTAX_STANDALONE_CONSTRUCT && part.kind != LITRYN_SYNTAX_TRIVIA)
        {
            return part.kind == LITRYN_SYNTAX_RAW_CONTENT || part.kind == LITRYN_SYNTAX_BLANK_LINE;
        }
        body = child;
    }
    return true;
}

litryn_result litryn_general_edit_enclose_code(const litryn_source *source, litryn_u64 revision,
                                               const litryn_syntax_tree *syntax, size_t start,
                                               size_t end, bool *out)
{
    if (!source || !syntax || !out || start > end || end > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    paste_place place;
    bool found;
    const litryn_result r = place_of(&c, start, end, false, false, &place, &found);
    *out =
        r == LITRYN_OK && found && place.pa.depth == place.common && place.pb.depth == place.common;
    if (*out)
    {
        const size_t body = place.pa.at[place.common - 1].body;
        *out = code_edge(&c, body, start) && code_edge(&c, body, end);
    }
    return r;
}

litryn_result litryn_general_edit_in_literal(litryn_allocator allocator,
                                             const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t start,
                                             size_t end, bool *literal)
{
    if (!source || !syntax || !literal || start > end || end > litryn_source_length(source) ||
        litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const general_context c = {.allocator = allocator,
                               .source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path a;
    scope_path b;
    litryn_result r = litryn_general_path_of(&c, start, &a);
    r = r == LITRYN_OK ? litryn_general_path_of(&c, end, &b) : r;
    *literal = r == LITRYN_OK && a.depth && a.depth == b.depth && a.at[a.depth - 1].literal &&
               a.at[a.depth - 1].node == b.at[b.depth - 1].node;
    return r;
}

/* Whether the byte at `at` is one of a literal group's, its delimiters' included. */
static bool in_literal_group(const general_context *c, size_t at)
{
    if (at >= c->length)
    {
        return false;
    }
    const size_t owner =
        litryn_syntax_parent_entry(c->syntax, litryn_blocks_find(&c->syntax->records, 0, at));
    return owner != LITRYN_SYNTAX_NONE &&
           litryn_syntax_record_at(c->syntax, owner)->as.node.kind == LITRYN_SYNTAX_LITERAL;
}

litryn_result litryn_general_edit_prose_group(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t at,
                                              litryn_prose_group *out, bool *found)
{
    if (!source || !syntax || !out || !found || at > litryn_source_length(source) ||
        litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path path;
    litryn_syntax_node_info body;
    char name[GENERAL_NAME];
    *found = false;
    if (!in_literal_group(&c, at))
    {
        return LITRYN_OK;
    }
    litryn_result r = litryn_general_path_of(&c, at, &path);
    const scope *const s = r == LITRYN_OK && path.depth ? &path.at[path.depth - 1] : NULL;
    *found = s && s->literal && s->kind != SCOPE_LITERAL && s->kind != SCOPE_VERBATIM &&
             s->close_start < s->end;
    if (!*found)
    {
        return r;
    }
    r = node(&c, s->body, &body);
    *out = (litryn_prose_group){.start = body.start, .end = s->end};
    litryn_general_payload(&c, s, &out->text, &out->text_end);
    /* What a document's own command makes of its body may stand in a line. */
    const size_t length = litryn_general_command_name(&c, s->node, name);
    out->lines =
        s->kind != SCOPE_INLINE && litryn_command_reserved((const unsigned char *)name, length);
    return r;
}

litryn_result litryn_general_edit_groups_open(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax,
                                              const size_t *places, size_t count,
                                              litryn_vector *edits)
{
    size_t opened = 0; /* Where the last of them ends. */
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_prose_group group;
        bool found;
        r = litryn_general_edit_prose_group(source, revision, syntax, places[i], &group, &found);
        if (r == LITRYN_OK && found && group.end > opened)
        {
            opened = group.end;
            r = litryn_prose_group_open(source, revision, &group, edits);
        }
    }
    return r;
}

litryn_result litryn_general_edit_headers(litryn_allocator allocator, const litryn_source *source,
                                          litryn_u64 revision, const litryn_syntax_tree *syntax,
                                          size_t start, size_t end, bool text, litryn_vector *out,
                                          size_t *closers, bool *margin)
{
    if (!source || !syntax || !out || !closers || !margin || start > end ||
        end > litryn_source_length(source) || litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const general_context c = {.allocator = allocator,
                               .source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    paste_place place;
    bool found = false;
    *closers = 0;
    *margin = false;
    litryn_result r = place_of(&c, start, end, false, false, &place, &found);
    if (r != LITRYN_OK || !found)
    {
        return r;
    }
    *margin = place.pa.margin;
    /* Between two items of a list it is as in the text the list stands in. */
    size_t inside = (text ? place.common : place.level) - place.parted;
    while (!text && inside > 1 && place.pa.at[inside - 1].single)
    {
        --inside;
    }
    for (size_t i = 1; r == LITRYN_OK && i < inside; ++i)
    {
        const scope *s = &place.pa.at[i];
        r = append_source(&c, out, s->start, s->open_end);
        ++*closers;
    }
    return r;
}

litryn_result litryn_general_edit_paste_plan(litryn_allocator allocator,
                                             const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t start,
                                             size_t end, const litryn_fragment *f,
                                             litryn_general_paste_place at,
                                             litryn_authored_edit_line_ending ending, bool *lines,
                                             litryn_general_edit **out)
{
    if (!out || !lines || !source || !syntax || !f || start > end ||
        end > litryn_source_length(source) || ending > LITRYN_AUTHORED_EDIT_LINE_CR)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    *lines = false;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    size_t count = 0;
    size_t item_count = 0;
    const litryn_fragment_part *parts = litryn_fragment_parts(f, &count);
    const litryn_fragment_part *items = NULL;
    if (count == 1 && parts->list)
    {
        items = litryn_fragment_inner(f) + parts->inner;
        item_count = parts->inner_count;
    }
    const general_context c = {.allocator = allocator,
                               .source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    paste_place place;
    bool found = false;
    litryn_result r =
        place_of(&c, start, end, item_count != 0, at == LITRYN_GENERAL_PASTE_BREAK, &place, &found);
    if (r != LITRYN_OK || !found || !count)
    {
        return r;
    }
    parts = place.items ? items : parts;
    count = place.items ? item_count : count;
    const bool one = at == LITRYN_GENERAL_PASTE_ONE_PARAGRAPH || place.one;
    place.between = at == LITRYN_GENERAL_PASTE_BETWEEN;
    size_t from = 0;
    size_t to = 0;
    bool before = false;
    bool after = false;
    empty_sides(&c, &place.pa, &place.pb, place.level, start, end, &from, &to, &before, &after);
    const litryn_fragment_part *const last = &parts[count - 1];
    if (place.parted && !place.items &&
        (count > 2 || !parts->text || !last->text || (before && parts->header) ||
         (after && last->header)))
    {
        /* What stands between two items parts their list. */
        --place.level;
        place.parted = false;
        empty_sides(&c, &place.pa, &place.pb, place.level, start, end, &from, &to, &before, &after);
    }
    /* One paragraph's text goes in as typed text does, unless it is of a kind of its own and the
     * paragraph there is empty and of none. */
    const bool text = !place.between && count == 1 && parts->text &&
                      (one || place.own || !(parts->header && before && after));
    size_t comment[2];
    if (text && ((start && litryn_general_comment_at(&c, start - 1, comment)) ||
                 (end && litryn_general_comment_at(&c, end - 1, comment))))
    {
        return LITRYN_OK;
    }
    if (one && !(text && parts->in_line))
    {
        /* Ending in a cell also excludes blocks when a range crosses the
         * table. Only one actual receiver can take the copy as lines. */
        *lines =
            start == end || litryn_general_same_paragraph(&c, &place.pa, &place.pb, start, end);
        return LITRYN_OK;
    }
    litryn_general_edit *g = NULL;
    r = litryn_general_create(allocator, source, revision, ending, &g);
    bool planned = false;
    if (r == LITRYN_OK)
    {
        g->pasted = true;
    }
    if (r == LITRYN_OK && text)
    {
        keep_shed(g, 0, parts);
        bool lead = false;
        bool tail = false;
        size_t behind = 0;
        litryn_fragment_spaces(f, &lead, &tail);
        litryn_vector typed = {0};
        r = litryn_vector_init(&typed, allocator, 1, 1);
        r = r == LITRYN_OK && lead ? append(&typed, " ", 1) : r;
        r = r == LITRYN_OK ? text_there(&c, &place.pa, place.level, f, parts, &typed, &behind) : r;
        r = r == LITRYN_OK && tail ? append(&typed, " ", 1) : r;
        r = r == LITRYN_OK ? plan_edits(&c, start, end, typed.data, typed.length,
                                        LITRYN_GENERAL_EDIT_REPLACE, false, g, &planned)
                           : r;
        litryn_vector_destroy(&typed);
        /* The caret after the last character, inside the wrappers that end with it. */
        g->post.start -= planned && !tail ? behind : 0;
    }
    else if (r == LITRYN_OK)
    {
        r = plan_parts(&c, &place, start, end, f, parts, count, g, &planned);
    }
    if (r != LITRYN_OK || !planned)
    {
        litryn_general_edit_destroy(g);
        return r;
    }
    *out = g;
    return LITRYN_OK;
}
