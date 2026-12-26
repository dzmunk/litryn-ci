#include "table_edit.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        const litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
        { \
            return s_; \
        } \
    } while (0)

enum
{
    COLUMNS = 64,  /* A table's columns at most (LANGUAGE §8). */
    ROW_SPAN = 255 /* A cell's rows at most. */
};

/* One cell of a row as written. */
typedef struct cell
{
    size_t part_start, part_end; /* Between the `|`s or braces round it. */
    size_t start, end;           /* Its text without the space round it: a written cell's call. */
    size_t held_start, held_end; /* What it holds, without the space round it. */
    litryn_authored_handle call; /* A written cell's \cell, else null. */
    unsigned span, rows;         /* The columns and rows it covers. */
    unsigned column;             /* The first of them. */
    size_t row;                  /* The row it is written in. */
} cell;

typedef struct table_reading
{
    const litryn_authored_result *authored;
    litryn_vector text;     /* The table's bytes. */
    size_t text_start;      /* Where they start in the source. */
    litryn_vector cells;    /* cell, in source order. */
    litryn_vector row_ends; /* size_t: per row, the index past its last cell. */
} table_reading;

static bool blank(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* The source byte `at` of the table's bytes. */
static unsigned char byte_at(const table_reading *t, size_t at)
{
    return ((const unsigned char *)t->text.data)[at - t->text_start];
}

static bool inside(const table_reading *t, size_t start, size_t end)
{
    return start >= t->text_start && start <= end && end <= t->text_start + t->text.length;
}

/* The node's first origin with `role`, in this file; none when it has no such origin. */
static litryn_result origin_of(const litryn_authored_result *authored, litryn_authored_handle node,
                               litryn_authored_origin_role role, litryn_authored_origin *out,
                               bool *found)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(authored, node, &n));
    *found = false;
    for (size_t i = 0; i < n.origin_count && !*found; ++i)
    {
        TRY(litryn_authored_result_origin(authored, node, i, out));
        *found = out->role == role;
    }
    return *found && out->source_entry ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
}

static litryn_result core_of(const litryn_authored_result *authored, litryn_authored_handle node,
                             litryn_authored_core_form *out)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(authored, node, &n));
    litryn_authored_construct_info c = {0};
    if (n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        TRY(litryn_authored_result_construct(authored, node, &c));
    }
    *out = c.core_form;
    return LITRYN_OK;
}

/* A call's trailing Content: a table's rows, a row's cells, a cell's text. */
static litryn_result content_of(const litryn_authored_result *authored, litryn_authored_handle call,
                                litryn_authored_handle *out)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(authored, call, &n));
    *out = litryn_authored_handle_null();
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(authored, call, i, &e));
        if (e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            *out = e.target;
        }
    }
    return litryn_authored_handle_is_valid(*out) ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The innermost \table holding bytes `first` to `last`, found by walking down only through nodes
 * whose bytes hold them. */
static litryn_result find_table(litryn_allocator allocator, const litryn_authored_result *authored,
                                size_t first, size_t last, litryn_authored_handle *out)
{
    litryn_vector stack;
    TRY(litryn_vector_init(&stack, allocator, sizeof(litryn_authored_handle),
                           _Alignof(litryn_authored_handle)));
    const litryn_authored_handle root = litryn_authored_result_root(authored);
    litryn_result r = litryn_vector_append(&stack, &root, 1);
    *out = litryn_authored_handle_null();
    while (r == LITRYN_OK && stack.length)
    {
        const litryn_authored_handle node = ((litryn_authored_handle *)stack.data)[--stack.length];
        litryn_authored_node_info n;
        litryn_authored_origin whole = {0};
        bool found = false;
        r = litryn_authored_result_node(authored, node, &n);
        if (r == LITRYN_OK)
        {
            /* Another file's bytes are not this source's. */
            r = origin_of(authored, node, LITRYN_AUTHORED_ORIGIN_WHOLE, &whole, &found);
            r = r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
        }
        if (r != LITRYN_OK || !found || whole.source_entry || first < whole.start ||
            last > whole.start + whole.length)
        {
            continue;
        }
        litryn_authored_core_form core = LITRYN_AUTHORED_CORE_NONE;
        r = core_of(authored, node, &core);
        *out = r == LITRYN_OK && core == LITRYN_AUTHORED_CORE_TABLE ? node : *out;
        for (size_t i = 0; r == LITRYN_OK && i < n.entry_count + n.child_count; ++i)
        {
            litryn_authored_handle next;
            if (i < n.entry_count)
            {
                litryn_authored_entry e;
                r = litryn_authored_result_entry(authored, node, i, &e);
                next = e.target;
            }
            else
            {
                r = litryn_authored_result_child(authored, node, i - n.entry_count, &next);
            }
            r = r == LITRYN_OK ? litryn_vector_append(&stack, &next, 1) : r;
        }
    }
    litryn_vector_destroy(&stack);
    return r == LITRYN_OK && !litryn_authored_handle_is_valid(*out) ? LITRYN_ERROR_INVALID_ARGUMENT
                                                                    : r;
}

