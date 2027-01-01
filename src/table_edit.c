#include "table_edit.h"
#include "authored_edit.h"
#include "document_config.h"
#include "edit_general_internal.h"
#include "source_edits.h"
#include "source_form.h"
#include "table_read.h"
#include <stdio.h>

#define TRY(call) \
    do \
    { \
        const litryn_result tried = (call); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

static const char empty_cell[] = "\\cell{}";
static const char row_opens[] = "\\row{";
static const char plain_bar[] = " | ";
static const char *const row_counts[] = {"header-rows", "footer-rows"};
/* The `rotation` of a cell turned so many quarters to the left. */
static const char *const turns[] = {"0deg", "90deg", "180deg", "270deg"};

/* What becomes of a cell. */
typedef struct cell_fate
{
    size_t rows, columns; /* As many as it covers then. */
    bool gone;
    const char *turn; /* The `rotation` it is written with then, "" for none; NULL: as it is. */
} cell_fate;

/* New cells in a row that stays, before its cell `before` or after its last: `count` empty ones,
 * or the one cell `moved` of a row that goes, SIZE_MAX for none. */
typedef struct new_cells
{
    size_t row, before, count, moved;
} new_cells;

/* Rows and columns, the last ones included. */
typedef struct table_area
{
    size_t top, bottom, left, right;
} table_area;

typedef struct planner
{
    general_context c;
    litryn_source_id id;
    const litryn_authored_result *authored;
    litryn_table_form form;
    const char *eol;
    bool compact;
    const litryn_table_form_cell *ends[2]; /* The cells the selection's ends stand in. */
    table_area area;                       /* The rectangle of the grid they make. */

    /* What is to become of it. */
    litryn_vector fates;     /* cell_fate, one a cell. */
    litryn_vector gone;      /* bool, one a row: it goes. */
    litryn_vector added;     /* new_cells, by row and place. */
    size_t rows_new, row_at; /* So many new rows before the row `row_at`, or after the last, */
    size_t row_beside;       /* written beside this one. */
    size_t columns_new, column_at; /* New columns likewise, */
    size_t columns_gone;           /* or so many that go, from the rectangle's first. */
    size_t joined;                 /* The cell that takes the texts of those that go, SIZE_MAX for
                                    * none. */
    size_t counts[2], then[2];     /* How many header and footer rows it writes, SIZE_MAX for what
                                    * is no number, and how many it is to have. */

    litryn_table_keeps keeps;
    bool turns_whole; /* It is to stand whole where it does not, or the other way about. */

    litryn_vector text;    /* What one of them writes. */
    litryn_vector options; /* The bytes of an edit of a call's options. */
    litryn_vector spans;   /* span: what leaves a list with the items that go. */
    bool marked;           /* The caret goes to a place in what the edit at `mark_at` writes: */
    size_t mark_at, mark;
    size_t place, place_end; /* else to these in the source as it is, */
    bool past;               /* after what is put in before them; */
    bool kept;               /* and the second is one of the selection's ends then too. */
    litryn_table_change *out;
} planner;

static const litryn_table_form_cell *cell_of(const planner *p, size_t k)
{
    return (const litryn_table_form_cell *)p->form.cells.data + k;
}

static const litryn_table_form_row *row_of(const planner *p, size_t r)
{
    return (const litryn_table_form_row *)p->form.rows.data + r;
}

static cell_fate *fate_of(const planner *p, size_t k)
{
    return (cell_fate *)p->fates.data + k;
}

static bool *gone_of(const planner *p, size_t r)
{
    return (bool *)p->gone.data + r;
}

static litryn_result text_put(litryn_vector *out, const char *text)
{
    return litryn_vector_append(out, text, strlen(text));
}

/* [start, end) of the source, appended to `out`. */
static litryn_result source_put(const planner *p, size_t start, size_t end, litryn_vector *out)
{
    const size_t at = out->length;
    TRY(litryn_vector_reserve(out, at + (end - start)));
    TRY(litryn_source_copy(p->c.source, p->c.revision, start, end - start,
                           (unsigned char *)out->data + at));
    out->length = at + (end - start);
    return LITRYN_OK;
}

static litryn_result put(planner *p, size_t start, size_t end, const void *text, size_t length)
{
    return litryn_source_change_put(&p->out->made, start, end, text, length);
}

/* `text` written at `at`, the caret to go to its byte `mark`, or not there for one past its end. */
static litryn_result put_marked(planner *p, size_t at, const litryn_vector *text, size_t mark)
{
    TRY(put(p, at, at, text->data, text->length));
    if (mark <= text->length)
    {
        const litryn_vector *const edits = &p->out->made.edits;
        const litryn_source_edit *const last =
            (const litryn_source_edit *)edits->data + edits->length - 1;
        p->marked = true;
        p->mark_at = last->start;
        p->mark = last->insert_length - text->length + mark;
    }
    return LITRYN_OK;
}

/* Lines and lists. */

static bool line_ending(unsigned char b)
{
    return b == '\n' || b == '\r';
}

static bool byte_is_ending(const planner *p, size_t at)
{
    unsigned char b = 0;
    return byte_at(&p->c, at, &b) && line_ending(b);
}

/* Where the line ending that ends at `at` starts. */
static size_t ending_start(const planner *p, size_t at)
{
    unsigned char b[2] = {0, 0};
    const bool pair = at > 1 && byte_at(&p->c, at - 2, b) && byte_at(&p->c, at - 1, b + 1) &&
                      b[0] == '\r' && b[1] == '\n';
    return at - (pair ? 2 : 1);
}

/* Whether nothing but spaces stands before `at` on its line: *line is where it starts. */
static bool starts_line(const planner *p, size_t at, size_t *line)
{
    *line = line_start(&p->c, at);
    return !*line || byte_is_ending(p, *line - 1);
}

/* `out` goes, to p->spans: with its lines where nothing else stands on them; else with the blanks
 * after `before` or up to `after`, the ends of what it stands right beside; else, between comments,
 * with the spaces there. */
static litryn_result run_out(planner *p, span out, size_t before, size_t after)
{
    size_t line;
    const bool first = starts_line(p, out.start, &line);
    const size_t past = spaces_end(&p->c, out.end, SIZE_MAX);
    const bool last = byte_is_ending(p, past);
    if (first && last && line)
    {
        out = (span){ending_start(p, line), past};
    }
    else if (before <= out.start && blank_between(&p->c, before, out.start))
    {
        out.start = before;
    }
    else if (after >= out.end && blank_between(&p->c, out.end, after))
    {
        out.end = after;
    }
    else
    {
        out = (span){first ? out.start : line, first || last ? past : out.end};
    }
    return litryn_vector_append(&p->spans, &out, 1);
}

/* The `,` or `|` that parts two items of a list or two cells of a row, among the blanks and the
 * comments between them. */
static size_t bar_at(const planner *p, size_t from, size_t to)
{
    size_t comment[2];
    unsigned char b = 0;
    while (from < to && byte_at(&p->c, from, &b) &&
           (blank(b) || litryn_general_comment_at(&p->c, from, comment)))
    {
        from = blank(b) ? from + 1 : comment[1];
    }
    return from;
}

/* What goes with the items `a` to `b` of a list, to p->spans: as many of what parts them, the
 * ones before them, or those after, where there is none before, a comment stands between it and
 * the first, or `after`. Comments stay, on lines of their own. */
static litryn_result items_out(planner *p, const span *items, size_t count, size_t a, size_t b,
                               bool after)
{
    const size_t before = a ? bar_at(p, items[a - 1].end, items[a].start) + 1 : 0;
    const bool next =
        !a || (b + 1 < count && (after || !blank_between(&p->c, before, items[a].start)));
    span run = {0, 0};
    litryn_vector_clear(&p->spans);
    for (size_t k = 2 * a; k < 2 * b + 2; ++k)
    {
        /* Each item and what parts it, in their order, with the blanks alone between two. */
        const size_t i = k / 2;
        span one = items[i];
        if ((k % 2 == 1) == next)
        {
            one.start = bar_at(p, items[next ? i : i - 1].end, items[next ? i + 1 : i].start);
            one.end = one.start + 1;
        }
        const bool apart = run.end && !blank_between(&p->c, run.end, one.start);
        TRY(apart ? run_out(p, run, next ? SIZE_MAX : items[a - 1].end, 0) : LITRYN_OK);
        run = run.end && !apart ? (span){run.start, one.end} : one;
    }
    return run_out(p, run, next ? SIZE_MAX : items[a - 1].end, next ? items[b + 1].start : 0);
}

/* What a new item is parted with where it stands beside the one that starts at `next`, whose
 * neighbour ends at `end`: as those two are, on one line or on two, `plain` where a comment, a
 * blank line or anything but `bar` stands between them. */
static litryn_result joint_put(planner *p, size_t end, size_t next, char bar, const char *plain,
                               litryn_vector *out)
{
    size_t line = SIZE_MAX; /* Where the line ending starts, */
    size_t at_bar = SIZE_MAX;
    size_t endings = 0; /* how many there are, */
    bool other = false;
    unsigned char b = 0;
    for (size_t at = end; at < next && byte_at(&p->c, at, &b); ++at)
    {
        if (line_ending(b))
        {
            line = line == SIZE_MAX ? at : line;
            endings += b == '\n' || !byte_is_ending(p, at + 1);
        }
        else if (b == (unsigned char)bar && at_bar == SIZE_MAX)
        {
            at_bar = at;
        }
        else
        {
            other = other || !blank(b);
        }
    }
    if (other || at_bar == SIZE_MAX || endings > 1)
    {
        return text_put(out, plain);
    }
    /* Each side as written, but one space for those that set the items in columns. */
    for (unsigned side = 0; side < 2; ++side)
    {
        const size_t from = side ? at_bar + 1 : end;
        const size_t to = side ? next : at_bar;
        const bool broken = line != SIZE_MAX && line >= from && line < to;
        TRY(side ? litryn_vector_append(out, &bar, 1) : LITRYN_OK);
        TRY(broken ? source_put(p, line, to, out) : from < to ? text_put(out, " ") : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* The options of a table. */

/* The authored child of `node` that holds [start, end): they stand as the source has them. */
static litryn_result child_round(const litryn_authored_result *authored,
                                 litryn_authored_handle node, size_t count, size_t start,
                                 size_t end, litryn_authored_handle *out)
{
    size_t low = 0;
    size_t high = count;
    litryn_authored_origin whole;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        TRY(litryn_authored_result_child(authored, node, mid, out));
        TRY(litryn_edit_node_whole(authored, *out, &whole));
        if (whole.start <= start)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    *out = litryn_authored_handle_null();
    if (low)
    {
        litryn_authored_handle child;
        TRY(litryn_authored_result_child(authored, node, low - 1, &child));
        TRY(litryn_edit_node_whole(authored, child, &whole));
        *out = !whole.source_entry && whole.start + whole.length >= end ? child : *out;
    }
    return LITRYN_OK;
}

/* The authored call written at [start, end), found through whatever holds it: null for none. */
static litryn_result call_at(const litryn_authored_result *authored, size_t start, size_t end,
                             litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    litryn_authored_handle at = litryn_authored_result_root(authored);
    while (litryn_authored_handle_is_valid(at))
    {
        litryn_authored_node_info info;
        litryn_authored_origin whole = {0};
        TRY(litryn_authored_result_node(authored, at, &info));
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
            litryn_edit_node_whole(authored, at, &whole) == LITRYN_OK && whole.start == start &&
            whole.length == end - start)
        {
            *out = at;
            return LITRYN_OK;
        }
        litryn_authored_handle next = litryn_authored_handle_null();
        for (size_t i = 0; i < info.entry_count && !litryn_authored_handle_is_valid(next); ++i)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(authored, at, i, &entry));
            if (litryn_edit_node_whole(authored, entry.target, &whole) == LITRYN_OK &&
                !whole.source_entry && whole.start <= start && whole.start + whole.length >= end)
            {
                next = entry.target;
            }
        }
        TRY(litryn_authored_handle_is_valid(next)
                ? LITRYN_OK
                : child_round(authored, at, info.child_count, start, end, &next));
        at = next;
    }
    return LITRYN_OK;
}

/* The options of the call written at [start, end) changed: one edit, its text in p->options. */
static litryn_result options_edit(planner *p, size_t start, size_t end,
                                  const litryn_option_change *changes, size_t count,
                                  litryn_source_edit *out)
{
    litryn_authored_handle call;
    TRY(call_at(p->authored, start, end, &call));
    if (!litryn_authored_handle_is_valid(call))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_options_plan(p->c.allocator, p->c.source, p->id, p->c.revision, p->authored, call,
                               NULL, changes, count, &p->options, out, p->compact);
}

/* Whether a column option's value at [start, end) is a name, whose list others may take too, and
 * not a word that says the alignment itself. */
static litryn_result list_named(planner *p, const char *option, size_t start, size_t end, bool *out)
{
    unsigned char word[24];
    litryn_composition_spec spec = litryn_composition_defaults();
    *out = true;
    if (strcmp(option, "column-align") || end - start > sizeof(word))
    {
        return LITRYN_OK;
    }
    TRY(litryn_source_copy(p->c.source, p->c.revision, start, end - start, word));
    *out = litryn_composition_apply(&spec, "align", word, end - start, NULL) !=
           LITRYN_DOCUMENT_CONFIG_RESOLVED;
    return LITRYN_OK;
}

/* The items of the list `id`. */
static litryn_result items_read(planner *p, size_t id, litryn_vector *items)
{
    litryn_syntax_node_info info;
    for (size_t child = first_child(&p->c, id); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(&p->c, child))
    {
        TRY(node(&p->c, child, &info));
        if (info.length && info.kind != LITRYN_SYNTAX_TOKEN && info.kind != LITRYN_SYNTAX_TRIVIA &&
            info.kind != LITRYN_SYNTAX_COMMENT)
        {
            const span item = {info.start, info.start + info.length};
            TRY(litryn_vector_append(items, &item, 1));
        }
    }
    return LITRYN_OK;
}

/* The items of the new columns, each that of the column of the rectangle it goes beside, put
 * before the item of the column after them, or after the last. */
static litryn_result items_added(planner *p, const span *items, size_t count, litryn_vector *out)
{
    const char *const plain = litryn_form_comma(p->compact);
    const bool before = p->column_at < count;
    const size_t next = !before ? count - 1 : p->column_at ? p->column_at : 1;
    const size_t first = p->columns_new > 1            ? p->area.left
                         : p->column_at > p->area.left ? p->area.right
                                                       : p->area.left;
    for (size_t i = 0; i < p->columns_new; ++i)
    {
        for (unsigned part = 0; part < 2; ++part)
        {
            if ((part == 0) == before)
            {
                TRY(source_put(p, items[first + i].start, items[first + i].end, out));
            }
            else
            {
                TRY(count > 1
                        ? joint_put(p, items[next - 1].end, items[next].start, ',', plain, out)
                        : text_put(out, plain));
            }
        }
    }
    return LITRYN_OK;
}

/* The options that list an item for each column. */
static const char *const column_options[] = {"column-widths", "column-align"};

enum
{
    COLUMN_OPTIONS = sizeof(column_options) / sizeof(*column_options)
};

/* Such an option with the columns that come or go, spelled in `text`; its value stays where it is
 * one item alone, which every column takes. */
static litryn_result columns_change(planner *p, const char *option, litryn_vector *items,
                                    litryn_vector *text, litryn_option_change *change,
                                    bool *changes)
{
    const size_t id = litryn_general_option_value(&p->c, p->form.node, option);
    litryn_syntax_node_info info;
    if (id == LITRYN_SYNTAX_NONE || (!p->columns_new && !p->columns_gone))
    {
        return LITRYN_OK;
    }
    TRY(node(&p->c, id, &info));
    const span value = {info.start, info.start + info.length};
    if (info.kind != LITRYN_SYNTAX_SEQUENCE)
    {
        bool named = false;
        TRY(info.kind == LITRYN_SYNTAX_SYMBOL
                ? list_named(p, option, value.start, value.end, &named)
                : LITRYN_OK);
        p->out->refusal = named ? LITRYN_TABLE_COLUMNS : p->out->refusal;
        return LITRYN_OK;
    }
    litryn_vector_clear(items);
    TRY(items_read(p, id, items));
    const span *const each = items->data;
    if (!items->length || items->length != p->form.columns)
    {
        return LITRYN_OK; /* Not one a column: a problem of its own, and no column's to follow. */
    }
    if (p->columns_gone)
    {
        TRY(items_out(p, each, items->length, p->area.left, p->area.right, false));
        const span *const out = p->spans.data;
        size_t at = value.start;
        for (size_t i = 0; i < p->spans.length; ++i)
        {
            TRY(out[i].start > at ? source_put(p, at, out[i].start, text) : LITRYN_OK);
            at = out[i].end > at ? out[i].end : at;
        }
        TRY(source_put(p, at, value.end, text));
    }
    else
    {
        const size_t at =
            p->column_at < items->length ? each[p->column_at].start : each[items->length - 1].end;
        TRY(source_put(p, value.start, at, text));
        TRY(items_added(p, each, items->length, text));
        TRY(source_put(p, at, value.end, text));
    }
    *change = (litryn_option_change){
        .name = option, .spelling = text->data, .length = text->length, .exact = true};
    *changes = true;
    return LITRYN_OK;
}

/* The one edit of the table's own options. */
static litryn_result write_options(planner *p)
{
    char spelled[2][24];
    litryn_option_change changes[3 + COLUMN_OPTIONS];
    litryn_vector items;
    litryn_vector texts[COLUMN_OPTIONS];
    size_t count = 0;
    for (unsigned footer = 0; footer < 2; ++footer)
    {
        const size_t then = p->then[footer];
        if (then != p->counts[footer])
        {
            const int length = snprintf(spelled[footer], sizeof(spelled[0]), "%zu", then);
            changes[count++] = (litryn_option_change){
                .name = row_counts[footer],
                .spelling = then ? (const unsigned char *)spelled[footer] : NULL,
                .length = then ? (size_t)length : 0};
        }
    }
    if (p->turns_whole)
    {
        /* Its own option goes where it needs none. */
        const char *const whole = p->keeps.whole ? "false" : "true";
        const bool written = p->keeps.whole == p->keeps.otherwise;
        changes[count++] =
            (litryn_option_change){.name = "keep-together",
                                   .spelling = written ? (const unsigned char *)whole : NULL,
                                   .length = written ? strlen(whole) : 0};
    }
    TRY(litryn_vector_init(&items, p->c.allocator, sizeof(span), _Alignof(span)));
    for (size_t i = 0; i < COLUMN_OPTIONS; ++i)
    {
        TRY(litryn_vector_init(&texts[i], p->c.allocator, 1, 1));
    }
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < COLUMN_OPTIONS; ++i)
    {
        bool more = false;
        r = columns_change(p, column_options[i], &items, &texts[i], &changes[count], &more);
        count += more;
    }
    if (r == LITRYN_OK && count && p->out->refusal == LITRYN_TABLE_DONE)
    {
        litryn_source_edit edit = {0};
        r = options_edit(p, p->form.start, p->form.end, changes, count, &edit);
        r = r == LITRYN_OK ? put(p, edit.start, edit.start + edit.delete_length, edit.insert,
                                 edit.insert_length)
                           : r;
    }
    for (size_t i = 0; i < COLUMN_OPTIONS; ++i)
    {
        litryn_vector_destroy(&texts[i]);
    }
    litryn_vector_destroy(&items);
    return r;
}

