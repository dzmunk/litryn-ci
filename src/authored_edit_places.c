/* The calls, bodies, cells and children of a flow a source position stands in. */
#include "authored_edit.h"
#include "authored_edit_context.h"
#include "edit_general.h"
#include "syntax_internal.h"

/* The child `index` of `body`, and its whole origin. */
static litryn_result child_at(const litryn_authored_result *result, litryn_authored_handle body,
                              size_t index, litryn_authored_handle *child,
                              litryn_authored_origin *origin,
                              litryn_authored_edit_measurement *work)
{
    litryn_result status = litryn_authored_result_child(result, body, index, child);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_node_whole(result, *child, origin);
    }
    work->authored_records_inspected += 2;
    return status;
}

/* The last child of the session's file starting at or before `at`, or null.
 * In a book, the root children are in reading order. An included file's
 * offsets start over, so compare only positions in our file. Skipping
 * from the middle to the right discards the skipped range either way. */
static litryn_result child_before(const litryn_authored_result *result,
                                  litryn_authored_handle owner, size_t count, size_t at,
                                  litryn_authored_handle *out, size_t *index,
                                  litryn_authored_origin *whole,
                                  litryn_authored_edit_measurement *work)
{
    *out = litryn_authored_handle_null();
    *whole = (litryn_authored_origin){0};
    size_t low = 0;
    size_t high = count;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        size_t next = mid;
        litryn_authored_handle child;
        litryn_authored_origin here;
        do
        {
            litryn_result r = child_at(result, owner, next++, &child, &here, work);
            if (r != LITRYN_OK)
            {
                return r;
            }
        } while (here.source_entry && next < high);
        if (!here.source_entry && here.start <= at)
        {
            *out = child;
            *index = next - 1;
            *whole = here;
            low = next;
        }
        else
        {
            high = mid;
        }
    }
    return LITRYN_OK;
}

/* The cell holding source position `at`: the innermost written cell or bare-cell row containing
 * it, with, for a row, how many of its `|` stand before `at`, or the table's `caption`; none
 * outside every table. */
typedef struct cell_place
{
    litryn_authored_handle owner;
    size_t part;
    bool table;
    bool caption;
} cell_place;

static bool strictly_inside(litryn_authored_origin o, size_t at)
{
    return !o.source_entry && o.start < at && at - o.start < o.length;
}

typedef struct inner_place
{
    litryn_authored_handle node;
    bool body;
} inner_place;

/* Follow the actual child or entry holding this position, including a text in
 * an option or a record field. Only a trailing Content argument is a call's body. */
static litryn_result inner_at(const litryn_authored_result *result, litryn_authored_handle node,
                              const litryn_authored_node_info *info, size_t at, inner_place *out,
                              litryn_authored_edit_measurement *work)
{
    *out = (inner_place){.node = litryn_authored_handle_null()};
    size_t index;
    litryn_authored_handle child;
    litryn_authored_origin whole;
    litryn_result r =
        child_before(result, node, info->child_count, at, &child, &index, &whole, work);
    if (r == LITRYN_OK && litryn_authored_handle_is_valid(child) && strictly_inside(whole, at))
    {
        out->node = child;
        return LITRYN_OK;
    }
    for (size_t i = 0; r == LITRYN_OK && i < info->entry_count; ++i)
    {
        litryn_authored_entry entry;
        r = litryn_authored_result_entry(result, node, i, &entry);
        r = r == LITRYN_OK ? litryn_edit_node_whole(result, entry.target, &whole) : r;
        if (r == LITRYN_OK && strictly_inside(whole, at))
        {
            out->node = entry.target;
            out->body = info->kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
                        entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT;
            return LITRYN_OK;
        }
    }
    return r;
}

