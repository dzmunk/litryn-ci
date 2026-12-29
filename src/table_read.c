#include "table_read.h"
#include "edit_general_internal.h"

#define TRY(call) \
    do \
    { \
        const litryn_result tried = (call); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

/* The most columns a cell is read to cover: a command may have to write a cell for each. */
#define COLUMNS 65535u

/* What stands between two `|`s of a row, from `start`, as far as it is read. */
typedef struct row_part
{
    size_t start;
    size_t call;  /* The `\cell` written in it, LITRYN_SYNTAX_NONE for none, */
    size_t calls; /* and how many there are. */
} row_part;

typedef struct table_reader
{
    general_context c;
    litryn_table_form *form;
} table_reader;

static bool command_is(const general_context *c, size_t id, const char *name)
{
    char spelled[GENERAL_NAME];
    const size_t length = litryn_general_command_name(c, id, spelled);
    return name_is(spelled, length, &name, 1);
}

/* The whole number the value `id` is written as. */
static bool whole_number(const general_context *c, size_t id, size_t *out)
{
    litryn_syntax_node_info info;
    size_t number = 0;
    if (id == LITRYN_SYNTAX_NONE || node(c, id, &info) != LITRYN_OK ||
        info.kind != LITRYN_SYNTAX_INTEGER || !info.length)
    {
        return false;
    }
    for (size_t i = 0; i < info.length; ++i)
    {
        unsigned char digit = 0;
        if (!byte_at(c, info.start + i, &digit) || digit < '0' || digit > '9' ||
            number > (UINT32_MAX - 9u) / 10u)
        {
            return false;
        }
        number = number * 10 + (size_t)(digit - '0');
    }
    *out = number;
    return true;
}

/* How many rows or columns the option `name` of the `\cell` `id` says it covers, 1 without, not
 * more than `most`. */
static size_t covered(table_reader *r, size_t id, const char *name, size_t most)
{
    const size_t value = litryn_general_option_value(&r->c, id, name);
    size_t count = 1;
    if (value != LITRYN_SYNTAX_NONE &&
        (!whole_number(&r->c, value, &count) || !count || count > most))
    {
        r->form->counted = false;
        count = 1;
    }
    return count;
}

/* What the text between `open` and `close` is without the blanks and comments round it. Comments
 * are looked for where one may stand, which most cells have none of: a hyphen begins it, and it
 * ends with its line. */
static void trim(const general_context *c, size_t open, size_t close, size_t *start, size_t *end)
{
    unsigned char b = 0;
    bool line = false;
    *start = skip_blank(c, open, close);
    *start = byte_at(c, *start, &b) && b == '-' ? litryn_general_noted_end(c, open, close) : *start;
    for (*end = close; *end > *start && byte_at(c, *end - 1, &b) && blank(b); --*end)
    {
        line = line || b == '\n' || b == '\r';
    }
    *end = line ? litryn_general_noted_start(c, *end, *start) : *end;
    if (*start == close)
    {
        *start = *end = open;
    }
}

/* The part `p` of the row being read ends at `end`: its cell. */
static litryn_result add_cell(table_reader *r, const row_part *p, size_t end)
{
    const general_context *const c = &r->c;
    litryn_table_form *const form = r->form;
    litryn_table_form_cell cell = {
        .part = p->start, .part_end = end, .row = form->rows.length, .rows = 1, .columns = 1};
    trim(c, p->start, end, &cell.start, &cell.end);
    cell.held = cell.start;
    cell.held_end = cell.end;
    cell.lead = cell.start == cell.end ? cell.start : skip_blank(c, p->start, end);
    if (p->calls)
    {
        litryn_syntax_node_info info;
        scope s;
        TRY(node(c, p->call, &info));
        cell.call = p->calls == 1 && litryn_general_scope_of(c, p->call, &info, &s) &&
                    s.start == cell.start && s.end == cell.end && s.close_start < s.end;
        form->parted = form->parted && cell.call;
        if (cell.call)
        {
            litryn_prose_group group;
            bool found = false;
            cell.literal = s.literal;
            trim(c, s.open_end, s.close_start, &cell.held, &cell.held_end);
            if (s.literal)
            {
                TRY(litryn_general_edit_prose_group(c->source, c->revision, c->syntax, s.open_end,
                                                    &group, &found));
                cell.held = found ? group.text : s.open_end;
                cell.held_end = found ? group.text_end : s.close_start;
            }
        }
        cell.rows = covered(r, p->call, "row-span", SIZE_MAX);
        cell.columns = covered(r, p->call, "span", COLUMNS);
    }
    return litryn_vector_append(&form->cells, &cell, 1);
}

/* The cells of the row whose body `id` is, up to the last `|`; the rest of it is in *p. */
static litryn_result read_parts(table_reader *r, size_t id, row_part *p)
{
    for (size_t child = first_child(&r->c, id); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(&r->c, child))
    {
        litryn_syntax_node_info info;
        TRY(node(&r->c, child, &info));
        if (info.kind == LITRYN_SYNTAX_CELL_SEPARATOR)
        {
            TRY(add_cell(r, p, info.start));
            *p = (row_part){.start = info.start + info.length, .call = LITRYN_SYNTAX_NONE};
        }
        else if (info.kind == LITRYN_SYNTAX_PARAGRAPH ||
                 info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT)
        {
            TRY(read_parts(r, child, p));
        }
        else if (info.kind == LITRYN_SYNTAX_CONSTRUCT && command_is(&r->c, child, "cell"))
        {
            p->call = child;
            ++p->calls;
        }
    }
    return LITRYN_OK;
}

/* The row `s`. One of a literal group is one cell, its brackets no more a part of it than the
 * braces of another are. */
static litryn_result read_row(table_reader *r, const scope *s)
{
    litryn_table_form *const form = r->form;
    litryn_syntax_node_info body;
    TRY(node(&r->c, s->body, &body));
    litryn_table_form_row row = {.start = s->start,
                                 .end = s->end,
                                 .body = body.start,
                                 .body_end = body.start + body.length,
                                 .first = form->cells.length,
                                 .literal = s->literal};
    form->whole = form->whole && s->close_start < s->end;
    if (s->literal)
    {
        litryn_prose_group group = {.text = s->open_end, .text_end = s->close_start};
        bool found = false;
        TRY(litryn_general_edit_prose_group(r->c.source, r->c.revision, r->c.syntax, s->open_end,
                                            &group, &found));
        const litryn_table_form_cell cell = {.part = s->open_end,
                                             .part_end = s->close_start,
                                             .lead = group.text,
                                             .start = group.text,
                                             .end = group.text_end,
                                             .held = group.text,
                                             .held_end = group.text_end,
                                             .row = form->rows.length,
                                             .rows = 1,
                                             .columns = 1,
                                             .literal = true};
        TRY(litryn_vector_append(&form->cells, &cell, 1));
    }
    else
    {
        row_part part = {.start = s->open_end, .call = LITRYN_SYNTAX_NONE};
        TRY(read_parts(r, s->body, &part));
        TRY(add_cell(r, &part, s->close_start));
    }
    row.count = form->cells.length - row.first;
    return litryn_vector_append(&form->rows, &row, 1);
}

/* The rows of the body `id`, whatever else stands among them. */
static litryn_result read_rows(table_reader *r, size_t id)
{
    for (size_t child = first_child(&r->c, id); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(&r->c, child))
    {
        litryn_syntax_node_info info;
        scope s = {0};
        TRY(node(&r->c, child, &info));
        if (info.kind == LITRYN_SYNTAX_PARAGRAPH || info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT)
        {
            TRY(read_rows(r, child));
        }
        else if (litryn_general_scope_of(&r->c, child, &info, &s) && s.kind == SCOPE_ROW)
        {
            TRY(read_row(r, &s));
        }
        else if (info.kind != LITRYN_SYNTAX_TOKEN && info.kind != LITRYN_SYNTAX_TRIVIA &&
                 info.kind != LITRYN_SYNTAX_COMMENT && info.kind != LITRYN_SYNTAX_BLANK_LINE &&
                 info.kind != LITRYN_SYNTAX_SOFT_NEWLINE)
        {
            r->form->alone = r->form->alone && info.kind == LITRYN_SYNTAX_CONSTRUCT && s.caption;
        }
    }
    return LITRYN_OK;
}

/* The cell `k` goes on into the row after `row`. */
static litryn_result goes_on(const litryn_table_form_cell *cells, size_t k, size_t row,
                             litryn_vector *below)
{
    return cells[k].row + cells[k].rows > row + 1 ? litryn_vector_append(below, &k, 1) : LITRYN_OK;
}

/* Each cell's first column: the first of its row that no cell of a row above goes on into. `over`
 * holds those cells by column, and by turns those that go on into the next row. */
static litryn_result place_cells(litryn_table_form *form, litryn_vector over[2])
{
    litryn_table_form_cell *const cells = form->cells.data;
    litryn_table_form_row *const rows = form->rows.data;
    for (size_t r = 0; r < form->rows.length; ++r)
    {
        const litryn_vector *const above = &over[r % 2];
        litryn_vector *const below = &over[(r + 1) % 2];
        const size_t *const from_above = above->data;
        size_t column = 0;
        size_t a = 0;
        litryn_vector_clear(below);
        for (size_t k = rows[r].first; k <= rows[r].first + rows[r].count; ++k)
        {
            const bool last = k == rows[r].first + rows[r].count;
            for (; a < above->length && (last || cells[from_above[a]].column <= column); ++a)
            {
                const litryn_table_form_cell *const from = &cells[from_above[a]];
                form->even = form->even && from->column == column;
                column =
                    from->column + from->columns > column ? from->column + from->columns : column;
                TRY(goes_on(cells, from_above[a], r, below));
            }
            if (!last)
            {
                cells[k].column = column;
                column += cells[k].columns;
                TRY(goes_on(cells, k, r, below));
            }
        }
        rows[r].columns = column;
        form->even = form->even && (!r || column == form->columns);
        form->columns = column > form->columns ? column : form->columns;
    }
    for (size_t k = 0; k < form->cells.length; ++k)
    {
        const size_t left = form->rows.length - cells[k].row;
        form->even = form->even && cells[k].rows <= left;
        cells[k].rows = cells[k].rows < left ? cells[k].rows : left;
    }
    return LITRYN_OK;
}

/* The innermost table round both places: its scope, `node` LITRYN_SYNTAX_NONE for none. What a
 * place in a table stands in holds it with a byte on each side. */
static litryn_result table_round(const general_context *c, size_t first, size_t last, scope *out)
{
    size_t id = litryn_syntax_tree_root(c->syntax);
    out->node = LITRYN_SYNTAX_NONE;
    while ((id = child_reaching(c, id, last + 1)) != LITRYN_SYNTAX_NONE)
    {
        litryn_syntax_node_info info;
        scope s;
        TRY(node(c, id, &info));
        if (info.start >= first)
        {
            break;
        }
        if (litryn_general_scope_of(c, id, &info, &s) && s.kind == SCOPE_TABLE && !s.literal &&
            s.open_end <= first && last <= s.close_start)
        {
            *out = s;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_table_round(const litryn_source *source, litryn_u64 revision,
                                 const litryn_syntax_tree *syntax, size_t first, size_t last,
                                 size_t *node)
{
    if (!source || !syntax || !node || first > last || last > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    general_context c;
    scope table;
    TRY(litryn_general_context_of(source, revision, syntax, &c));
    TRY(table_round(&c, first, last, &table));
    *node = table.node;
    return LITRYN_OK;
}

litryn_result litryn_table_read(litryn_allocator allocator, const litryn_source *source,
                                litryn_u64 revision, const litryn_syntax_tree *syntax, size_t first,
                                size_t last, litryn_table_form *out, bool *found)
{
    if (!out || !found)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_table_form){.counted = true, .even = true, .parted = true};
    *found = false;
    if (!source || !syntax || first > last || last > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    table_reader reader = {.form = out};
    scope table;
    TRY(litryn_general_context_of(source, revision, syntax, &reader.c));
    TRY(table_round(&reader.c, first, last, &table));
    if (table.node == LITRYN_SYNTAX_NONE)
    {
        return LITRYN_OK;
    }
    *found = true;
    out->node = table.node;
    out->start = table.start;
    out->end = table.end;
    out->open = table.open_end;
    out->close = table.close_start;
    out->whole = out->alone = table.close_start < table.end;
    TRY(litryn_vector_init(&out->rows, allocator, sizeof(litryn_table_form_row),
                           _Alignof(litryn_table_form_row)));
    TRY(litryn_vector_init(&out->cells, allocator, sizeof(litryn_table_form_cell),
                           _Alignof(litryn_table_form_cell)));
    TRY(read_rows(&reader, table.body));
    out->whole = out->whole && out->rows.length;
    litryn_vector over[2] = {{0}, {0}};
    litryn_result r = litryn_vector_init(&over[0], allocator, sizeof(size_t), _Alignof(size_t));
    r = r == LITRYN_OK ? litryn_vector_init(&over[1], allocator, sizeof(size_t), _Alignof(size_t))
                       : r;
    r = r == LITRYN_OK ? place_cells(out, over) : r;
    litryn_vector_destroy(&over[0]);
    litryn_vector_destroy(&over[1]);
    return r;
}

void litryn_table_form_destroy(litryn_table_form *form)
{
    litryn_vector_destroy(&form->rows);
    litryn_vector_destroy(&form->cells);
    *form = (litryn_table_form){0};
}

const litryn_table_form_cell *litryn_table_form_at(const litryn_table_form *form, size_t at)
{
    const litryn_table_form_cell *const cells = form->cells.data;
    size_t low = 0;
    size_t high = form->cells.length;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        if (cells[mid].part <= at)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return low && at <= cells[low - 1].part_end ? &cells[low - 1] : NULL;
}

litryn_result litryn_table_count(const litryn_source *source, litryn_u64 revision,
                                 const litryn_syntax_tree *syntax, size_t node, const char *name,
                                 size_t *out)
{
    general_context c;
    TRY(litryn_general_context_of(source, revision, syntax, &c));
    const size_t value = litryn_general_option_value(&c, node, name);
    *out = 0;
    if (value != LITRYN_SYNTAX_NONE && !whole_number(&c, value, out))
    {
        *out = SIZE_MAX;
    }
    return LITRYN_OK;
}