/* Cells. */

static bool empty(const litryn_table_form_cell *cell)
{
    return cell->start == cell->end;
}

/* The spans and the turn the cell `k` is to have, where they change, as changes of its options. */
static size_t cell_changes(const planner *p, size_t k, char spelled[2][24],
                           litryn_option_change changes[3])
{
    static const char *const names[] = {"span", "row-span"};
    const char *const turn = fate_of(p, k)->turn;
    const size_t was[] = {cell_of(p, k)->columns, cell_of(p, k)->rows};
    const size_t now[] = {fate_of(p, k)->columns, fate_of(p, k)->rows};
    size_t count = 0;
    for (unsigned i = 0; i < 2; ++i)
    {
        if (was[i] != now[i])
        {
            const int length = snprintf(spelled[i], 24, "%zu", now[i]);
            const bool one = now[i] == 1;
            changes[count++] =
                (litryn_option_change){.name = names[i],
                                       .spelling = one ? NULL : (const unsigned char *)spelled[i],
                                       .length = one ? 0 : (size_t)length};
        }
    }
    if (turn)
    {
        changes[count++] =
            (litryn_option_change){.name = "rotation",
                                   .spelling = *turn ? (const unsigned char *)turn : NULL,
                                   .length = strlen(turn)};
    }
    return count;
}