/* The bytes `start` to `end` without the space round them; none left, the point after the first
 * byte, so a call written there stands apart from the `|` before it. */
static void trim(const table_reading *t, size_t start, size_t end, size_t *a, size_t *b)
{
    *a = start;
    *b = end;
    while (*a < *b && blank(byte_at(t, *a)))
    {
        ++*a;
    }
    while (*b > *a && blank(byte_at(t, *b - 1)))
    {
        --*b;
    }
    if (*a == *b)
    {
        *a = *b = start < end ? start + 1 : start;
    }
}

/* A written cell's `span:` and `row-span:`, each a whole number as written. */
static litryn_result cell_spans(const table_reading *t, litryn_authored_handle call, cell *c)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(t->authored, call, &n));
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        litryn_authored_node_info binding;
        TRY(litryn_authored_result_entry(t->authored, call, i, &e));
        TRY(litryn_authored_result_node(t->authored, e.target, &binding));
        litryn_authored_origin name;
        bool named = false;
        if (e.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT && binding.kind == LITRYN_AUTHORED_BINDING)
        {
            TRY(origin_of(t->authored, e.target, LITRYN_AUTHORED_ORIGIN_NAME, &name, &named));
        }
        if (!named || !inside(t, name.start, name.start + name.length))
        {
            continue;
        }
        const unsigned char *key =
            (const unsigned char *)t->text.data + (name.start - t->text_start);
        const bool columns = name.length == 4 && !memcmp(key, "span", 4);
        if (!columns && !(name.length == 8 && !memcmp(key, "row-span", 8)))
        {
            continue;
        }
        litryn_authored_entry value;
        litryn_authored_node_info number;
        litryn_authored_origin digits;
        bool found = false;
        if (binding.entry_count != 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_authored_result_entry(t->authored, e.target, 0, &value));
        TRY(litryn_authored_result_node(t->authored, value.target, &number));
        TRY(origin_of(t->authored, value.target, LITRYN_AUTHORED_ORIGIN_WHOLE, &digits, &found));
        unsigned spelled = 0;
        for (size_t k = 0; found && k < digits.length && k < 4; ++k)
        {
            const unsigned char d = byte_at(t, digits.start + k);
            found = d >= '0' && d <= '9';
            spelled = spelled * 10 + (unsigned)(d - '0');
        }
        if (number.kind != LITRYN_AUTHORED_NUMBER_LITERAL || !found || !digits.length ||
            digits.length > 3 || !inside(t, digits.start, digits.start + digits.length) ||
            !spelled || spelled > (columns ? COLUMNS : ROW_SPAN))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A span not written as a whole number. */
        }
        *(columns ? &c->span : &c->rows) = spelled;
    }
    return LITRYN_OK;
}

/* The \cell a part of a row holds, directly or in its paragraph; two refuse. */
static litryn_result part_call(const table_reading *t, litryn_authored_handle node,
                               litryn_authored_handle *call)
{
    litryn_authored_node_info n;
    litryn_authored_core_form core;
    TRY(litryn_authored_result_node(t->authored, node, &n));
    TRY(core_of(t->authored, node, &core));
    if (core == LITRYN_AUTHORED_CORE_CELL)
    {
        if (litryn_authored_handle_is_valid(*call))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *call = node;
        return LITRYN_OK;
    }
    for (size_t i = 0; n.kind == LITRYN_AUTHORED_PARAGRAPH && i < n.child_count; ++i)
    {
        litryn_authored_handle child;
        TRY(litryn_authored_result_child(t->authored, node, i, &child));
        TRY(part_call(t, child, call));
    }
    return LITRYN_OK;
}