litryn_result litryn_edit_content_at(const litryn_authored_result *result, size_t at,
                                     litryn_authored_handle *out)
{
    if (!result || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_handle node;
    litryn_result r = litryn_authored_result_root_content(result, &node);
    while (r == LITRYN_OK && litryn_authored_handle_is_valid(node))
    {
        litryn_authored_node_info info;
        r = litryn_authored_result_node(result, node, &info);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (info.kind == LITRYN_AUTHORED_CONTENT)
        {
            *out = node;
        }
        inner_place inner;
        r = inner_at(result, node, &info, at, &inner, &work);
        node = inner.node;
    }
    return r;
}

litryn_result litryn_edit_call_at(const litryn_authored_result *result, size_t start,
                                  litryn_authored_handle *out)
{
    if (!result || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = litryn_authored_handle_null();
    litryn_authored_edit_measurement work = {0};
    litryn_authored_handle node;
    litryn_result r = litryn_authored_result_root_content(result, &node);
    while (r == LITRYN_OK && litryn_authored_handle_is_valid(node))
    {
        litryn_authored_node_info info;
        litryn_authored_origin whole;
        inner_place inner = {.node = litryn_authored_handle_null()};
        r = litryn_authored_result_node(result, node, &info);
        r = r == LITRYN_OK ? litryn_edit_node_whole(result, node, &whole) : r;
        if (r == LITRYN_OK && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
            !whole.source_entry && whole.start == start)
        {
            *out = node;
            return LITRYN_OK;
        }
        r = r == LITRYN_OK ? inner_at(result, node, &info, start + 1, &inner, &work) : r;
        node = inner.node;
    }
    return r;
}

static litryn_result cell_at(const litryn_authored_result *result, litryn_authored_handle content,
                             size_t at, cell_place *out)
{
    *out = (cell_place){litryn_authored_handle_null(), 0, false, false};
    litryn_authored_edit_measurement work = {0};
    litryn_authored_handle node = content;
    litryn_authored_handle row = litryn_authored_handle_null();
    litryn_authored_core_form outer = LITRYN_AUTHORED_CORE_NONE;
    for (size_t depth = 0; depth < 512; ++depth)
    {
        litryn_authored_node_info info;
        litryn_result status = litryn_authored_result_node(result, node, &info);
        if (status != LITRYN_OK)
        {
            return status;
        }
        inner_place inner;
        status = inner_at(result, node, &info, at, &inner, &work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (inner.body)
        {
            litryn_authored_construct_info construct;
            status = litryn_authored_result_construct(result, node, &construct);
            if (status != LITRYN_OK)
            {
                return status;
            }
            const litryn_authored_core_form core = construct.core_form;
            if (core == LITRYN_AUTHORED_CORE_TABLE)
            {
                out->table = true;
            }
            else if (core == LITRYN_AUTHORED_CORE_CELL)
            {
                *out = (cell_place){node, 0, true, false};
            }
            else if (core == LITRYN_AUTHORED_CORE_ROW)
            {
                *out = (cell_place){node, 0, true, false};
                row = inner.node;
            }
            else if (core == LITRYN_AUTHORED_CORE_CAPTION && outer == LITRYN_AUTHORED_CORE_TABLE)
            {
                *out = (cell_place){node, 0, true, true};
            }
            outer = core;
        }
        if (litryn_authored_handle_equal(node, row))
        {
            /* A bare cell is the part of its row between `|`s: count those before `at`. */
            for (size_t i = 0; i < info.child_count; ++i)
            {
                litryn_authored_handle child;
                litryn_authored_origin whole;
                litryn_authored_node_info kind;
                status = child_at(result, node, i, &child, &whole, &work);
                if (status == LITRYN_OK)
                {
                    status = litryn_authored_result_node(result, child, &kind);
                }
                if (status != LITRYN_OK)
                {
                    return status;
                }
                if (whole.source_entry || whole.start >= at)
                {
                    break;
                }
                out->part += kind.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR;
            }
        }
        if (!litryn_authored_handle_is_valid(inner.node))
        {
            return LITRYN_OK;
        }
        node = inner.node;
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_held_bodies(const litryn_authored_result *result,
                                          litryn_authored_handle content, size_t at,
                                          litryn_vector *out)
{
    if (!result || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_handle node = content;
    while (litryn_authored_handle_is_valid(node))
    {
        litryn_authored_node_info info;
        inner_place inner;
        litryn_result status = litryn_authored_result_node(result, node, &info);
        if (status == LITRYN_OK)
        {
            status = inner_at(result, node, &info, at, &inner, &work);
        }
        if (status == LITRYN_OK && inner.body)
        {
            const litryn_authored_held_body held = {node, inner.node};
            status = litryn_vector_append(out, &held, 1);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        node = inner.node;
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_command_body(const litryn_authored_result *result,
                                           litryn_authored_handle content, size_t at,
                                           litryn_vector *held, litryn_authored_handle *out_call)
{
    if (!out_call)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_call = litryn_authored_handle_null();
    litryn_result status = litryn_authored_held_bodies(result, content, at, held);
    const litryn_authored_held_body *bodies = held->data;
    for (size_t i = held->length; status == LITRYN_OK && i-- > 0;)
    {
        litryn_authored_construct_info construct;
        status = litryn_authored_result_construct(result, bodies[i].call, &construct);
        if (status == LITRYN_OK && construct.core_form != LITRYN_AUTHORED_CORE_STYLE &&
            construct.core_form != LITRYN_AUTHORED_CORE_LINK &&
            construct.core_form != LITRYN_AUTHORED_CORE_CODE)
        {
            /* A built-in's body has paragraphs of its own. */
            *out_call = construct.core_form == LITRYN_AUTHORED_CORE_NONE
                            ? bodies[i].call
                            : litryn_authored_handle_null();
            break;
        }
    }
    return status;
}

litryn_result litryn_authored_cell_boundary(const litryn_authored_result *result,
                                            litryn_authored_handle content, size_t start,
                                            size_t end, bool *out_crosses)
{
    if (!result || !out_crosses || end < start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_crosses = false;
    cell_place a;
    cell_place b;
    litryn_result status = cell_at(result, content, start, &a);
    if (status == LITRYN_OK)
    {
        status = cell_at(result, content, end, &b);
    }
    if (status == LITRYN_OK && (a.table || b.table))
    {
        *out_crosses = !litryn_authored_handle_equal(a.owner, b.owner) || a.part != b.part;
    }
    return status;
}

litryn_result litryn_authored_same_cell(const litryn_authored_result *result,
                                        litryn_authored_handle content, size_t start, size_t end,
                                        bool *out_same)
{
    if (!result || !out_same || end < start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_same = false;
    cell_place a;
    cell_place b;
    litryn_result status = cell_at(result, content, start, &a);
    if (status == LITRYN_OK)
    {
        status = cell_at(result, content, end, &b);
    }
    *out_same = status == LITRYN_OK && a.table && b.table && !a.caption &&
                litryn_authored_handle_is_valid(a.owner) &&
                litryn_authored_handle_equal(a.owner, b.owner) && a.part == b.part;
    return status;
}

/* The child of `owner` holding byte `at` (its whole origin), or null. */
litryn_result litryn_edit_flow_child(const litryn_authored_result *result,
                                     litryn_authored_handle owner, size_t at,
                                     litryn_authored_handle *out, size_t *index,
                                     litryn_authored_edit_measurement *work)
{
    *out = litryn_authored_handle_null();
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, owner, &info);
    ++work->authored_records_inspected;
    litryn_authored_origin whole;
    if (status == LITRYN_OK)
    {
        status = child_before(result, owner, info.child_count, at, out, index, &whole, work);
    }
    if (status == LITRYN_OK && litryn_authored_handle_is_valid(*out) &&
        at - whole.start > whole.length)
    {
        *out = litryn_authored_handle_null();
    }
    return status;
}

size_t litryn_authored_header_body(const litryn_syntax_tree *syntax, size_t at)
{
    litryn_authored_edit_measurement work = {0};
    size_t child;
    if (!syntax || litryn_edit_leaf_at(syntax, at, &child, &work) != LITRYN_OK)
    {
        return SIZE_MAX;
    }
    for (size_t entry = litryn_syntax_parent_entry(syntax, child); entry != LITRYN_SYNTAX_NONE;
         child = entry, entry = litryn_syntax_parent_entry(syntax, entry))
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, entry);
        const litryn_syntax_record *part = litryn_syntax_record_at(syntax, child);
        if ((part->as.node.kind == LITRYN_SYNTAX_CONTENT ||
             part->as.node.kind == LITRYN_SYNTAX_LITERAL) &&
            litryn_edit_record_start(syntax, child) != at)
        {
            return SIZE_MAX; /* In a body or a text given in the options: reached directly. */
        }
        if (record->as.node.kind != LITRYN_SYNTAX_CONSTRUCT)
        {
            continue;
        }
        /* Its first body from the part at `at` on, the records in order of their starts. */
        const size_t depth = record->as.node.depth;
        for (size_t next = child; next < syntax->records.count; ++next)
        {
            const litryn_syntax_record *later = litryn_syntax_record_at(syntax, next);
            if (later->type != LITRYN_SYNTAX_RECORD_NODE)
            {
                continue;
            }
            if (later->as.node.depth <= depth)
            {
                return SIZE_MAX;
            }
            if (later->as.node.depth == depth + 1 && later->as.node.kind == LITRYN_SYNTAX_CONTENT)
            {
                /* Past its opening brace, its first child. */
                const litryn_syntax_record *brace = next + 1 < syntax->records.count
                                                        ? litryn_syntax_record_at(syntax, next + 1)
                                                        : NULL;
                const bool opener = brace && brace->type == LITRYN_SYNTAX_RECORD_NODE &&
                                    brace->as.node.depth == depth + 2 &&
                                    brace->as.node.kind == LITRYN_SYNTAX_TOKEN;
                return litryn_edit_record_start(syntax, next) +
                       (opener ? brace->as.node.length : 0);
            }
        }
        return SIZE_MAX;
    }
    return SIZE_MAX;
}

size_t litryn_authored_command_about(const litryn_syntax_tree *syntax, size_t node, size_t at)
{
    litryn_authored_edit_measurement work = {0};
    size_t entry;
    if (!syntax ||
        (node == LITRYN_SYNTAX_NONE && litryn_edit_leaf_at(syntax, at, &entry, &work) != LITRYN_OK))
    {
        return SIZE_MAX;
    }
    entry = node == LITRYN_SYNTAX_NONE ? entry : litryn_syntax_entry(syntax, node);
    size_t command = SIZE_MAX;
    for (; entry != LITRYN_SYNTAX_NONE; entry = litryn_syntax_parent_entry(syntax, entry))
    {
        switch (litryn_syntax_record_at(syntax, entry)->as.node.kind)
        {
            case LITRYN_SYNTAX_CONSTRUCT:
            case LITRYN_SYNTAX_LUA:
                /* Itself, or the one whose option holds the command found. */
                command = litryn_edit_record_start(syntax, entry);
                break;
            case LITRYN_SYNTAX_EMPHASIS:
            case LITRYN_SYNTAX_STRONG:
            case LITRYN_SYNTAX_STRIKE:
            case LITRYN_SYNTAX_UNDERLINE:
            case LITRYN_SYNTAX_SPACE:
            case LITRYN_SYNTAX_NEWLINE:
                return command == SIZE_MAX ? litryn_edit_record_start(syntax, entry) : command;
            case LITRYN_SYNTAX_SUPERSCRIPT:
            case LITRYN_SYNTAX_SUBSCRIPT:
            case LITRYN_SYNTAX_PARAGRAPH:
            case LITRYN_SYNTAX_STANDALONE_CONSTRUCT:
            case LITRYN_SYNTAX_CONTENT:
                if (command != SIZE_MAX)
                {
                    return command;
                }
                break;
            default:
                break;
        }
    }
    return command;
}

/* One byte of a flow's source, counted as inspected and copied. */
static litryn_result flow_byte(const litryn_authored_text_edit_request *r, size_t at,
                               unsigned char *out, litryn_authored_edit_measurement *work)
{
    ++work->context_bytes_inspected;
    ++work->source_bytes_copied;
    return litryn_source_copy(r->source, r->expected_revision, at, 1, out);
}

static bool flow_space(unsigned char byte)
{
    return byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r';
}

litryn_result litryn_authored_call_extent(const litryn_authored_text_edit_request *r,
                                          litryn_authored_handle call, size_t whole[2],
                                          size_t body[2], bool *out_own)
{
    if (!r || !r->source || !r->syntax || !r->result || !whole || !body || !out_own)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_own = false;
    litryn_authored_construct_info construct;
    litryn_authored_origin all = {0};
    litryn_result status = litryn_authored_result_construct(r->result, call, &construct);
    status = status == LITRYN_OK ? litryn_edit_node_whole(r->result, call, &all) : status;
    if (status != LITRYN_OK || !construct.complete || all.source_entry)
    {
        return status;
    }
    whole[0] = all.start;
    whole[1] = all.start + all.length;
    return litryn_general_edit_call_body(r->source, r->expected_revision, r->syntax, all.start,
                                         body, out_own);
}

litryn_result litryn_authored_call_unwrap(const litryn_authored_text_edit_request *r,
                                          litryn_authored_handle call, litryn_source_edit edits[2],
                                          size_t *out_count, bool *out_alone)
{
    if (!edits || !out_count || !out_alone)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_count = 0;
    *out_alone = false;
    size_t whole[2] = {0};
    size_t body[2] = {0};
    bool own = false;
    litryn_general_paragraph place = {.start = SIZE_MAX};
    litryn_authored_edit_measurement work = {0};
    litryn_result status = litryn_authored_call_extent(r, call, whole, body, &own);
    if (status == LITRYN_OK && own)
    {
        status = litryn_general_edit_paragraph(r->source, r->expected_revision, r->syntax, whole[0],
                                               whole[1], &place);
    }
    if (status != LITRYN_OK || place.start == SIZE_MAX ||
        place.beside[0] == LITRYN_GENERAL_BESIDE_TEXT ||
        place.beside[1] == LITRYN_GENERAL_BESIDE_TEXT)
    {
        return status;
    }
    *out_alone = place.alone;
    unsigned char byte = ' ';
    while (status == LITRYN_OK && body[0] < body[1] && flow_space(byte))
    {
        status = flow_byte(r, body[0], &byte, &work);
        body[0] += status == LITRYN_OK && flow_space(byte);
    }
    byte = ' ';
    while (status == LITRYN_OK && body[0] < body[1] && flow_space(byte))
    {
        status = flow_byte(r, body[1] - 1, &byte, &work);
        body[1] -= status == LITRYN_OK && flow_space(byte);
    }
    const bool blank = body[0] == body[1];
    edits[0] = (litryn_source_edit){.start = whole[0],
                                    .delete_length = (blank ? whole[1] : body[0]) - whole[0]};
    edits[1] = (litryn_source_edit){.start = body[1], .delete_length = whole[1] - body[1]};
    *out_count = status != LITRYN_OK ? 0 : blank ? 1 : 2;
    return status;
}