/* The edit that gives the `\cell` `k` its spans and its turn, none where they stay. */
static litryn_result call_edit(planner *p, size_t k, litryn_source_edit *out)
{
    char spelled[2][24];
    litryn_option_change changes[3];
    const size_t count = cell_changes(p, k, spelled, changes);
    *out = (litryn_source_edit){.start = cell_of(p, k)->start};
    return count ? options_edit(p, cell_of(p, k)->start, cell_of(p, k)->end, changes, count, out)
                 : LITRYN_OK;
}

static litryn_result write_call(planner *p, size_t k)
{
    litryn_source_edit edit;
    TRY(call_edit(p, k, &edit));
    return put(p, edit.start, edit.start + edit.delete_length, edit.insert, edit.insert_length);
}

/* The `\cell` `k` with the spans it is to have, appended to `out`. */
static litryn_result call_put(planner *p, size_t k, litryn_vector *out)
{
    litryn_source_edit edit;
    TRY(call_edit(p, k, &edit));
    TRY(source_put(p, cell_of(p, k)->start, edit.start, out));
    TRY(litryn_vector_append(out, edit.insert, edit.insert_length));
    return source_put(p, edit.start + edit.delete_length, cell_of(p, k)->end, out);
}

/* A `\cell` with the spans and the turn the bare cell `k` is to have, up to what it holds. */
static litryn_result call_opened(const planner *p, size_t k, litryn_vector *out)
{
    char spelled[2][24];
    litryn_option_change changes[3];
    const size_t count = cell_changes(p, k, spelled, changes);
    TRY(text_put(out, "\\cell"));
    for (size_t i = 0; i < count; ++i)
    {
        TRY(text_put(out, i ? litryn_form_comma(p->compact) : "("));
        TRY(text_put(out, changes[i].name));
        TRY(text_put(out, litryn_form_colon(p->compact)));
        TRY(litryn_vector_append(out, changes[i].spelling, changes[i].length));
    }
    return text_put(out, count ? ")" : "");
}