/* One part of a row, `start` to `end`: a written cell alone in it, or text. */
static litryn_result add_cell(table_reading *t, size_t start, size_t end,
                              litryn_authored_handle call, size_t row)
{
    if (!inside(t, start, end))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    cell c = {.part_start = start, .part_end = end, .call = call, .span = 1, .rows = 1, .row = row};
    trim(t, start, end, &c.start, &c.end);
    c.held_start = c.start;
    c.held_end = c.end;
    if (litryn_authored_handle_is_valid(call))
    {
        litryn_authored_origin whole, body;
        litryn_authored_handle content;
        bool found = false, bodied = false;
        TRY(origin_of(t->authored, call, LITRYN_AUTHORED_ORIGIN_WHOLE, &whole, &found));
        TRY(content_of(t->authored, call, &content));
        TRY(origin_of(t->authored, content, LITRYN_AUTHORED_ORIGIN_BODY, &body, &bodied));
        if (!found || !bodied || whole.start != c.start || whole.start + whole.length != c.end ||
            !inside(t, body.start, body.start + body.length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Text beside a written cell. */
        }
        trim(t, body.start, body.start + body.length, &c.held_start, &c.held_end);
        if (c.held_start == c.held_end)
        {
            c.held_start = c.held_end = body.start; /* An empty body: inside its braces. */
        }
        TRY(cell_spans(t, call, &c));
    }
    return litryn_vector_append(&t->cells, &c, 1);
}

/* A row's cells, one per `|`-separated part of its body. */
static litryn_result read_row(table_reading *t, litryn_authored_handle row)
{
    litryn_authored_handle content;
    litryn_authored_origin body;
    litryn_authored_node_info n;
    bool found = false;
    TRY(content_of(t->authored, row, &content));
    TRY(origin_of(t->authored, content, LITRYN_AUTHORED_ORIGIN_BODY, &body, &found));
    TRY(litryn_authored_result_node(t->authored, content, &n));
    if (!found)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t index = t->row_ends.length;
    size_t part = body.start;
    litryn_authored_handle call = litryn_authored_handle_null();
    for (size_t i = 0; i < n.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info c;
        TRY(litryn_authored_result_child(t->authored, content, i, &child));
        TRY(litryn_authored_result_node(t->authored, child, &c));
        if (c.kind != LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            TRY(part_call(t, child, &call));
            continue;
        }
        litryn_authored_origin bar;
        TRY(origin_of(t->authored, child, LITRYN_AUTHORED_ORIGIN_WHOLE, &bar, &found));
        if (!found || bar.start < part)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(add_cell(t, part, bar.start, call, index));
        part = bar.start + bar.length;
        call = litryn_authored_handle_null();
    }
    TRY(add_cell(t, part, body.start + body.length, call, index));
    return litryn_vector_append(&t->row_ends, &t->cells.length, 1);
}

/* The table's rows, alone on their lines or in a paragraph, its caption passed over. */
static litryn_result read_rows(table_reading *t, litryn_authored_handle node)
{
    litryn_authored_node_info n;
    litryn_authored_core_form core;
    TRY(litryn_authored_result_node(t->authored, node, &n));
    TRY(core_of(t->authored, node, &core));
    if (core == LITRYN_AUTHORED_CORE_ROW)
    {
        return read_row(t, node);
    }
    if (n.kind == LITRYN_AUTHORED_PARAGRAPH || n.kind == LITRYN_AUTHORED_CONTENT)
    {
        for (size_t i = 0; i < n.child_count; ++i)
        {
            litryn_authored_handle child;
            TRY(litryn_authored_result_child(t->authored, node, i, &child));
            TRY(read_rows(t, child));
        }
        return LITRYN_OK;
    }
    return n.kind == LITRYN_AUTHORED_TEXT || n.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR ||
                   core == LITRYN_AUTHORED_CORE_CAPTION
               ? LITRYN_OK
               : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Each cell's first column: the first of its row no cell of an earlier row spans into, every
 * row as wide, spans counted (LANGUAGE §8). */
static litryn_result place(table_reading *t)
{
    unsigned remaining[COLUMNS] = {0};
    unsigned width = 0;
    cell *cells = t->cells.data;
    const size_t *ends = t->row_ends.data;
    for (size_t row = 0, k = 0; row < t->row_ends.length; ++row)
    {
        unsigned taken[COLUMNS] = {0};
        unsigned column = 0;
        for (; k < ends[row]; ++k)
        {
            while (column < COLUMNS && remaining[column])
            {
                ++column;
            }
            for (unsigned j = 0; j < cells[k].span; ++j)
            {
                if (column + j >= COLUMNS || remaining[column + j])
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                taken[column + j] = cells[k].rows;
            }
            cells[k].column = column;
            column += cells[k].span;
        }
        while (column < COLUMNS && remaining[column])
        {
            ++column;
        }
        if (row && column != width)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        width = column;
        for (unsigned c = 0; c < COLUMNS; ++c)
        {
            remaining[c] = remaining[c] ? remaining[c] - 1 : taken[c] ? taken[c] - 1 : 0;
        }
    }
    return LITRYN_OK;
}

typedef struct rectangle
{
    size_t top, bottom;   /* Rows, inclusive. */
    unsigned left, right; /* Columns, inclusive. */
} rectangle;

static bool overlaps(const cell *c, const rectangle *r)
{
    return c->row <= r->bottom && c->row + c->rows - 1 >= r->top && c->column <= r->right &&
           c->column + c->span - 1 >= r->left;
}

static bool within(const cell *c, const rectangle *r)
{
    return c->row >= r->top && c->row + c->rows - 1 <= r->bottom && c->column >= r->left &&
           c->column + c->span - 1 <= r->right;
}

static void cover(rectangle *r, const cell *c)
{
    r->top = c->row < r->top ? c->row : r->top;
    r->bottom = c->row + c->rows - 1 > r->bottom ? c->row + c->rows - 1 : r->bottom;
    r->left = c->column < r->left ? c->column : r->left;
    r->right = c->column + c->span - 1 > r->right ? c->column + c->span - 1 : r->right;
}

/* Whether the bytes hold a comment, or a `--` read as one: a line comment would swallow what is
 * written after it. Quoted strings are passed over. */
static bool commented(const table_reading *t, size_t start, size_t end)
{
    bool quoted = false, escaped = false;
    for (size_t i = start; i < end; ++i)
    {
        const unsigned char c = byte_at(t, i);
        if (quoted)
        {
            quoted = escaped || c != '"';
            escaped = !escaped && c == '\\';
        }
        else if (c == '"')
        {
            quoted = true;
        }
        else if (c == '-' && i + 1 < end && byte_at(t, i + 1) == '-')
        {
            return true;
        }
    }
    return false;
}

/* The edit's bytes, written from `cursor` on: the source's kept, the new written. */
typedef struct writer
{
    const table_reading *t;
    litryn_vector *out;
    size_t cursor;
} writer;

static litryn_result keep_to(writer *w, size_t at)
{
    const size_t from = w->cursor;
    w->cursor = at > from ? at : from;
    return at > from
               ? litryn_vector_append(
                     w->out, (const unsigned char *)w->t->text.data + (from - w->t->text_start),
                     at - from)
               : LITRYN_OK;
}

static litryn_result drop_to(writer *w, size_t at)
{
    if (at > w->cursor && commented(w->t, w->cursor, at))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    w->cursor = at > w->cursor ? at : w->cursor;
    return LITRYN_OK;
}

static litryn_result write(writer *w, const void *bytes, size_t length)
{
    return length ? litryn_vector_append(w->out, bytes, length) : LITRYN_OK;
}

/* What the joined cells hold after the top-left cell's own, in reading order, a blank line
 * apart. */
static litryn_result write_held(writer *w, const rectangle *r, const cell *top, const char *eol)
{
    const cell *cells = w->t->cells.data;
    bool any = top->held_start < top->held_end;
    for (size_t k = 0; k < w->t->cells.length; ++k)
    {
        const cell *c = &cells[k];
        if (c == top || !within(c, r) || c->held_start == c->held_end)
        {
            continue;
        }
        if (any)
        {
            TRY(write(w, eol, strlen(eol)));
            TRY(write(w, eol, strlen(eol)));
        }
        any = true;
        TRY(write(w, (const unsigned char *)w->t->text.data + (c->held_start - w->t->text_start),
                  c->held_end - c->held_start));
    }
    return LITRYN_OK;
}

/* The joined cell's `span` and `row-span`, written as a number each. */
static void spelled(unsigned value, char out[4])
{
    char digits[4];
    size_t n = 0;
    do
    {
        digits[n++] = (char)('0' + value % 10);
        value /= 10;
    } while (value && n < 3);
    for (size_t i = 0; i < n; ++i)
    {
        out[i] = digits[n - 1 - i];
    }
    out[n] = 0;
}

static litryn_result join(table_reading *t, litryn_allocator allocator, const litryn_source *source,
                          litryn_source_id id, litryn_u64 revision, size_t first, size_t last,
                          bool compact, litryn_vector *bytes, litryn_vector *options,
                          litryn_source_edit *out)
{
    const cell *cells = t->cells.data;
    const size_t *ends = t->row_ends.data;
    const cell *a = NULL, *b = NULL;
    for (size_t k = 0; k < t->cells.length; ++k)
    {
        a = !a && cells[k].part_start <= first && first <= cells[k].part_end ? &cells[k] : a;
        b = !b && cells[k].part_start <= last && last <= cells[k].part_end ? &cells[k] : b;
    }
    if (!a || !b)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Bytes in no cell of the table. */
    }
    /* The smallest rectangle holding both cells and every cell spanning into it. */
    rectangle r = {a->row, a->row + a->rows - 1, a->column, a->column + a->span - 1};
    cover(&r, b);
    for (bool grown = true; grown;)
    {
        grown = false;
        for (size_t k = 0; k < t->cells.length; ++k)
        {
            if (overlaps(&cells[k], &r) && !within(&cells[k], &r))
            {
                cover(&r, &cells[k]);
                grown = true;
            }
        }
    }
    const cell *top = NULL;
    size_t joined = 0;
    for (size_t k = 0; k < t->cells.length; ++k)
    {
        joined += within(&cells[k], &r);
        top = cells[k].row == r.top && cells[k].column == r.left ? &cells[k] : top;
    }
    if (!top || joined < 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* One cell: nothing to join. */
    }
    /* Each row below the first keeps a cell of its own. */
    for (size_t row = r.top + 1; row <= r.bottom; ++row)
    {
        bool kept = false;
        for (size_t k = row ? ends[row - 1] : 0; k < ends[row]; ++k)
        {
            kept |= !within(&cells[k], &r);
        }
        if (!kept)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const unsigned width = r.right - r.left + 1;
    const size_t height = r.bottom - r.top + 1;
    char columns[4], rows[4];
    spelled(width, columns);
    spelled((unsigned)height, rows);
    const char *eol = "\n";
    for (size_t i = 0; i + 1 < t->text.length; ++i)
    {
        eol = ((const unsigned char *)t->text.data)[i] == '\r' &&
                      ((const unsigned char *)t->text.data)[i + 1] == '\n'
                  ? "\r\n"
                  : eol;
    }
    writer w = {.t = t, .out = bytes};
    size_t lo = 0; /* Where the edit starts. */
    if (commented(t, top->held_start, top->held_end))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* What is written after it would be its comment. */
    }
    if (litryn_authored_handle_is_valid(top->call))
    {
        /* A written cell takes the spans among its own options. */
        const litryn_option_change spans[] = {
            {.name = "span",
             .spelling = width > 1 ? (const unsigned char *)columns : NULL,
             .length = width > 1 ? strlen(columns) : 0},
            {.name = "row-span",
             .spelling = height > 1 ? (const unsigned char *)rows : NULL,
             .length = height > 1 ? strlen(rows) : 0}};
        litryn_source_edit list;
        TRY(litryn_options_plan(allocator, source, id, revision, t->authored, top->call, NULL,
                                spans, 2, options, &list, compact));
        if (!list.delete_length && !list.insert_length)
        {
            list.start = top->held_end; /* Its spans already as joined. */
        }
        lo = w.cursor = list.start;
        TRY(write(&w, list.insert, list.insert_length));
        w.cursor = list.start + list.delete_length;
        TRY(keep_to(&w, top->held_end));
        TRY(write_held(&w, &r, top, eol));
    }
    else
    {
        /* Text becomes the one \cell holding it and what joins it. */
        const char *colon = compact ? ":" : ": ";
        const char *comma = compact ? "," : ", ";
        const char *parts[] = {"\\cell(",
                               width > 1 ? "span" : "",
                               width > 1 ? colon : "",
                               width > 1 ? columns : "",
                               width > 1 && height > 1 ? comma : "",
                               height > 1 ? "row-span" : "",
                               height > 1 ? colon : "",
                               height > 1 ? rows : "",
                               "){"};
        lo = w.cursor = top->start;
        for (size_t i = 0; i < sizeof(parts) / sizeof(*parts); ++i)
        {
            TRY(write(&w, parts[i], strlen(parts[i])));
        }
        TRY(keep_to(&w, top->held_end));
        TRY(write_held(&w, &r, top, eol));
        TRY(write(&w, "}", 1));
    }
    /* The others go, each row's run with the `|`s between them and the one before it, or, first
     * in its row, the one after it. */
    for (size_t row = r.top; row <= r.bottom; ++row)
    {
        size_t from = SIZE_MAX, to = 0;
        for (size_t k = row ? ends[row - 1] : 0; k < ends[row]; ++k)
        {
            if (within(&cells[k], &r) && &cells[k] != top)
            {
                from = from == SIZE_MAX ? k : from;
                to = k;
            }
        }
        if (from == SIZE_MAX)
        {
            continue;
        }
        const size_t row_start = row ? ends[row - 1] : 0;
        if (from > row_start)
        {
            /* An empty cell last goes up to its `|`'s end, keeping the space after it. */
            const cell *last_gone = &cells[to];
            TRY(keep_to(&w, cells[from - 1].end));
            TRY(drop_to(&w, last_gone->start == last_gone->end ? last_gone->part_start
                                                               : last_gone->end));
        }
        else
        {
            TRY(keep_to(&w, cells[from].start));
            TRY(drop_to(&w, cells[to + 1].start));
        }
    }
    *out = (litryn_source_edit){.start = lo,
                                .delete_length = w.cursor - lo,
                                .insert = bytes->length ? bytes->data : NULL,
                                .insert_length = bytes->length};
    return LITRYN_OK;
}

litryn_result litryn_table_join_plan(litryn_allocator allocator, const litryn_source *source,
                                     litryn_source_id id, litryn_u64 revision,
                                     const litryn_authored_result *authored, size_t first,
                                     size_t last, bool compact, litryn_vector *bytes,
                                     litryn_source_edit *out)
{
    if (!litryn_allocator_is_valid(allocator) || !source || !authored || !bytes || !out ||
        bytes->element_size != 1 || revision != litryn_source_revision(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_authored_result_validate_source(authored, 0, id, source));
    table_reading t = {.authored = authored};
    litryn_vector options = {0};
    litryn_authored_handle table;
    litryn_authored_origin whole;
    litryn_authored_node_info n;
    bool found = false;
    litryn_result r = find_table(allocator, authored, first < last ? first : last,
                                 first < last ? last : first, &table);
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_node(authored, table, &n);
    }
    if (r == LITRYN_OK)
    {
        r = origin_of(authored, table, LITRYN_AUTHORED_ORIGIN_WHOLE, &whole, &found);
    }
    if (r == LITRYN_OK &&
        (!found ||
         n.flags & (LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE |
                    LITRYN_AUTHORED_NODE_HAS_ISSUES | LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT; /* A table with issues. */
    }
    litryn_vector *vectors[] = {&t.text, &options};
    for (size_t i = 0; r == LITRYN_OK && i < 2; ++i)
    {
        r = litryn_vector_init(vectors[i], allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&t.cells, allocator, sizeof(cell), _Alignof(cell));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&t.row_ends, allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&t.text, whole.length);
    }
    if (r == LITRYN_OK)
    {
        t.text_start = whole.start;
        t.text.length = whole.length;
        r = whole.length
                ? litryn_source_copy(source, revision, whole.start, whole.length, t.text.data)
                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_handle rows = litryn_authored_handle_null();
    if (r == LITRYN_OK)
    {
        r = content_of(authored, table, &rows);
    }
    if (r == LITRYN_OK)
    {
        r = read_rows(&t, rows);
    }
    if (r == LITRYN_OK)
    {
        r = t.row_ends.length ? place(&t) : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t mark = bytes->length;
    if (r == LITRYN_OK)
    {
        r = join(&t, allocator, source, id, revision, first, last, compact, bytes, &options, out);
    }
    if (r == LITRYN_OK)
    {
        /* The edit's bytes are those written after what the vector held. */
        out->insert = bytes->length > mark ? (const unsigned char *)bytes->data + mark : NULL;
        out->insert_length = bytes->length - mark;
    }
    else
    {
        bytes->length = mark < bytes->length ? mark : bytes->length;
    }
    litryn_vector *owned[] = {&t.text, &options, &t.cells, &t.row_ends};
    for (size_t i = 0; i < sizeof(owned) / sizeof(*owned); ++i)
    {
        litryn_vector_destroy(owned[i]);
    }
    return r;
}