/* The edits that write the literal group round `at` in braces, its own first and last. */
static litryn_result group_edits(const planner *p, size_t at, litryn_vector *out)
{
    litryn_prose_group group;
    bool found = false;
    TRY(litryn_vector_init(out, p->c.allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    TRY(litryn_general_edit_prose_group(p->c.source, p->c.revision, p->c.syntax, at, &group,
                                        &found));
    return found ? litryn_prose_group_open(p->c.source, p->c.revision, &group, out)
                 : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The text of the literal cell `k` as it reads in braces, appended to `out`. */
static litryn_result literal_put(planner *p, size_t k, litryn_vector *out)
{
    const litryn_table_form_cell *const cell = cell_of(p, k);
    litryn_vector edits = {0};
    litryn_result r = group_edits(p, cell->held, &edits);
    size_t at = cell->held;
    for (size_t i = 0; r == LITRYN_OK && i < edits.length; ++i)
    {
        const litryn_source_edit *const e = (const litryn_source_edit *)edits.data + i;
        if (i && i + 1 < edits.length && e->start >= cell->held &&
            e->start + e->delete_length <= cell->held_end)
        {
            r = source_put(p, at, e->start, out);
            r = r == LITRYN_OK ? litryn_vector_append(out, e->insert, e->insert_length) : r;
            at = e->start + e->delete_length;
        }
    }
    litryn_vector_destroy(&edits);
    return r == LITRYN_OK ? source_put(p, at, cell->held_end, out) : r;
}

/* What the cell `k` holds, as it reads in braces on a line of its own, appended to `out`: there two
 * hyphens first on it would open a comment. */
static litryn_result held_put(planner *p, size_t k, litryn_vector *out)
{
    const litryn_table_form_cell *const cell = cell_of(p, k);
    const size_t at = out->length;
    TRY(cell->literal ? literal_put(p, k, out) : source_put(p, cell->held, cell->held_end, out));
    const size_t length = out->length - at;
    const unsigned char *const text = (const unsigned char *)out->data + at;
    if (length > 1 && text[0] == '-' && text[1] == '-' && (length == 2 || blank(text[2])))
    {
        TRY(litryn_vector_append(out, "\\", 1));
        unsigned char *const held = (unsigned char *)out->data + at;
        memmove(held + 1, held, length);
        *held = '\\';
    }
    return LITRYN_OK;
}

/* The texts of the cells that go, a blank line before each but the first of all, then `closer`. */
static litryn_result texts_put(planner *p, const char *closer, litryn_vector *out)
{
    const litryn_table_form_cell *const into = cell_of(p, p->joined);
    bool text = into->held < into->held_end;
    for (size_t k = 0; k < p->form.cells.length; ++k)
    {
        const litryn_table_form_cell *const cell = cell_of(p, k);
        if (!fate_of(p, k)->gone || cell->held == cell->held_end)
        {
            continue;
        }
        TRY(text ? text_put(out, p->eol) : LITRYN_OK);
        TRY(text ? text_put(out, p->eol) : LITRYN_OK);
        TRY(held_put(p, k, out));
        text = true;
    }
    return text_put(out, closer);
}

/* p->text written where the cell `k` has none, apart from the `|`s round it as text is, the caret
 * to go to its byte `mark`. */
static litryn_result write_empty(planner *p, size_t k, size_t mark)
{
    const litryn_table_form_cell *const cell = cell_of(p, k);
    const litryn_table_form_row *const row = row_of(p, cell->row);
    const bool first = k == row->first;
    bool last = true; /* Of those that stay. */
    bool broken = false;
    for (size_t i = k + 1; i < row->first + row->count; ++i)
    {
        last = last && fate_of(p, i)->gone;
    }
    for (size_t at = cell->part; at < cell->part_end; ++at)
    {
        broken = broken || byte_is_ending(p, at);
    }
    if (broken && !last)
    {
        TRY(text_put(&p->text, " "));
        return put_marked(p, cell->part_end, &p->text, mark);
    }
    TRY(first ? LITRYN_OK : put(p, cell->part, cell->part, " ", 1));
    TRY(put_marked(p, cell->part, &p->text, mark));
    return broken ? LITRYN_OK : put(p, cell->part, cell->part_end, " ", last ? 0 : 1);
}

/* The bare cell `k` as a `\cell` with the turn it is to have, its text as it stands: a literal
 * group stays one. */
static litryn_result write_turned(planner *p, size_t k)
{
    const litryn_table_form_cell *const cell = cell_of(p, k);
    const litryn_table_form_row *const row = row_of(p, cell->row);
    litryn_vector *const text = &p->text;
    litryn_vector_clear(text);
    TRY(row->literal ? text_put(text, "{") : LITRYN_OK);
    TRY(call_opened(p, k, text));
    if (row->literal)
    {
        TRY(put(p, row->body, row->body, text->data, text->length));
        return put(p, row->body_end, row->body_end, "}", 1);
    }
    TRY(text_put(text, "{"));
    if (empty(cell))
    {
        const size_t opened = text->length;
        TRY(text_put(text, "}"));
        return write_empty(p, k, cell == p->ends[0] ? opened : SIZE_MAX);
    }
    TRY(put(p, cell->start, cell->start, text->data, text->length));
    return put(p, cell->end, cell->end, "}", 1);
}

/* The cell the others' texts go to, with them: a `\cell` over all their rows and columns. */
static litryn_result write_joined(planner *p, size_t k)
{
    const litryn_table_form_cell *const cell = cell_of(p, k);
    const litryn_table_form_row *const row = row_of(p, cell->row);
    litryn_vector *const text = &p->text;
    litryn_vector_clear(text);
    TRY(cell->call ? write_call(p, k) : LITRYN_OK);
    if (cell->literal)
    {
        litryn_vector edits = {0};
        litryn_result r = group_edits(p, cell->held, &edits);
        const litryn_source_edit *const e = edits.data;
        r = r == LITRYN_OK && row->literal ? text_put(text, "{") : r;
        r = r == LITRYN_OK && row->literal ? call_opened(p, k, text) : r;
        r = r == LITRYN_OK && row->literal ? text_put(text, "{") : r;
        for (size_t i = 0; r == LITRYN_OK && i < edits.length; ++i)
        {
            const size_t end = e[i].start + e[i].delete_length;
            if (i + 1 == edits.length)
            {
                litryn_vector_clear(text);
                r = texts_put(p, row->literal ? "}}" : "}", text);
            }
            else if (i || !row->literal)
            {
                litryn_vector_clear(text);
                r = litryn_vector_append(text, e[i].insert, e[i].insert_length);
            }
            r = r == LITRYN_OK ? put(p, e[i].start, end, text->data, text->length) : r;
        }
        litryn_vector_destroy(&edits);
        return r;
    }
    if (cell->call)
    {
        TRY(texts_put(p, "", text));
        return put(p, cell->held_end, cell->held_end, text->data, text->length);
    }
    TRY(call_opened(p, k, text));
    TRY(text_put(text, "{"));
    const size_t opened = text->length;
    if (empty(cell))
    {
        TRY(texts_put(p, "}", text));
        return write_empty(p, k, opened);
    }
    TRY(put_marked(p, cell->start, text, opened));
    litryn_vector_clear(text);
    TRY(texts_put(p, "}", text));
    return put(p, cell->end, cell->end, text->data, text->length);
}

/* The cells `a` to `b` of the row taken out, which keeps others. */
static litryn_result cells_out(planner *p, const litryn_table_form_row *row, size_t a, size_t b)
{
    litryn_vector items;
    TRY(litryn_vector_init(&items, p->c.allocator, sizeof(span), _Alignof(span)));
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < row->count; ++i)
    {
        const litryn_table_form_cell *const cell = cell_of(p, row->first + i);
        span item = {cell->start, cell->end};
        if (empty(cell))
        {
            /* One that goes leaves the blanks of one beside the `|` that stays, and a line's end;
             * all of what one that stays has are its. */
            const bool goes = i >= a && i <= b;
            const bool spaces = spaces_end(&p->c, cell->part, SIZE_MAX) >= cell->part_end;
            const size_t stays = goes && spaces && cell->part < cell->part_end;
            item.start = cell->part + (i ? stays : 0);
            item.end = goes && !spaces ? cell->part : cell->part_end;
            item.end -= i + 1 < row->count ? stays : 0;
        }
        r = litryn_vector_append(&items, &item, 1);
    }
    r = r == LITRYN_OK
            ? items_out(p, items.data, row->count, a, b, a && empty(cell_of(p, row->first + a - 1)))
            : r;
    for (size_t i = 0; r == LITRYN_OK && i < p->spans.length; ++i)
    {
        const span out = ((const span *)p->spans.data)[i];
        r = put(p, out.start, out.end, NULL, 0);
    }
    litryn_vector_destroy(&items);
    return r;
}

/* What new cells of the row are parted with, before its cell `i` or after its last. */
static litryn_result bar_put(planner *p, const litryn_table_form_row *row, size_t i,
                             litryn_vector *out)
{
    if (row->count < 2)
    {
        return text_put(out, plain_bar);
    }
    const size_t next = !i ? 1 : i < row->count ? i : row->count - 1;
    const litryn_table_form_cell *const pair = cell_of(p, row->first + next - 1);
    return empty(&pair[0]) || empty(&pair[1])
               ? text_put(out, plain_bar)
               : joint_put(p, pair[0].end, pair[1].start, '|', plain_bar, out);
}

/* The new cells `add`, `count` of them all for one place, with `bar` between them: *mark is the
 * first empty one's place in `out`. */
static litryn_result added_put(planner *p, const new_cells *add, size_t count,
                               const litryn_vector *bar, litryn_vector *out, size_t *mark)
{
    bool parted = false;
    for (size_t k = 0; k < count; ++k)
    {
        for (size_t i = 0; i < add[k].count; ++i)
        {
            TRY(parted ? litryn_vector_append(out, bar->data, bar->length) : LITRYN_OK);
            parted = true;
            if (add[k].moved != SIZE_MAX)
            {
                TRY(call_put(p, add[k].moved, out));
                continue;
            }
            TRY(text_put(out, empty_cell));
            *mark = *mark == SIZE_MAX ? out->length - 1 : *mark;
        }
    }
    return LITRYN_OK;
}

/* The spaces and tabs the line `at` stands on begins with. */
static litryn_result indent_put(const planner *p, size_t at, litryn_vector *out)
{
    char *indent = NULL;
    size_t width = 0;
    bool alone;
    TRY(litryn_form_line_indent(p->c.source, p->c.revision, p->c.allocator, at, &indent, &width,
                                &alone));
    const litryn_result r = litryn_vector_append(out, indent, width);
    litryn_form_indent_release(p->c.allocator, indent, width);
    return r;
}

/* The new cells `add` of the row, `count` of them all for one place. */
static litryn_result write_added(planner *p, const litryn_table_form_row *row, const new_cells *add,
                                 size_t count, bool caret)
{
    const size_t i = add->before;
    const bool after = i == row->count;
    const litryn_table_form_cell *const beside = cell_of(p, row->first + (after ? i - 1 : i));
    const bool one_line = spaces_end(&p->c, beside->part, SIZE_MAX) >= beside->part_end;
    const bool spaces = one_line && beside->part_end > beside->part;
    litryn_vector *const text = &p->text;
    litryn_vector bar;
    size_t mark = SIZE_MAX;
    size_t at = after ? beside->end : beside->lead;
    TRY(litryn_vector_init(&bar, p->c.allocator, 1, 1));
    litryn_result r = bar_put(p, row, i, &bar);
    litryn_vector_clear(text);
    if (r == LITRYN_OK && empty(beside))
    {
        /* The blanks it has stay on its side of the new `|`. */
        at = after && one_line ? beside->part_end : beside->part;
        r = text_put(text, after ? spaces ? "| " : plain_bar : i ? " " : "");
    }
    else if (r == LITRYN_OK && after)
    {
        r = litryn_vector_append(text, bar.data, bar.length);
    }
    r = r == LITRYN_OK ? added_put(p, add, count, &bar, text, &mark) : r;
    if (r == LITRYN_OK && !after && empty(beside))
    {
        r = text_put(text, " |");
    }
    else if (r == LITRYN_OK && !after && beside->lead < beside->start)
    {
        /* The comments on the lines above that cell are its. */
        r = text_put(text, " |");
        r = r == LITRYN_OK ? text_put(text, p->eol) : r;
        r = r == LITRYN_OK ? indent_put(p, at, text) : r;
    }
    else if (r == LITRYN_OK && !after)
    {
        r = litryn_vector_append(text, bar.data, bar.length);
    }
    litryn_vector_destroy(&bar);
    return r == LITRYN_OK ? put_marked(p, at, text, caret ? mark : SIZE_MAX) : r;
}

/* Those of the row whose text is a literal group, now one cell of several. */
static litryn_result write_literal(planner *p, const litryn_table_form_row *row,
                                   const new_cells *add, size_t count, bool caret)
{
    litryn_vector *const text = &p->text;
    litryn_vector bar;
    size_t before = 0; /* So many go before it. */
    size_t mark = SIZE_MAX;
    while (before < count && !add[before].before)
    {
        ++before;
    }
    TRY(litryn_vector_init(&bar, p->c.allocator, 1, 1));
    litryn_vector_clear(text);
    litryn_result r = text_put(&bar, plain_bar);
    r = r == LITRYN_OK ? text_put(text, "{") : r;
    r = r == LITRYN_OK ? added_put(p, add, before, &bar, text, &mark) : r;
    r = r == LITRYN_OK && before ? text_put(text, plain_bar) : r;
    r = r == LITRYN_OK ? text_put(text, "\\cell") : r;
    r = r == LITRYN_OK ? put_marked(p, row->body, text, caret ? mark : SIZE_MAX) : r;
    litryn_vector_clear(text);
    mark = SIZE_MAX;
    r = r == LITRYN_OK && before < count ? text_put(text, plain_bar) : r;
    r = r == LITRYN_OK ? added_put(p, add + before, count - before, &bar, text, &mark) : r;
    r = r == LITRYN_OK ? text_put(text, "}") : r;
    litryn_vector_destroy(&bar);
    return r == LITRYN_OK ? put_marked(p, row->body_end, text, caret ? mark : SIZE_MAX) : r;
}

/* A row that stays, its new cells `add` in the order of their places. */
static litryn_result write_row(planner *p, size_t r, const new_cells *add, size_t count)
{
    const litryn_table_form_row *const row = row_of(p, r);
    const bool caret = !p->marked || r == p->ends[0]->row;
    if (row->literal && count)
    {
        return write_literal(p, row, add, count, caret);
    }
    size_t next = 0;
    for (size_t i = 0; i <= row->count; ++i)
    {
        size_t here = next;
        while (here < count && add[here].before == i)
        {
            ++here;
        }
        TRY(here > next ? write_added(p, row, add + next, here - next, caret) : LITRYN_OK);
        next = here;
        if (i == row->count)
        {
            break;
        }
        const size_t k = row->first + i;
        if (fate_of(p, k)->gone)
        {
            size_t last = i;
            while (last + 1 < row->count && fate_of(p, row->first + last + 1)->gone)
            {
                ++last;
            }
            TRY(cells_out(p, row, i, last));
            i = last;
        }
        else
        {
            const bool turned = !cell_of(p, k)->call && fate_of(p, k)->turn;
            TRY(k == p->joined ? write_joined(p, k)
                : turned       ? write_turned(p, k)
                               : write_call(p, k));
        }
    }
    return LITRYN_OK;
}

/* Rows. */

/* The rows `a` to `b` taken out, with the lines they leave empty; comments between them stay. */
static litryn_result rows_out(planner *p, size_t a, size_t b)
{
    for (size_t first = a; first <= b;)
    {
        size_t last = first;
        while (last < b && blank_between(&p->c, row_of(p, last)->end, row_of(p, last + 1)->start))
        {
            ++last;
        }
        size_t start = row_of(p, first)->start;
        size_t end = row_of(p, last)->end;
        const size_t after = spaces_end(&p->c, end, SIZE_MAX);
        if (after >= p->form.close || byte_is_ending(p, after))
        {
            unsigned char x = 0;
            while (start > p->form.open && byte_at(&p->c, start - 1, &x) && blank(x))
            {
                --start;
            }
        }
        else
        {
            end = skip_blank(&p->c, end, p->form.close);
        }
        TRY(put(p, start, end, NULL, 0));
        first = last + 1;
    }
    return LITRYN_OK;
}

/* What parts a new row from the row `r` it goes above, or below: what parts that from the next one
 * there, or from its other one, but always the end of a line where a comment ends there (`line`).
 */
static litryn_result row_gap(planner *p, size_t r, bool below, bool line, litryn_vector *out)
{
    const size_t rows = p->form.rows.length;
    size_t next = below ? r + 1 : r; /* The later of the two rows it is taken from. */
    next = next && next < rows ? next : below ? r : r + 1;
    if (next && next < rows)
    {
        const size_t end = row_of(p, next)->start;
        size_t at = row_of(p, next - 1)->end;
        if (blank_between(&p->c, at, end))
        {
            const size_t start = at;
            while (at < end && !byte_is_ending(p, at))
            {
                ++at;
            }
            if (at < end || !line)
            {
                return source_put(p, at < end ? at : start, end, out);
            }
        }
    }
    size_t begins;
    if (!line && !starts_line(p, row_of(p, r)->start, &begins))
    {
        return LITRYN_OK;
    }
    TRY(text_put(out, p->eol));
    return indent_put(p, row_of(p, r)->start, out);
}

/* Where a row above the row `r` goes: before the comments on the lines right above it. */
static size_t above_row(const planner *p, size_t r)
{
    const size_t floor = r ? row_of(p, r - 1)->end : p->form.open;
    size_t at = row_of(p, r)->start;
    size_t line;
    size_t comment[2];
    while (starts_line(p, at, &line) && line > floor)
    {
        const size_t end = ending_start(p, line);
        size_t begins;
        if (end <= floor || !litryn_general_comment_at(&p->c, end - 1, comment) ||
            comment[0] < floor || !starts_line(p, comment[0], &begins))
        {
            break;
        }
        at = comment[0];
    }
    return at;
}

/* The new rows, of a cell for each column that no cell goes on through there. */
static litryn_result write_rows_new(planner *p)
{
    const bool below = p->row_at > p->row_beside;
    const size_t columns = row_of(p, p->row_beside)->columns;
    litryn_vector row;
    litryn_vector parting;
    litryn_vector taken;
    TRY(litryn_vector_init(&row, p->c.allocator, 1, 1));
    TRY(litryn_vector_init(&parting, p->c.allocator, 1, 1));
    TRY(litryn_vector_init(&taken, p->c.allocator, sizeof(bool), _Alignof(bool)));
    litryn_result r = litryn_vector_reserve(&taken, columns);
    for (const bool no = false; r == LITRYN_OK && taken.length < columns;)
    {
        r = litryn_vector_append(&taken, &no, 1);
    }
    for (size_t k = 0; r == LITRYN_OK && k < p->form.cells.length; ++k)
    {
        const litryn_table_form_cell *const cell = cell_of(p, k);
        const bool through = cell->row < p->row_at && cell->row + cell->rows > p->row_at;
        for (size_t c = 0; through && c < cell->columns && cell->column + c < columns; ++c)
        {
            ((bool *)taken.data)[cell->column + c] = true;
        }
    }
    r = r == LITRYN_OK ? text_put(&row, row_opens) : r;
    for (size_t c = 0; r == LITRYN_OK && c < columns; ++c)
    {
        if (!((const bool *)taken.data)[c])
        {
            r = row.length > strlen(row_opens) ? text_put(&row, plain_bar) : r;
            r = r == LITRYN_OK ? text_put(&row, empty_cell) : r;
        }
    }
    r = r == LITRYN_OK ? text_put(&row, "}") : r;
    /* A comment behind the row on its line, or right above it, stays with it. */
    const litryn_table_form_row *const beside = row_of(p, p->row_beside);
    size_t comment[2];
    size_t at = below ? beside->end : above_row(p, p->row_beside);
    const bool behind =
        below && litryn_general_comment_at(&p->c, spaces_end(&p->c, at, SIZE_MAX), comment);
    const bool line = below ? behind : at != beside->start;
    at = behind ? comment[1] : at;
    r = r == LITRYN_OK ? row_gap(p, p->row_beside, below, line, &parting) : r;
    litryn_vector_clear(&p->text);
    for (size_t i = 0; r == LITRYN_OK && i < p->rows_new; ++i)
    {
        const litryn_vector *const parts[] = {below ? &parting : &row, below ? &row : &parting};
        r = litryn_vector_append(&p->text, parts[0]->data, parts[0]->length);
        r = r == LITRYN_OK ? litryn_vector_append(&p->text, parts[1]->data, parts[1]->length) : r;
    }
    const size_t mark = (below ? parting.length : 0) + strlen(row_opens) + strlen(empty_cell) - 1;
    r = r == LITRYN_OK ? put_marked(p, at, &p->text, mark) : r;
    litryn_vector_destroy(&row);
    litryn_vector_destroy(&parting);
    litryn_vector_destroy(&taken);
    return r;
}

/* The edits of all that becomes of the table, in the order of the source. */
static litryn_result write_table(planner *p)
{
    const size_t rows = p->form.rows.length;
    const new_cells *const added = p->added.data;
    size_t next = 0;
    TRY(write_options(p));
    for (size_t r = 0; r < rows && p->out->refusal == LITRYN_TABLE_DONE; ++r)
    {
        const bool beside = p->rows_new && r == p->row_beside;
        TRY(beside && p->row_at == r ? write_rows_new(p) : LITRYN_OK);
        size_t last = next;
        while (last < p->added.length && added[last].row == r)
        {
            ++last;
        }
        if (*gone_of(p, r))
        {
            size_t end = r;
            while (end + 1 < rows && *gone_of(p, end + 1))
            {
                ++end;
            }
            TRY(rows_out(p, r, end));
            r = end;
            continue;
        }
        TRY(write_row(p, r, added + next, last - next));
        next = last;
        TRY(beside && p->row_at > r ? write_rows_new(p) : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* What each command makes of the table. */

/* `area` with all of the cell in it. */
static table_area area_with(table_area area, const litryn_table_form_cell *cell)
{
    const size_t bottom = cell->row + cell->rows - 1;
    const size_t right = cell->column + cell->columns - 1;
    return (table_area){.top = cell->row < area.top ? cell->row : area.top,
                        .bottom = bottom > area.bottom ? bottom : area.bottom,
                        .left = cell->column < area.left ? cell->column : area.left,
                        .right = right > area.right ? right : area.right};
}

/* How many of the columns `first` to `last` the cell covers. */
static size_t columns_in(const litryn_table_form_cell *cell, size_t first, size_t last)
{
    const size_t past = cell->column + cell->columns;
    const size_t from = cell->column > first ? cell->column : first;
    const size_t to = past < last + 1 ? past : last + 1;
    return to > from ? to - from : 0;
}

/* Whether the row is one of the header's, or of the `footer`'s. */
static bool repeated(const planner *p, size_t r, unsigned footer)
{
    return footer ? p->form.rows.length - r <= p->counts[1] : r < p->counts[0];
}

/* The rows left without a cell of their own go too, and what the cells span and the header and the
 * footer count follow the rows that come and go. */
static void rows_follow(planner *p)
{
    const size_t rows = p->form.rows.length;
    size_t lost[2] = {0, 0};
    bool changes = p->rows_new;
    for (size_t r = 0; r < rows; ++r)
    {
        const litryn_table_form_row *const row = row_of(p, r);
        bool all = true;
        for (size_t i = 0; all && i < row->count; ++i)
        {
            all = fate_of(p, row->first + i)->gone;
        }
        *gone_of(p, r) = *gone_of(p, r) || all;
        changes = changes || *gone_of(p, r);
        lost[0] += *gone_of(p, r) && repeated(p, r, 0);
        lost[1] += *gone_of(p, r) && repeated(p, r, 1);
    }
    for (size_t k = 0; k < p->form.cells.length; ++k)
    {
        cell_fate *const fate = fate_of(p, k);
        const size_t first = cell_of(p, k)->row;
        const size_t past = first + fate->rows;
        for (size_t r = first; past > first + 1 && r < past && r < rows; ++r)
        {
            fate->rows -= *gone_of(p, r);
        }
        fate->rows += first < p->row_at && past > p->row_at ? p->rows_new : 0;
    }
    for (unsigned footer = 0; footer < 2; ++footer)
    {
        /* A new one between two of them is one of them, and so is one at the table's end. */
        const bool wins =
            p->rows_new && (footer ? repeated(p, p->row_at - 1, 1) : repeated(p, p->row_at, 0));
        p->then[footer] += wins ? p->rows_new : 0;
        p->then[footer] -= lost[footer];
        if (changes && p->counts[footer] == SIZE_MAX)
        {
            p->out->refusal = LITRYN_TABLE_NUMBER;
        }
    }
}

static void rows_added(planner *p, bool below, size_t count)
{
    p->rows_new = count;
    p->row_beside = below ? p->area.bottom : p->area.top;
    p->row_at = below ? p->area.bottom + 1 : p->area.top;
    rows_follow(p);
}

static litryn_result columns_added(planner *p, bool after, size_t count)
{
    size_t through = 0; /* The rows before it have a cell that goes on through the new columns. */
    p->columns_new = count;
    p->column_at = after ? p->area.right + 1 : p->area.left;
    for (size_t r = 0; r < p->form.rows.length; ++r)
    {
        const litryn_table_form_row *const row = row_of(p, r);
        size_t before = row->count;
        for (size_t i = row->count; i-- > 0;)
        {
            const litryn_table_form_cell *const cell = cell_of(p, row->first + i);
            before = cell->column >= p->column_at ? i : before;
            if (cell->column < p->column_at && cell->column + cell->columns > p->column_at)
            {
                fate_of(p, row->first + i)->columns += count;
                through = cell->row + cell->rows > through ? cell->row + cell->rows : through;
            }
        }
        const new_cells add = {.row = r, .before = before, .count = count, .moved = SIZE_MAX};
        TRY(r < through ? LITRYN_OK : litryn_vector_append(&p->added, &add, 1));
    }
    return LITRYN_OK;
}

/* The cells of the rows that go which go on into the row `r` below them are written there. */
static litryn_result cells_moved(planner *p, size_t r)
{
    const litryn_table_form_row *const row = row_of(p, r);
    for (size_t k = 0; k < row->first; ++k)
    {
        const litryn_table_form_cell *const cell = cell_of(p, k);
        if (cell->row < p->area.top || cell->row + cell->rows <= r)
        {
            continue;
        }
        new_cells add = {.row = r, .count = 1, .moved = k};
        while (add.before < row->count &&
               cell_of(p, row->first + add.before)->column < cell->column)
        {
            ++add.before;
        }
        TRY(litryn_vector_append(&p->added, &add, 1));
        /* In the order of their columns: those of one row stand so already. */
        new_cells *const all = p->added.data;
        for (size_t i = p->added.length - 1;
             i && cell_of(p, all[i - 1].moved)->column > cell_of(p, all[i].moved)->column; --i)
        {
            const new_cells other = all[i - 1];
            all[i - 1] = all[i];
            all[i] = other;
        }
    }
    return LITRYN_OK;
}

/* What the cell shows is selected, or the caret stands before it, or in the cell where that is
 * nothing. */
static litryn_result cell_text(planner *p, const litryn_table_form_cell *cell, bool caret)
{
    scope_path path;
    TRY(litryn_general_path_of(&p->c, cell->held, &path));
    p->place = cell->held;
    p->place_end = cell->held_end;
    const scope *const round = path.depth ? &path.at[path.depth - 1] : NULL;
    if (round && !path.overflow && !round->literal && cell->held < cell->held_end)
    {
        litryn_general_shown_text(&p->c, round->body, cell->held, true, &p->place);
        litryn_general_shown_text(&p->c, round->body, cell->held_end, false, &p->place_end);
    }
    p->place_end = caret ? p->place : p->place_end;
    return LITRYN_OK;
}

/* The caret goes to the text of the cell of the row `r` that covers the column, or to its last
 * before that. */
static litryn_result caret_to(planner *p, size_t r, size_t column)
{
    const litryn_table_form_row *const row = row_of(p, r);
    size_t k = SIZE_MAX;
    for (size_t i = row->first; i < row->first + row->count; ++i)
    {
        k = !fate_of(p, i)->gone && (k == SIZE_MAX || cell_of(p, i)->column <= column) ? i : k;
    }
    p->past = true;
    return k == SIZE_MAX ? LITRYN_OK : cell_text(p, cell_of(p, k), true);
}

static litryn_result rows_removed(planner *p)
{
    const table_area area = p->area;
    const size_t rows = p->form.rows.length;
    if (!area.top && area.bottom + 1 == rows)
    {
        p->out->refusal = LITRYN_TABLE_LAST_ROW;
        return LITRYN_OK;
    }
    for (size_t r = area.top; r <= area.bottom; ++r)
    {
        *gone_of(p, r) = true;
    }
    rows_follow(p);
    const bool below = area.bottom + 1 < rows;
    TRY(caret_to(p, below ? area.bottom + 1 : area.top - 1, p->ends[0]->column));
    return below ? cells_moved(p, area.bottom + 1) : LITRYN_OK;
}

static litryn_result columns_removed(planner *p)
{
    const table_area area = p->area;
    if (!area.left && area.right + 1 >= p->form.columns)
    {
        p->out->refusal = LITRYN_TABLE_LAST_COLUMN;
        return LITRYN_OK;
    }
    p->columns_gone = area.right + 1 - area.left;
    for (size_t k = 0; k < p->form.cells.length; ++k)
    {
        const litryn_table_form_cell *const cell = cell_of(p, k);
        const size_t out = columns_in(cell, area.left, area.right);
        fate_of(p, k)->gone = out == cell->columns;
        fate_of(p, k)->columns -= out < cell->columns ? out : 0;
    }
    rows_follow(p);
    size_t r = p->ends[0]->row;
    while (r + 1 < p->form.rows.length && *gone_of(p, r))
    {
        ++r;
    }
    while (r && *gone_of(p, r))
    {
        --r;
    }
    return caret_to(p, r, area.right + 1);
}

/* The `\cell` written at the start of `cell`, in the syntax tree. */
static size_t call_node(const planner *p, const litryn_table_form_cell *cell)
{
    litryn_syntax_node_info info = {0};
    size_t id = p->form.node;
    do
    {
        id = child_reaching(&p->c, id, cell->start + 1);
    } while (id != LITRYN_SYNTAX_NONE && node(&p->c, id, &info) == LITRYN_OK &&
             (info.kind != LITRYN_SYNTAX_CONSTRUCT || info.start != cell->start));
    return id;
}

/* Whether the node `id` is written as `word`. */
static bool written_as(const general_context *c, size_t id, const char *word)
{
    litryn_syntax_node_info info;
    unsigned char b;
    bool same = node(c, id, &info) == LITRYN_OK && info.length == strlen(word);
    for (size_t i = 0; same && i < info.length; ++i)
    {
        same = byte_at(c, info.start + i, &b) && b == (unsigned char)word[i];
    }
    return same;
}

/* The value of the cell's `rotation` in the syntax tree, LITRYN_SYNTAX_NONE for none. */
static size_t rotation_of(const planner *p, const litryn_table_form_cell *cell)
{
    return cell->call ? litryn_general_option_value(&p->c, call_node(p, cell), "rotation")
                      : LITRYN_SYNTAX_NONE;
}

/* The quarters to the left it is written turned by, 0 for none and for what is calculated. */
static unsigned quarters_of(const planner *p, const litryn_table_form_cell *cell)
{
    const size_t rotation = rotation_of(p, cell);
    unsigned quarters = 3;
    while (quarters && !written_as(&p->c, rotation, turns[quarters]))
    {
        --quarters;
    }
    return quarters;
}

/* Whether what turned text cannot set (LANGUAGE "Turned cells") is written in [from, to) of the
 * node `id`: a list, or, `quarter` turned, a footnote or a drop cap. A note's text is set
 * elsewhere, upright. */
static bool upright_only(const general_context *c, size_t id, size_t from, size_t to, bool quarter)
{
    static const char *const list[] = {"list"};
    static const char *const notes[] = {"footnote", "endnote"};
    litryn_syntax_node_info info;
    for (size_t child = child_reaching(c, id, from + 1);
         child != LITRYN_SYNTAX_NONE && node(c, child, &info) == LITRYN_OK && info.start < to;
         child = next_sibling(c, child))
    {
        char name[GENERAL_NAME];
        const bool call = info.kind == LITRYN_SYNTAX_CONSTRUCT;
        const size_t length = call ? litryn_general_command_name(c, child, name) : 0;
        const size_t cap =
            call ? litryn_general_option_value(c, child, "drop-cap") : LITRYN_SYNTAX_NONE;
        if (name_is(name, length, list, 1) || (quarter && name_is(name, length, notes, 1)) ||
            (quarter && cap != LITRYN_SYNTAX_NONE && !written_as(c, cap, "none")))
        {
            return true;
        }
        if (info.child_count && !name_is(name, length, notes, 2) &&
            upright_only(c, child, from, to, quarter))
        {
            return true;
        }
    }
    return false;
}

/* The rectangle widened by every cell that spans into it: how many cells it holds. */
static size_t area_whole(planner *p)
{
    table_area *const area = &p->area;
    size_t inside = 0;
    for (size_t before = SIZE_MAX; inside != before;)
    {
        before = inside;
        inside = 0;
        for (size_t k = 0; k < p->form.cells.length; ++k)
        {
            const litryn_table_form_cell *const cell = cell_of(p, k);
            if (cell->row <= area->bottom && cell->row + cell->rows > area->top &&
                columns_in(cell, area->left, area->right))
            {
                *area = area_with(*area, cell);
                ++inside;
            }
        }
    }
    return inside;
}

static litryn_result cells_joined(planner *p)
{
    if (!p->form.even || area_whole(p) < 2)
    {
        p->out->refusal = p->form.even ? LITRYN_TABLE_ONE_CELL : LITRYN_TABLE_PROBLEM;
        return LITRYN_OK;
    }
    const table_area area = p->area;
    unsigned quarters = 0; /* The cell they go into is turned by. */
    for (size_t k = 0; k < p->form.cells.length; ++k)
    {
        const litryn_table_form_cell *const cell = cell_of(p, k);
        const bool in = cell->row >= area.top && cell->row <= area.bottom &&
                        columns_in(cell, area.left, area.right);
        if (in && p->joined == SIZE_MAX)
        {
            p->joined = k;
            quarters = quarters_of(p, cell);
        }
        fate_of(p, k)->gone = in && k != p->joined;
        if (fate_of(p, k)->gone && quarters &&
            upright_only(&p->c, p->form.node, cell->start, cell->end, quarters % 2 != 0))
        {
            p->out->refusal = LITRYN_TABLE_UNTURNED;
        }
    }
    fate_of(p, p->joined)->rows = area.bottom + 1 - area.top;
    fate_of(p, p->joined)->columns = area.right + 1 - area.left;
    rows_follow(p);
    for (size_t r = area.top + 1; r <= area.bottom; ++r)
    {
        for (unsigned footer = 0; footer < 2; ++footer)
        {
            if (!*gone_of(p, r) && repeated(p, r, footer) != repeated(p, area.top, footer))
            {
                p->out->refusal = LITRYN_TABLE_ACROSS;
            }
        }
    }
    return cell_text(p, cell_of(p, p->joined), true);
}

/* What is selected stays so, of a cell that is turned what it holds; a caret in an empty one goes
 * between its braces. */
static void selection_kept(planner *p)
{
    const litryn_table_form_cell *const cells = p->form.cells.data;
    const bool caret = p->place == p->place_end;
    size_t *const places[] = {&p->place, &p->place_end};
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_table_form_cell *const cell = p->ends[i];
        if (fate_of(p, (size_t)(cell - cells))->turn)
        {
            *places[i] = *places[i] < cell->held       ? cell->held
                         : *places[i] > cell->held_end ? cell->held_end
                                                       : *places[i];
            p->past = p->past || (!i && !cell->call && p->place == cell->held);
        }
    }
    p->place_end = caret ? p->place : p->place_end;
    p->kept = true;
}

/* The cells of the rectangle, those that span into it with them, turned so many quarters to the
 * left. */
static litryn_result cells_turned(planner *p, unsigned quarters)
{
    const table_area area = p->area;
    const bool one = p->ends[0] == p->ends[1];
    for (size_t k = 0; k < p->form.cells.length; ++k)
    {
        const litryn_table_form_cell *const cell = cell_of(p, k);
        const bool in = cell->row <= area.bottom && cell->row + cell->rows > area.top &&
                        columns_in(cell, area.left, area.right);
        const size_t rotation = rotation_of(p, cell);
        const bool so = rotation == LITRYN_SYNTAX_NONE
                            ? !quarters
                            : written_as(&p->c, rotation, turns[quarters]);
        if (!(one ? cell == p->ends[0] : in) || so)
        {
            continue;
        }
        if (quarters &&
            upright_only(&p->c, p->form.node, cell->start, cell->end, quarters % 2 != 0))
        {
            p->out->refusal = LITRYN_TABLE_UNTURNED;
            return LITRYN_OK;
        }
        fate_of(p, k)->turn = quarters ? turns[quarters] : "";
    }
    selection_kept(p);
    return LITRYN_OK;
}

/* The next cell, or the one before: its text, or a new row after the last. The selection stays as
 * it is before the first. */
static litryn_result cell_beside(planner *p, bool next)
{
    const litryn_table_form_cell *const cells = p->form.cells.data;
    const size_t k = (size_t)(p->ends[next ? 1 : 0] - cells);
    if (next && k + 1 == p->form.cells.length)
    {
        p->area.bottom = p->form.rows.length - 1;
        rows_added(p, true, 1);
        p->out->refusal = p->form.counted ? p->out->refusal : LITRYN_TABLE_NUMBER;
        return LITRYN_OK;
    }
    return next || k ? cell_text(p, &cells[next ? k + 1 : k - 1], false) : LITRYN_OK;
}

/* The table goes, and with it the narrower of the gaps that part it from what stands before it and
 * after it; the gap before it where it is the last of its text. */
static litryn_result table_out(planner *p)
{
    const size_t start = p->form.start;
    const size_t end = p->form.end;
    scope_path path;
    TRY(litryn_general_path_of(&p->c, start, &path));
    if (path.overflow || !path.depth)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const scope *const round = &path.at[path.depth - 1];
    size_t gaps[2] = {start, end};
    size_t lines[2] = {0, 0};
    unsigned char b;
    while (gaps[0] > round->open_end && byte_at(&p->c, gaps[0] - 1, &b) && blank(b))
    {
        lines[0] += b == '\n';
        --gaps[0];
    }
    while (gaps[1] < round->close_start && byte_at(&p->c, gaps[1], &b) && blank(b))
    {
        lines[1] += b == '\n';
        ++gaps[1];
    }
    const bool first = gaps[0] == round->open_end;
    const bool last = gaps[1] == round->close_start;
    const bool before =
        last || (!first && (lines[1] > lines[0] || (lines[1] == lines[0] && gaps[0] == start)));
    TRY(put(p, before ? gaps[0] : start, before ? end : gaps[1], NULL, 0));
    if (!litryn_general_shown_text(&p->c, round->body, end, true, &p->place) &&
        !litryn_general_shown_text(&p->c, round->body, start, false, &p->place))
    {
        p->place = start;
    }
    p->place_end = p->place;
    return LITRYN_OK;
}

/* The header rows off, or on: the fewest first rows that no cell spans out of. */
static void header_turned(planner *p)
{
    const size_t rows = p->form.rows.length;
    size_t header = p->counts[0] ? 0 : 1;
    for (size_t k = 0; k < p->form.cells.length && cell_of(p, k)->row < header; ++k)
    {
        const size_t past = cell_of(p, k)->row + cell_of(p, k)->rows;
        header = past > header ? past : header;
    }
    p->then[0] = header;
    if (p->counts[1] != SIZE_MAX && p->counts[1] + header > rows)
    {
        p->then[1] = header < rows ? rows - header : 0;
    }
}

/* Why the command cannot be: what it needs of the table that this is not. */
static litryn_table_refusal refused(const planner *p, litryn_table_operation operation)
{
    const bool out = operation == LITRYN_TABLE_OUT;
    const bool cells = operation != LITRYN_TABLE_HEADER && operation != LITRYN_TABLE_WHOLE && !out;
    const bool parts = operation == LITRYN_TABLE_JOIN || operation == LITRYN_TABLE_COLUMN_BEFORE ||
                       operation == LITRYN_TABLE_COLUMN_AFTER ||
                       operation == LITRYN_TABLE_COLUMNS_OUT;
    const bool alone = operation == LITRYN_TABLE_NEXT || operation == LITRYN_TABLE_PREVIOUS ||
                       (operation >= LITRYN_TABLE_UPRIGHT && p->ends[0] == p->ends[1]);
    return (out ? !p->form.alone : !p->form.whole) ? LITRYN_TABLE_PROBLEM
           : cells && (!p->ends[0] || !p->ends[1]) ? LITRYN_TABLE_NO_CELL
           : cells && !alone && !p->form.counted   ? LITRYN_TABLE_NUMBER
           : parts && !p->form.parted              ? LITRYN_TABLE_PROBLEM
                                                   : LITRYN_TABLE_DONE;
}

/* What becomes of each row and cell, and where the caret goes. */
static litryn_result decide(planner *p, litryn_table_operation operation)
{
    const bool one = p->ends[0] == p->ends[1];
    const size_t rows = one ? 1 : p->area.bottom + 1 - p->area.top;
    const size_t columns = one ? 1 : p->area.right + 1 - p->area.left;
    switch (operation)
    {
        case LITRYN_TABLE_JOIN:
            return cells_joined(p);
        case LITRYN_TABLE_ROW_ABOVE:
        case LITRYN_TABLE_ROW_BELOW:
            rows_added(p, operation == LITRYN_TABLE_ROW_BELOW, rows);
            return LITRYN_OK;
        case LITRYN_TABLE_COLUMN_BEFORE:
        case LITRYN_TABLE_COLUMN_AFTER:
            return columns_added(p, operation == LITRYN_TABLE_COLUMN_AFTER, columns);
        case LITRYN_TABLE_ROWS_OUT:
            return rows_removed(p);
        case LITRYN_TABLE_COLUMNS_OUT:
            return columns_removed(p);
        case LITRYN_TABLE_HEADER:
            header_turned(p);
            return LITRYN_OK;
        case LITRYN_TABLE_WHOLE:
            p->turns_whole = true;
            return LITRYN_OK;
        case LITRYN_TABLE_NEXT:
        case LITRYN_TABLE_PREVIOUS:
            return cell_beside(p, operation == LITRYN_TABLE_NEXT);
        case LITRYN_TABLE_OUT:
            return table_out(p);
        case LITRYN_TABLE_UPRIGHT:
        case LITRYN_TABLE_TURN_LEFT:
        case LITRYN_TABLE_TURN_OVER:
        case LITRYN_TABLE_TURN_RIGHT:
            return cells_turned(p, (unsigned)operation - LITRYN_TABLE_UPRIGHT);
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Where the text at `at` starts once the edits are made: after what they put in before it, but for
 * the backslash its first bytes take. */
static size_t text_place(const litryn_source_edit *edits, size_t count, size_t at)
{
    size_t place = litryn_edits_place(edits, count, at);
    for (size_t i = 0; i < count && edits[i].start <= at; ++i)
    {
        const size_t length = edits[i].insert_length;
        if (edits[i].start == at && !edits[i].delete_length)
        {
            place += length - (((const char *)edits[i].insert)[length - 1] == '\\');
        }
    }
    return place;
}

/* The edits complete, and the place of the caret once they are made. */
static litryn_result finish(planner *p)
{
    litryn_table_change *const out = p->out;
    TRY(litryn_source_change_finish(&out->made, p->c.allocator, p->c.source, p->c.revision,
                                    p->c.syntax, p->authored));
    const litryn_source_edit *const edits = out->made.edits.data;
    const size_t count = out->made.edits.length;
    out->start =
        p->past ? text_place(edits, count, p->place) : litryn_edits_place(edits, count, p->place);
    if (p->marked)
    {
        size_t k = 0;
        while (k + 1 < count && edits[k].start < p->mark_at)
        {
            ++k;
        }
        out->start = litryn_edits_place(edits, count, edits[k].start) + p->mark;
    }
    out->length = p->place_end > p->place && (!p->marked || p->kept)
                      ? litryn_edits_place(edits, count, p->place_end) - out->start
                      : 0;
    return LITRYN_OK;
}

static litryn_result planner_init(planner *p)
{
    const litryn_allocator a = p->c.allocator;
    const cell_fate stays = {.rows = 1, .columns = 1};
    const bool no = false;
    p->joined = SIZE_MAX;
    TRY(litryn_vector_init(&p->fates, a, sizeof(cell_fate), _Alignof(cell_fate)));
    TRY(litryn_vector_init(&p->gone, a, sizeof(bool), _Alignof(bool)));
    TRY(litryn_vector_init(&p->added, a, sizeof(new_cells), _Alignof(new_cells)));
    TRY(litryn_vector_init(&p->text, a, 1, 1));
    TRY(litryn_vector_init(&p->options, a, 1, 1));
    TRY(litryn_vector_init(&p->spans, a, sizeof(span), _Alignof(span)));
    for (size_t k = 0; k < p->form.cells.length; ++k)
    {
        TRY(litryn_vector_append(&p->fates, &stays, 1));
        fate_of(p, k)->rows = cell_of(p, k)->rows;
        fate_of(p, k)->columns = cell_of(p, k)->columns;
    }
    for (size_t r = 0; r < p->form.rows.length; ++r)
    {
        TRY(litryn_vector_append(&p->gone, &no, 1));
    }
    for (unsigned footer = 0; footer < 2; ++footer)
    {
        TRY(litryn_table_count(p->c.source, p->c.revision, p->c.syntax, p->form.node,
                               row_counts[footer], &p->counts[footer]));
        p->then[footer] = p->counts[footer];
    }
    return LITRYN_OK;
}

static litryn_result change_plan(planner *p, litryn_table_operation operation)
{
    TRY(planner_init(p));
    TRY(decide(p, operation));
    if (p->out->refusal == LITRYN_TABLE_DONE && operation != LITRYN_TABLE_OUT)
    {
        TRY(write_table(p));
    }
    return p->out->refusal == LITRYN_TABLE_DONE ? finish(p) : LITRYN_OK;
}

/* The cells the selection takes something of, not those whose text one of its ends only touches;
 * the two beside each other where that is all it does. */
static void ends_read(planner *p, size_t first, size_t last)
{
    const litryn_table_form_cell *a = litryn_table_form_at(&p->form, first);
    const litryn_table_form_cell *b = litryn_table_form_at(&p->form, last);
    if (a && b && a < b)
    {
        const bool past = a->held < a->held_end && first >= a->held_end;
        const bool short_of = b->held < b->held_end && last <= b->held;
        const bool beside = past && short_of && a + 1 == b;
        a += past && !beside;
        b -= short_of && !beside;
    }
    p->ends[0] = a;
    p->ends[1] = b;
}

/* Whether the table stands whole as its own option says, or without one. */
static bool written_whole(const planner *p)
{
    static const char off[] = "false";
    const size_t value = litryn_general_option_value(&p->c, p->form.node, "keep-together");
    litryn_syntax_node_info info;
    if (value == LITRYN_SYNTAX_NONE || node(&p->c, value, &info) != LITRYN_OK ||
        info.length != sizeof(off) - 1)
    {
        return true;
    }
    size_t same = 0;
    unsigned char byte = 0;
    while (same < info.length && byte_at(&p->c, info.start + same, &byte) &&
           byte == (unsigned char)off[same])
    {
        ++same;
    }
    return same < info.length;
}

litryn_result litryn_table_edit(litryn_allocator allocator, const litryn_source *source,
                                litryn_source_id id, litryn_u64 revision,
                                const litryn_syntax_tree *syntax,
                                const litryn_authored_result *authored, size_t first, size_t last,
                                litryn_table_operation operation, const litryn_table_keeps *keeps,
                                bool compact, litryn_table_change *out)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_table_change){.refusal = LITRYN_TABLE_NO_CELL, .start = first};
    if (!litryn_allocator_is_valid(allocator) || !source || !syntax || !authored)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    planner p = {.id = id, .authored = authored, .compact = compact, .out = out};
    bool found = false;
    TRY(litryn_general_context_of(source, revision, syntax, &p.c));
    p.c.allocator = allocator;
    p.eol = litryn_form_line_ending(source, revision);
    TRY(litryn_source_change_init(allocator, &out->made));
    litryn_result r =
        litryn_table_read(allocator, source, revision, syntax, first, last, &p.form, &found);
    if (r == LITRYN_OK && found)
    {
        ends_read(&p, first, last);
        p.keeps =
            keeps ? *keeps : (litryn_table_keeps){.whole = written_whole(&p), .otherwise = true};
        p.place = first;
        p.place_end = last;
        out->refusal = refused(&p, operation);
        if (out->refusal == LITRYN_TABLE_DONE)
        {
            p.area = (table_area){.top = SIZE_MAX, .left = SIZE_MAX};
            p.area = p.ends[0] ? area_with(p.area, p.ends[0]) : p.area;
            p.area = p.ends[1] ? area_with(p.area, p.ends[1]) : p.area;
            r = change_plan(&p, operation);
        }
        if (r == LITRYN_ERROR_INVALID_ARGUMENT)
        {
            out->refusal = LITRYN_TABLE_PROBLEM; /* A call to change has a problem of its own. */
            r = LITRYN_OK;
        }
    }
    if (r != LITRYN_OK || out->refusal != LITRYN_TABLE_DONE)
    {
        litryn_vector_clear(&out->made.edits);
    }
    litryn_vector *const owned[] = {&p.fates, &p.gone, &p.added, &p.text, &p.options, &p.spans};
    for (size_t i = 0; i < sizeof(owned) / sizeof(*owned); ++i)
    {
        litryn_vector_destroy(owned[i]);
    }
    litryn_table_form_destroy(&p.form);
    return r;
}

void litryn_table_change_destroy(litryn_table_change *change)
{
    litryn_source_change_destroy(&change->made);
}
