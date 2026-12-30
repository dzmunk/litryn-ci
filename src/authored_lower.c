#include "authored_internal.h"
#include "command_names.h"
#include "litryn/syntax.h"
#include "math_parse.h"
#include "parser_cursor.h"
#include "syntax_internal.h"
#include "syntax_surroundings.h"

#include "space_kind.h"
#include <stdalign.h>
#include <stdint.h>
#include <string.h>

enum
{
    LITRYN_LOWER_SYNTAX_KIND_COUNT = 49
};

_Static_assert(LITRYN_SYNTAX_SOURCE == 0, "syntax inventory changed");
_Static_assert(LITRYN_SYNTAX_CELL_SEPARATOR == LITRYN_LOWER_SYNTAX_KIND_COUNT - 1,
               "update authored lowering for every syntax kind");

typedef enum lower_item_kind
{
    LOWER_ITEM_HANDLE = 0,
    LOWER_ITEM_TEXT
} lower_item_kind;

typedef struct lower_text
{
    litryn_authored_text_fragment_kind kind;
    litryn_u32 value;
    size_t start;
    size_t length;
    bool has_secondary;
    size_t secondary_start;
    size_t secondary_length;
    size_t syntax_node;
} lower_text;

typedef struct lower_item
{
    lower_item_kind kind;
    litryn_authored_handle handle;
    lower_text text;
} lower_item;

typedef struct lower_syntax
{
    litryn_syntax_node_info info;
    size_t parent;
    size_t first_child;
    size_t next_sibling;
    size_t output_start;
    size_t output_count;
    bool has_missing;
    bool left_out; /* It stands for a run of its parent's children left out (lower_run). */
} lower_syntax;

/* A run of children left out (litryn_authored_left_out): the tree's nodes [node, node + nodes) and
 * their diagnostics, for which one node of the lowering stands, at `place` in `nodes`. */
typedef struct lower_run
{
    size_t node, nodes, children;
    size_t diagnostic, diagnostics;
    size_t start, length;
    size_t parent; /* Of the tree: the body's. */
    size_t place;
} lower_run;

typedef struct lower_context
{
    litryn_allocator allocator;
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    litryn_u64 revision;
    size_t source_length;
    litryn_authored_builder builder;
    litryn_result status;
    litryn_u32 origin_group;
    /* First the owner of the children lowered under what holds it (cache_above), `above` nodes, the
     * owner last: the Source alone for a whole tree. Then those children and all they hold, from
     * the tree's node `syntax_first`. */
    lower_syntax *nodes;
    size_t node_count;
    size_t above;
    size_t owner; /* Its record. */
    size_t syntax_first, syntax_count, selected_children;
    litryn_vector runs;    /* lower_run, in order. */
    litryn_vector *places; /* What is said of them (litryn_authored_syntax_region). */
    size_t diagnostic_first;
    litryn_syntax_diagnostic *diagnostics;
    size_t diagnostic_count;
    size_t *issue_starts;
    size_t *issue_order;
    litryn_vector outputs;
    litryn_vector handles;
    litryn_vector root_children;
    litryn_vector entries;
    litryn_vector references;
    litryn_vector origins;
    litryn_vector issues;
    litryn_vector fragments;
    litryn_vector name_segments;
    litryn_vector text_origins;
    litryn_vector pending_text;
    litryn_authored_lower_measurement *measurement;
    /* A composed lowering: the book's files (entry k is splices[k]) and, per file other than the
     * main one, its lowered root children, which follow its parent's root child its `at` starts
     * (spliced holds the main root content's, nested files in reading order). */
    const litryn_authored_splice *splices;
    size_t splice_count;
    litryn_vector *splice_roots;
    litryn_vector spliced;
    litryn_u32 main_entry;
} lower_context;

static litryn_authored_kind invalid_node_kind(litryn_authored_invalid_kind kind);
static litryn_result append_entry(lower_context *context, litryn_authored_entry_kind kind,
                                  litryn_authored_handle handle);
static litryn_authored_core_form core_form(const lower_context *context, size_t qualified);
static bool names_subject(const lower_context *context, size_t argument);
static size_t subject_argument(const lower_context *context, size_t list);
static bool named_subject(const lower_context *context, size_t argument);
static litryn_result math_issue(lower_context *context, size_t payload, bool display,
                                bool *has_issue, litryn_authored_lowering_issue_code *code,
                                size_t *at, size_t *length_out);

static litryn_result lower_fail(lower_context *context, litryn_result result)
{
    if (context->status == LITRYN_OK)
    {
        context->status = context->builder.status == LITRYN_OK ? result : context->builder.status;
    }
    return context->status;
}

static litryn_result vector_push(lower_context *context, litryn_vector *vector, const void *item)
{
    litryn_result result = litryn_vector_append(vector, item, 1);
    return result == LITRYN_OK ? LITRYN_OK : lower_fail(context, result);
}

static void record_source_scan(const lower_context *context, size_t bytes)
{
    litryn_authored_lower_measurement *measurement = context->measurement;
    if (measurement == NULL)
    {
        return;
    }
    if (measurement->source_seeks != SIZE_MAX)
    {
        ++measurement->source_seeks;
    }
    if (bytes > SIZE_MAX - measurement->source_bytes_inspected)
    {
        measurement->source_bytes_inspected = SIZE_MAX;
    }
    else
    {
        measurement->source_bytes_inspected += bytes;
    }
}

static void record_measurement(size_t *counter, size_t amount)
{
    if (*counter > SIZE_MAX - amount)
    {
        *counter = SIZE_MAX;
    }
    else
    {
        *counter += amount;
    }
}

static litryn_result add_origin(lower_context *context, size_t start, size_t length,
                                litryn_authored_origin_role role, litryn_u32 occurrence,
                                litryn_u32 *out_origin)
{
    litryn_result result;
    if (start > context->source_length || length > context->source_length - start)
    {
        return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    result = litryn_authored_builder_add_origin(&context->builder, context->origin_group, start,
                                                length, role, occurrence, out_origin);
    return result == LITRYN_OK ? LITRYN_OK : lower_fail(context, result);
}

static litryn_result append_origin(lower_context *context, size_t start, size_t length,
                                   litryn_authored_origin_role role, litryn_u32 occurrence)
{
    litryn_u32 origin;
    litryn_result result = add_origin(context, start, length, role, occurrence, &origin);
    return result == LITRYN_OK ? vector_push(context, &context->origins, &origin) : result;
}

static bool range_equals(const lower_context *context, size_t start, size_t length,
                         const char *ascii)
{
    litryn_parser_cursor cursor;
    size_t index;
    const size_t expected = strlen(ascii);
    if (length != expected ||
        litryn_parser_cursor_init(context->source, context->revision, &cursor) != LITRYN_OK ||
        litryn_parser_cursor_seek(&cursor, start) != LITRYN_OK)
    {
        return false;
    }
    record_source_scan(context, length);
    for (index = 0; index < length; ++index)
    {
        if (litryn_parser_peek(&cursor, 0) != (unsigned char)ascii[index])
        {
            return false;
        }
        litryn_parser_advance(&cursor, 1);
    }
    return true;
}

static int byte_at(const lower_context *context, size_t position)
{
    litryn_parser_cursor cursor;
    if (position >= context->source_length ||
        litryn_parser_cursor_init(context->source, context->revision, &cursor) != LITRYN_OK ||
        litryn_parser_cursor_seek(&cursor, position) != LITRYN_OK)
    {
        return -1;
    }
    record_source_scan(context, 1);
    return litryn_parser_peek(&cursor, 0);
}

static bool semantic_missing(const lower_syntax *node)
{
    switch (node->info.expected)
    {
        case LITRYN_SYNTAX_EXPECT_NAME:
        case LITRYN_SYNTAX_EXPECT_VALUE:
        case LITRYN_SYNTAX_EXPECT_CONTENT:
            return true;
        case LITRYN_SYNTAX_EXPECT_NOTHING:
        case LITRYN_SYNTAX_EXPECT_BYTE:
            return false;
    }
    return false;
}

static size_t child_of_kind(const lower_context *context, size_t parent, litryn_syntax_kind kind,
                            size_t ordinal);

static bool presentation_separator(const lower_context *context, size_t index)
{
    size_t parent = context->nodes[index].parent;
    if (parent == LITRYN_SYNTAX_NONE)
    {
        return false;
    }
    const litryn_syntax_kind kind = context->nodes[parent].info.kind;
    if (kind == LITRYN_SYNTAX_STRONG || kind == LITRYN_SYNTAX_EMPHASIS ||
        kind == LITRYN_SYNTAX_STRIKE || kind == LITRYN_SYNTAX_UNDERLINE ||
        kind == LITRYN_SYNTAX_SUPERSCRIPT || kind == LITRYN_SYNTAX_SUBSCRIPT)
    {
        return true;
    }
    if (kind != LITRYN_SYNTAX_CONTENT)
    {
        return false;
    }
    parent = context->nodes[parent].parent;
    if (parent == LITRYN_SYNTAX_NONE || context->nodes[parent].info.kind != LITRYN_SYNTAX_CONSTRUCT)
    {
        return false;
    }
    const size_t name = child_of_kind(context, parent, LITRYN_SYNTAX_QUALIFIED_NAME, 0);
    if (name == LITRYN_SYNTAX_NONE)
    {
        return false;
    }
    const litryn_authored_core_form core = core_form(context, name);
    /* A note's body holds paragraphs, though its mark stands inside one (LANGUAGE §12). */
    return litryn_authored_core_scope(core) || litryn_authored_core_note(core);
}

/* Whether a separator stands directly in a \\row's body, where only `|` separates cells. */
static bool row_body(const lower_context *context, size_t index)
{
    const size_t content = context->nodes[index].parent;
    if (content == LITRYN_SYNTAX_NONE || context->nodes[content].info.kind != LITRYN_SYNTAX_CONTENT)
    {
        return false;
    }
    const size_t owner = context->nodes[content].parent;
    if (owner == LITRYN_SYNTAX_NONE || context->nodes[owner].info.kind != LITRYN_SYNTAX_CONSTRUCT)
    {
        return false;
    }
    const size_t name = child_of_kind(context, owner, LITRYN_SYNTAX_QUALIFIED_NAME, 0);
    return name != LITRYN_SYNTAX_NONE && core_form(context, name) == LITRYN_AUTHORED_CORE_ROW;
}

static bool produces_node(const lower_context *context, size_t node)
{
    const lower_syntax *syntax = &context->nodes[node];
    switch (syntax->info.kind)
    {
        case LITRYN_SYNTAX_BLANK_LINE:
            return presentation_separator(context, node);
        case LITRYN_SYNTAX_CELL_SEPARATOR:
            return true;
        case LITRYN_SYNTAX_PROSE_ESCAPE:
            /* An escape in error is its own problem, which stands in for its bytes in text. */
            return (syntax->info.flags & LITRYN_SYNTAX_FLAG_ERROR) != 0;
        case LITRYN_SYNTAX_LUA_BODY:
        case LITRYN_SYNTAX_LUA_PAYLOAD:
        case LITRYN_SYNTAX_LITERAL_PAYLOAD:
        case LITRYN_SYNTAX_MATH_PAYLOAD:
        case LITRYN_SYNTAX_RAW_CONTENT:
        case LITRYN_SYNTAX_SOFT_NEWLINE:
        case LITRYN_SYNTAX_STANDALONE_CONSTRUCT:
        case LITRYN_SYNTAX_NAME:
        case LITRYN_SYNTAX_QUALIFIED_NAME:
        case LITRYN_SYNTAX_ARGUMENTS:
        case LITRYN_SYNTAX_GROUP:
        case LITRYN_SYNTAX_TOKEN:
        case LITRYN_SYNTAX_OPERATOR:
        case LITRYN_SYNTAX_TRIVIA:
        case LITRYN_SYNTAX_COMMENT:
            return false;
        case LITRYN_SYNTAX_NEWLINE:
        case LITRYN_SYNTAX_SPACE:
            return (syntax->info.flags & LITRYN_SYNTAX_FLAG_ERROR) != 0 || syntax->has_missing;
        case LITRYN_SYNTAX_POSITIONAL_ARGUMENT:
            return true;
        case LITRYN_SYNTAX_MISSING:
            return semantic_missing(syntax);
        case LITRYN_SYNTAX_LUA:
        case LITRYN_SYNTAX_LITERAL:
        case LITRYN_SYNTAX_MATH:
        case LITRYN_SYNTAX_SUPERSCRIPT:
        case LITRYN_SYNTAX_SUBSCRIPT:
        case LITRYN_SYNTAX_SOURCE:
        case LITRYN_SYNTAX_CONTENT:
        case LITRYN_SYNTAX_PARAGRAPH:
        case LITRYN_SYNTAX_EMPHASIS:
        case LITRYN_SYNTAX_STRONG:
        case LITRYN_SYNTAX_STRIKE:
        case LITRYN_SYNTAX_UNDERLINE:
        case LITRYN_SYNTAX_CONSTRUCT:
        case LITRYN_SYNTAX_BINDING:
        case LITRYN_SYNTAX_STRING:
        case LITRYN_SYNTAX_INTEGER:
        case LITRYN_SYNTAX_DECIMAL:
        case LITRYN_SYNTAX_QUANTITY:
        case LITRYN_SYNTAX_PERCENTAGE:
        case LITRYN_SYNTAX_BOOLEAN:
        case LITRYN_SYNTAX_NONE_VALUE:
        case LITRYN_SYNTAX_SYMBOL:
        case LITRYN_SYNTAX_SEQUENCE:
        case LITRYN_SYNTAX_RECORD:
        case LITRYN_SYNTAX_UNARY:
        case LITRYN_SYNTAX_BINARY:
        case LITRYN_SYNTAX_ERROR:
            return true;
    }
    return false;
}

/* Cache the nodes round the children lowered (litryn_syntax_surroundings), each a child of its
 * parent there. */
static litryn_result cache_above(lower_context *context, litryn_vector *kept)
{
    litryn_syntax_surrounding *above = kept->data;
    for (size_t index = 0; index < context->above; ++index)
    {
        size_t prefix[LITRYN_BLOCK_METRICS];
        lower_syntax *node = &context->nodes[index];
        litryn_blocks_prefix(&context->syntax->records, above[index].entry, prefix);
        if (litryn_syntax_tree_node(context->syntax, prefix[1], &node->info) != LITRYN_OK)
        {
            return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
        }
        node->info.child_count = 0;
        node->parent = LITRYN_SYNTAX_NONE;
        node->first_child = LITRYN_SYNTAX_NONE;
        node->next_sibling = LITRYN_SYNTAX_NONE;
        const size_t parent = above[index].parent;
        if (parent == LITRYN_SYNTAX_NONE)
        {
            continue;
        }
        *(above[parent].last == LITRYN_SYNTAX_NONE
              ? &context->nodes[parent].first_child
              : &context->nodes[above[parent].last].next_sibling) = index;
        above[parent].last = index;
        ++context->nodes[parent].info.child_count;
    }
    lower_syntax *owner = &context->nodes[context->above - 1];
    owner->info.child_count = context->selected_children;
    owner->first_child = context->syntax_count == 0 ? LITRYN_SYNTAX_NONE : context->above;
    return LITRYN_OK;
}

/* The first run left out that begins at the tree's node `id` or after it. */
static size_t next_run(const lower_context *context, size_t id)
{
    size_t low = 0;
    size_t high = context->runs.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (((const lower_run *)context->runs.data)[middle].node < id)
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

/* The place in `nodes` of the tree's node `id`: one of those lowered, the first of a run left out,
 * or the Source over a whole tree. */
static size_t cached_node(const lower_context *context, size_t id)
{
    if (id < context->syntax_first)
    {
        return id;
    }
    const size_t k = next_run(context, id);
    if (k == 0)
    {
        return id - context->syntax_first + context->above;
    }
    const lower_run *before = (const lower_run *)context->runs.data + k - 1;
    return before->place + 1 + (id - (before->node + before->nodes));
}

/* Which run left out node `node` of the lowering stands for. */
static size_t run_left_out(const lower_context *context, size_t node)
{
    const lower_run *runs = context->runs.data;
    size_t low = 0;
    size_t high = context->runs.length;
    while (high - low > 1)
    {
        const size_t middle = low + (high - low) / 2;
        low = runs[middle].place <= node ? middle : low;
        high = runs[middle].place <= node ? high : middle;
    }
    return low;
}

/* Read what stands for a run left out, with the nodes before it read: a child of its body that
 * ends the line before it and begins one after it, as a region's edge does, and gives nothing. */
static litryn_result cache_run(lower_context *context, const lower_run *run, lower_syntax *node)
{
    lower_syntax *body = &context->nodes[cached_node(context, run->parent)];
    node->info = (litryn_syntax_node_info){
        .kind = LITRYN_SYNTAX_STANDALONE_CONSTRUCT, .start = run->start, .length = run->length};
    node->left_out = true;
    node->first_child = LITRYN_SYNTAX_NONE;
    node->next_sibling = run->node + run->nodes;
    if (body->info.child_count < run->children)
    {
        return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    body->info.child_count -= run->children - 1;
    return LITRYN_OK;
}

static litryn_result cache_syntax(lower_context *context)
{
    size_t index;
    size_t bytes;
    size_t *issue_counts = NULL;
    size_t *issue_fill = NULL;
    size_t *issue_owner = NULL;
    litryn_vector kept = {0};
    litryn_result kept_result =
        litryn_vector_init(&kept, context->allocator, sizeof(litryn_syntax_surrounding),
                           alignof(litryn_syntax_surrounding));
    if (kept_result == LITRYN_OK)
    {
        kept_result = litryn_syntax_surroundings(context->syntax, context->owner, &kept);
    }
    if (kept_result != LITRYN_OK)
    {
        litryn_vector_destroy(&kept);
        return lower_fail(context, kept_result);
    }
    if (context->syntax_count > SIZE_MAX / sizeof(*context->nodes) - kept.length)
    {
        litryn_vector_destroy(&kept);
        return lower_fail(context, LITRYN_ERROR_OVERFLOW);
    }
    context->above = kept.length;
    context->node_count = kept.length + context->syntax_count;
    size_t left_out_before = 0;
    for (index = 0; index < context->runs.length; ++index)
    {
        lower_run *at = (lower_run *)context->runs.data + index;
        at->place = context->above + (at->node - context->syntax_first) - left_out_before;
        left_out_before += at->nodes - 1;
    }
    bytes = context->node_count * sizeof(*context->nodes);
    if (litryn_allocate(context->allocator, bytes, alignof(lower_syntax),
                        (void **)&context->nodes) != LITRYN_OK)
    {
        litryn_vector_destroy(&kept);
        return lower_fail(context, LITRYN_ERROR_OUT_OF_MEMORY);
    }
    memset(context->nodes, 0, bytes);
    kept_result = cache_above(context, &kept);
    litryn_vector_destroy(&kept);
    if (kept_result != LITRYN_OK)
    {
        return kept_result;
    }
    /* One walk over the records in id order, never a search per node. */
    litryn_syntax_walk walk;
    if (litryn_syntax_walk_begin(context->syntax, context->syntax_first, &walk) != LITRYN_OK)
    {
        return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    const lower_run *run = context->runs.data;
    const lower_run *const last_run = run + context->runs.length;
    for (index = context->above; index < context->node_count; ++index)
    {
        lower_syntax *node = &context->nodes[index];
        node->parent = LITRYN_SYNTAX_NONE;
        const bool left_out = run != last_run && run->place == index;
        if (left_out &&
            (cache_run(context, run, node) != LITRYN_OK ||
             litryn_syntax_walk_begin(context->syntax, run->node + run->nodes, &walk) != LITRYN_OK))
        {
            return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
        }
        run += left_out;
        if ((!left_out && !litryn_syntax_walk_next(&walk, &node->info, &node->first_child,
                                                   &node->next_sibling)) ||
            node->info.kind < LITRYN_SYNTAX_SOURCE ||
            node->info.kind > LITRYN_SYNTAX_CELL_SEPARATOR ||
            node->info.start > context->source_length ||
            node->info.length > context->source_length - node->info.start)
        {
            return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
        }
        size_t *links[2] = {&node->first_child, &node->next_sibling};
        for (size_t link = 0; link < 2; ++link)
        {
            if (*links[link] == LITRYN_SYNTAX_NONE)
            {
                continue;
            }
            /* The last child lowered may have siblings after it, outside. */
            const size_t local = cached_node(context, *links[link]);
            if (*links[link] < context->syntax_first || (local >= context->node_count && link == 0))
            {
                return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
            }
            *links[link] = local >= context->node_count ? LITRYN_SYNTAX_NONE : local;
        }
    }
    if (context->measurement != NULL)
    {
        record_measurement(&context->measurement->syntax_metadata_records_visited,
                           context->node_count);
    }
    for (index = 0; index < context->node_count; ++index)
    {
        size_t child = context->nodes[index].first_child;
        size_t seen = 0;
        while (child != LITRYN_SYNTAX_NONE)
        {
            if (context->measurement != NULL)
            {
                record_measurement(&context->measurement->syntax_relations_visited, 1);
            }
            if (child >= context->node_count || child <= index ||
                context->nodes[child].parent != LITRYN_SYNTAX_NONE || ++seen > context->node_count)
            {
                return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
            }
            context->nodes[child].parent = index;
            child = context->nodes[child].next_sibling;
        }
        if (seen != context->nodes[index].info.child_count)
        {
            return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
        }
    }
    if (context->nodes[0].info.kind != LITRYN_SYNTAX_SOURCE ||
        context->nodes[0].parent != LITRYN_SYNTAX_NONE)
    {
        return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    for (index = 1; index < context->node_count; ++index)
    {
        if (context->nodes[index].parent == LITRYN_SYNTAX_NONE)
        {
            return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
        }
    }
    for (index = context->node_count; index-- > 0;)
    {
        lower_syntax *node = &context->nodes[index];
        node->has_missing = node->info.kind == LITRYN_SYNTAX_MISSING;
        for (size_t child = node->first_child; child != LITRYN_SYNTAX_NONE;
             child = context->nodes[child].next_sibling)
        {
            node->has_missing = node->has_missing || (context->nodes[child].has_missing &&
                                                      !produces_node(context, child));
        }
    }
    if (context->diagnostic_count != 0)
    {
        if (context->diagnostic_count > SIZE_MAX / sizeof(*context->diagnostics))
        {
            return lower_fail(context, LITRYN_ERROR_OVERFLOW);
        }
        if (litryn_allocate(
                context->allocator, context->diagnostic_count * sizeof(*context->diagnostics),
                alignof(litryn_syntax_diagnostic), (void **)&context->diagnostics) != LITRYN_OK ||
            litryn_allocate(context->allocator,
                            context->diagnostic_count * sizeof(*context->issue_order),
                            alignof(size_t), (void **)&context->issue_order) != LITRYN_OK ||
            litryn_allocate(context->allocator, context->diagnostic_count * sizeof(*issue_owner),
                            alignof(size_t), (void **)&issue_owner) != LITRYN_OK ||
            context->diagnostics == NULL || context->issue_order == NULL || issue_owner == NULL)
        {
            lower_fail(context, LITRYN_ERROR_OUT_OF_MEMORY);
            goto done;
        }
    }
    if (context->node_count + 1 < context->node_count ||
        (context->node_count + 1) > SIZE_MAX / sizeof(*context->issue_starts))
    {
        lower_fail(context, LITRYN_ERROR_OVERFLOW);
        goto done;
    }
    if (litryn_allocate(context->allocator,
                        (context->node_count + 1) * sizeof(*context->issue_starts), alignof(size_t),
                        (void **)&context->issue_starts) != LITRYN_OK ||
        litryn_allocate(context->allocator, context->node_count * sizeof(*issue_counts),
                        alignof(size_t), (void **)&issue_counts) != LITRYN_OK ||
        litryn_allocate(context->allocator, context->node_count * sizeof(*issue_fill),
                        alignof(size_t), (void **)&issue_fill) != LITRYN_OK ||
        context->issue_starts == NULL || issue_counts == NULL || issue_fill == NULL)
    {
        lower_fail(context, LITRYN_ERROR_OUT_OF_MEMORY);
        goto done;
    }
    memset(issue_counts, 0, context->node_count * sizeof(*issue_counts));
    if (context->diagnostic_count != 0 && issue_owner == NULL)
    {
        lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
        goto done;
    }
    size_t diagnostic = context->diagnostic_first; /* Of the tree's: those left out are passed. */
    run = context->runs.data;
    for (index = 0; index < context->diagnostic_count; ++index, ++diagnostic)
    {
        size_t owner;
        if (context->measurement != NULL)
        {
            record_measurement(&context->measurement->syntax_metadata_records_visited, 1);
        }
        for (; run != last_run && run->diagnostic <= diagnostic; ++run)
        {
            diagnostic += run->diagnostics;
        }
        if (litryn_syntax_tree_diagnostic(context->syntax, diagnostic,
                                          &context->diagnostics[index]) != LITRYN_OK ||
            context->diagnostics[index].start > context->source_length ||
            context->diagnostics[index].length >
                context->source_length - context->diagnostics[index].start)
        {
            lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
            goto done;
        }
        owner = cached_node(context, context->diagnostics[index].node);
        if (owner >= context->node_count)
        {
            lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
            goto done;
        }
        while (!produces_node(context, owner) && context->nodes[owner].parent != LITRYN_SYNTAX_NONE)
        {
            owner = context->nodes[owner].parent;
        }
        ++issue_counts[owner];
        issue_owner[index] = owner;
    }
    context->issue_starts[0] = 0;
    for (index = 0; index < context->node_count; ++index)
    {
        if (issue_counts[index] > SIZE_MAX - context->issue_starts[index])
        {
            lower_fail(context, LITRYN_ERROR_OVERFLOW);
            goto done;
        }
        context->issue_starts[index + 1] = context->issue_starts[index] + issue_counts[index];
        issue_fill[index] = context->issue_starts[index];
    }
    for (index = 0; index < context->diagnostic_count; ++index)
    {
        const size_t owner = issue_owner[index];
        context->issue_order[issue_fill[owner]++] = index;
    }
done:
    if (issue_counts != NULL)
    {
        litryn_deallocate(context->allocator, issue_counts,
                          context->node_count * sizeof(*issue_counts), alignof(size_t));
    }
    if (issue_fill != NULL)
    {
        litryn_deallocate(context->allocator, issue_fill, context->node_count * sizeof(*issue_fill),
                          alignof(size_t));
    }
    if (issue_owner != NULL)
    {
        litryn_deallocate(context->allocator, issue_owner,
                          context->diagnostic_count * sizeof(*issue_owner), alignof(size_t));
    }
    return context->status;
}

static bool content_count_error(const lower_context *context, size_t node)
{
    for (size_t i = context->issue_starts[node]; i < context->issue_starts[node + 1]; ++i)
    {
        if (context->diagnostics[context->issue_order[i]].code == LITRYN_SYNTAX_DIAG_CONTENT_COUNT)
        {
            return true;
        }
    }
    return false;
}

static litryn_result append_syntax_issues(lower_context *context, size_t node)
{
    size_t offset;
    for (offset = context->issue_starts[node]; offset < context->issue_starts[node + 1]; ++offset)
    {
        const litryn_syntax_diagnostic *diagnostic =
            &context->diagnostics[context->issue_order[offset]];
        litryn_u32 origin = 0;
        litryn_authored_builder_issue issue;
        litryn_result result =
            add_origin(context, diagnostic->start, diagnostic->length,
                       diagnostic->length == 0 ? LITRYN_AUTHORED_ORIGIN_INSERTION_POINT
                                               : LITRYN_AUTHORED_ORIGIN_INVALID_BYTES,
                       0, &origin);
        if (result != LITRYN_OK)
        {
            return result;
        }
        issue = (litryn_authored_builder_issue){
            .domain = LITRYN_AUTHORED_ISSUE_SYNTAX,
            .code = (litryn_u32)diagnostic->code,
            .origin = origin,
        };
        if (vector_push(context, &context->issues, &issue) != LITRYN_OK)
        {
            return context->status;
        }
    }
    return LITRYN_OK;
}

static litryn_result prepare_node(lower_context *context, size_t syntax_node,
                                  litryn_authored_builder_links *out_links)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    litryn_u32 flags = 0;
    litryn_vector_clear(&context->origins);
    litryn_vector_clear(&context->issues);
    if (append_origin(context, node->info.start, node->info.length, LITRYN_AUTHORED_ORIGIN_WHOLE,
                      0) != LITRYN_OK ||
        append_syntax_issues(context, syntax_node) != LITRYN_OK)
    {
        return context->status;
    }
    if (context->issues.length != 0 || (node->info.flags & LITRYN_SYNTAX_FLAG_ERROR) != 0)
    {
        flags |= LITRYN_AUTHORED_NODE_ERROR;
    }
    if (node->has_missing)
    {
        flags |= LITRYN_AUTHORED_NODE_INCOMPLETE;
    }
    *out_links = (litryn_authored_builder_links){0};
    out_links->origins = (const litryn_u32 *)context->origins.data;
    out_links->origin_count = context->origins.length;
    out_links->issues = (const litryn_authored_builder_issue *)context->issues.data;
    out_links->issue_count = context->issues.length;
    out_links->flags = flags;
    return LITRYN_OK;
}

static litryn_result append_lowering_issue(lower_context *context, size_t start, size_t length,
                                           litryn_authored_lowering_issue_code code)
{
    litryn_u32 origin;
    litryn_authored_builder_issue issue;
    litryn_result result = add_origin(context, start, length,
                                      length == 0 ? LITRYN_AUTHORED_ORIGIN_INSERTION_POINT
                                                  : LITRYN_AUTHORED_ORIGIN_WHOLE,
                                      0, &origin);
    if (result != LITRYN_OK)
    {
        return result;
    }
    issue = (litryn_authored_builder_issue){
        .domain = LITRYN_AUTHORED_ISSUE_LOWERING,
        .code = (litryn_u32)code,
        .origin = origin,
    };
    return vector_push(context, &context->issues, &issue);
}

static litryn_result output_item(lower_context *context, size_t syntax_node, lower_item item)
{
    if (vector_push(context, &context->outputs, &item) != LITRYN_OK)
    {
        return context->status;
    }
    ++context->nodes[syntax_node].output_count;
    return LITRYN_OK;
}

static litryn_result output_handle(lower_context *context, size_t syntax_node,
                                   litryn_authored_handle handle)
{
    lower_item item = {0};
    item.kind = LOWER_ITEM_HANDLE;
    item.handle = handle;
    return output_item(context, syntax_node, item);
}

static litryn_result output_text(lower_context *context, size_t syntax_node, lower_text text)
{
    lower_item item = {0};
    item.kind = LOWER_ITEM_TEXT;
    item.text = text;
    return output_item(context, syntax_node, item);
}

static litryn_result copy_child_outputs(lower_context *context, size_t syntax_node)
{
    size_t child;
    for (child = context->nodes[syntax_node].first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        size_t item;
        const size_t start = context->nodes[child].output_start;
        const size_t count = context->nodes[child].output_count;
        for (item = 0; item < count; ++item)
        {
            lower_item value = ((const lower_item *)context->outputs.data)[start + item];
            if (output_item(context, syntax_node, value) != LITRYN_OK)
            {
                return context->status;
            }
        }
    }
    return LITRYN_OK;
}

static bool single_child_handle(const lower_context *context, size_t syntax_node,
                                litryn_authored_handle *out_handle)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    const lower_item *items = (const lower_item *)context->outputs.data;
    if (node->output_count != 1 || items[node->output_start].kind != LOWER_ITEM_HANDLE)
    {
        return false;
    }
    *out_handle = items[node->output_start].handle;
    return true;
}

static litryn_result build_name(lower_context *context, size_t syntax_node,
                                litryn_authored_name *out_name)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    size_t child;
    litryn_vector_clear(&context->name_segments);
    if (node->info.kind == LITRYN_SYNTAX_NAME)
    {
        litryn_u32 origin;
        if (node->info.length == 0 ||
            add_origin(context, node->info.start, node->info.length,
                       LITRYN_AUTHORED_ORIGIN_NAME_SEGMENT, 0, &origin) != LITRYN_OK ||
            vector_push(context, &context->name_segments, &origin) != LITRYN_OK)
        {
            return context->status == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : context->status;
        }
    }
    else
    {
        litryn_u32 occurrence = 0;
        for (child = node->first_child; child != LITRYN_SYNTAX_NONE;
             child = context->nodes[child].next_sibling)
        {
            const lower_syntax *part = &context->nodes[child];
            if (part->info.kind == LITRYN_SYNTAX_NAME && part->info.length != 0)
            {
                litryn_u32 origin;
                if (add_origin(context, part->info.start, part->info.length,
                               LITRYN_AUTHORED_ORIGIN_NAME_SEGMENT, occurrence++,
                               &origin) != LITRYN_OK ||
                    vector_push(context, &context->name_segments, &origin) != LITRYN_OK)
                {
                    return context->status;
                }
            }
        }
    }
    if (context->name_segments.length == 0)
    {
        out_name->index = LITRYN_AUTHORED_INDEX_NONE;
        return LITRYN_OK;
    }
    {
        const litryn_result result = litryn_authored_builder_add_name(
            &context->builder, (const litryn_u32 *)context->name_segments.data,
            context->name_segments.length, out_name);
        return result == LITRYN_OK ? LITRYN_OK : lower_fail(context, result);
    }
}

static size_t child_of_kind(const lower_context *context, size_t parent, litryn_syntax_kind kind,
                            size_t ordinal)
{
    size_t child;
    for (child = context->nodes[parent].first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        if (context->nodes[child].info.kind == kind)
        {
            if (ordinal == 0)
            {
                return child;
            }
            --ordinal;
        }
    }
    return LITRYN_SYNTAX_NONE;
}

static litryn_result append_name_origin(lower_context *context, size_t syntax_node,
                                        litryn_authored_origin_role role)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    return append_origin(context, node->info.start, node->info.length, role, 0);
}

static litryn_result append_enclosing_groups(lower_context *context, size_t syntax_node)
{
    size_t groups[64];
    size_t count = 0;
    size_t parent = context->nodes[syntax_node].parent;
    while (parent != LITRYN_SYNTAX_NONE && context->nodes[parent].info.kind == LITRYN_SYNTAX_GROUP)
    {
        if (count == sizeof(groups) / sizeof(groups[0]))
        {
            return lower_fail(context, LITRYN_ERROR_LIMIT);
        }
        groups[count++] = parent;
        parent = context->nodes[parent].parent;
    }
    while (count != 0)
    {
        const lower_syntax *group = &context->nodes[groups[--count]];
        if (append_origin(context, group->info.start, group->info.length,
                          LITRYN_AUTHORED_ORIGIN_GROUPING, (litryn_u32)count) != LITRYN_OK)
        {
            return context->status;
        }
    }
    return LITRYN_OK;
}

static litryn_result make_content_value(lower_context *context, size_t syntax_node,
                                        litryn_authored_handle content,
                                        litryn_authored_handle *out_value)
{
    litryn_u32 origins[65];
    size_t origin_count = 0;
    size_t groups[64];
    size_t group_count = 0;
    size_t parent = context->nodes[syntax_node].parent;
    litryn_authored_builder_links links = {0};
    if (add_origin(context, context->nodes[syntax_node].info.start,
                   context->nodes[syntax_node].info.length, LITRYN_AUTHORED_ORIGIN_WHOLE, 0,
                   &origins[origin_count++]) != LITRYN_OK)
    {
        return context->status;
    }
    while (parent != LITRYN_SYNTAX_NONE && context->nodes[parent].info.kind == LITRYN_SYNTAX_GROUP)
    {
        if (group_count == sizeof(groups) / sizeof(groups[0]))
        {
            return lower_fail(context, LITRYN_ERROR_LIMIT);
        }
        groups[group_count++] = parent;
        parent = context->nodes[parent].parent;
    }
    while (group_count != 0)
    {
        const lower_syntax *group = &context->nodes[groups[--group_count]];
        if (add_origin(context, group->info.start, group->info.length,
                       LITRYN_AUTHORED_ORIGIN_GROUPING, (litryn_u32)group_count,
                       &origins[origin_count++]) != LITRYN_OK)
        {
            return context->status;
        }
    }
    links.children = &content;
    links.child_count = 1;
    links.origins = origins;
    links.origin_count = origin_count;
    {
        const litryn_result result = litryn_authored_builder_add_plain(
            &context->builder, LITRYN_AUTHORED_CONTENT_VALUE, &links, out_value);
        return result == LITRYN_OK ? LITRYN_OK : lower_fail(context, result);
    }
}

static litryn_result make_invalid_wrapper(lower_context *context, size_t syntax_node,
                                          litryn_authored_invalid_kind domain,
                                          litryn_authored_handle child,
                                          litryn_authored_handle *out_invalid)
{
    litryn_u32 origins[2];
    litryn_authored_entry entry = {
        .kind = LITRYN_AUTHORED_ENTRY_RECOVERY,
        .target = child,
    };
    litryn_authored_builder_links links = {0};
    size_t origin_count = 0;
    if (add_origin(context, context->nodes[syntax_node].info.start,
                   context->nodes[syntax_node].info.length, LITRYN_AUTHORED_ORIGIN_WHOLE, 0,
                   &origins[origin_count++]) != LITRYN_OK)
    {
        return context->status;
    }
    if (context->nodes[syntax_node].info.length != 0 &&
        add_origin(context, context->nodes[syntax_node].info.start,
                   context->nodes[syntax_node].info.length, LITRYN_AUTHORED_ORIGIN_INVALID_BYTES, 0,
                   &origins[origin_count++]) != LITRYN_OK)
    {
        return context->status;
    }
    links.entries = &entry;
    links.entry_count = 1;
    links.origins = origins;
    links.origin_count = origin_count;
    links.flags = LITRYN_AUTHORED_NODE_ERROR;
    {
        const litryn_result result = litryn_authored_builder_add_invalid(
            &context->builder, invalid_node_kind(domain), domain, &links, out_invalid);
        return result == LITRYN_OK ? LITRYN_OK : lower_fail(context, result);
    }
}

static litryn_result semantic_value_handle(lower_context *context, size_t syntax_child,
                                           litryn_authored_handle *out_handle)
{
    litryn_authored_handle handle;
    if (!single_child_handle(context, syntax_child, &handle))
    {
        return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    if (context->nodes[syntax_child].info.kind == LITRYN_SYNTAX_CONTENT)
    {
        return make_content_value(context, syntax_child, handle, out_handle);
    }
    *out_handle = handle;
    return LITRYN_OK;
}

static litryn_result append_text_fragment(lower_context *context, const lower_text *fragment)
{
    litryn_authored_fragment_record record;
    litryn_authored_origin_role role = LITRYN_AUTHORED_ORIGIN_TEXT_FRAGMENT;
    litryn_u32 primary;
    litryn_u32 secondary = LITRYN_AUTHORED_INDEX_NONE;
    if (fragment->kind == LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION)
    {
        role = LITRYN_AUTHORED_ORIGIN_ESCAPE_PAIR;
    }
    else if (fragment->kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE)
    {
        role = LITRYN_AUTHORED_ORIGIN_PHYSICAL_NEWLINE;
    }
    else if (fragment->kind == LITRYN_AUTHORED_TEXT_INVALID)
    {
        role = LITRYN_AUTHORED_ORIGIN_INVALID_BYTES;
    }
    if (add_origin(context, fragment->start, fragment->length, role,
                   (litryn_u32)context->fragments.length, &primary) != LITRYN_OK)
    {
        return context->status;
    }
    if (fragment->has_secondary &&
        add_origin(context, fragment->secondary_start, fragment->secondary_length,
                   LITRYN_AUTHORED_ORIGIN_ESCAPED_BYTE, (litryn_u32)context->fragments.length,
                   &secondary) != LITRYN_OK)
    {
        return context->status;
    }
    record = (litryn_authored_fragment_record){
        .primary_origin = primary,
        .secondary_origin = secondary,
        .value = fragment->value,
        .kind = (litryn_u32)fragment->kind,
    };
    if (vector_push(context, &context->fragments, &record) != LITRYN_OK ||
        vector_push(context, &context->text_origins, &primary) != LITRYN_OK)
    {
        return context->status;
    }
    return LITRYN_OK;
}

/* Coalescing precedes this pass, so source pieces and CST leaf boundaries cannot
 * split an ordinary horizontal run. Lone spaces remain in identity-mapped text. */
/* Bytes in order from a source cursor, a span at a time. */
typedef struct span_reader
{
    litryn_source_cursor cursor;
    const unsigned char *bytes;
    size_t available, at;
} span_reader;

static int span_byte(span_reader *r)
{
    if (r->at == r->available)
    {
        litryn_source_cursor_advance(&r->cursor, r->available);
        r->at = 0;
        if (!litryn_source_cursor_span(&r->cursor, &r->bytes, &r->available) || !r->available)
        {
            r->available = 0;
            return -1;
        }
    }
    return r->bytes[r->at];
}

static litryn_result append_prose_fragment(lower_context *context, lower_text fragment)
{
    if (fragment.kind != LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
    {
        return append_text_fragment(context, &fragment);
    }
    litryn_parser_cursor cursor;
    litryn_result status = litryn_parser_cursor_init(context->source, context->revision, &cursor);
    if (status == LITRYN_OK)
    {
        status = litryn_parser_cursor_seek(&cursor, fragment.start);
    }
    if (status != LITRYN_OK)
    {
        return lower_fail(context, status);
    }
    const size_t end = fragment.start + fragment.length;
    size_t position = fragment.start;
    size_t literal_start = position;
    record_source_scan(context, fragment.length);
    /* Only spaces and tabs matter here: the bytes are read a span at a time. */
    span_reader reader = {.cursor = cursor.source};
    while (position < end)
    {
        const int byte = span_byte(&reader);
        if (byte < 0)
        {
            return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
        }
        if (byte != ' ' && byte != '\t')
        {
            ++reader.at;
            ++position;
            continue;
        }
        const size_t start = position;
        int next;
        do
        {
            ++reader.at;
            ++position;
            next = position < end ? span_byte(&reader) : -1;
        } while (next == ' ' || next == '\t');
        if (position - start == 1 && byte == ' ')
        {
            continue;
        }
        if (literal_start < start)
        {
            fragment.start = literal_start;
            fragment.length = start - literal_start;
            if (append_text_fragment(context, &fragment) != LITRYN_OK)
            {
                return context->status;
            }
        }
        const lower_text horizontal = {.kind = LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE,
                                       .value = ' ',
                                       .start = start,
                                       .length = position - start};
        if (append_text_fragment(context, &horizontal) != LITRYN_OK)
        {
            return context->status;
        }
        literal_start = position;
    }
    if (literal_start < end)
    {
        fragment.start = literal_start;
        fragment.length = end - literal_start;
        return append_text_fragment(context, &fragment);
    }
    return LITRYN_OK;
}

static litryn_result flush_text(lower_context *context, litryn_vector *pending,
                                litryn_vector *destination)
{
    size_t index;
    size_t start;
    size_t end;
    litryn_authored_builder_links links = {0};
    litryn_authored_handle text;
    if (pending->length == 0)
    {
        return LITRYN_OK;
    }
    litryn_vector_clear(&context->fragments);
    litryn_vector_clear(&context->text_origins);
    start = ((const lower_text *)pending->data)[0].start;
    end = start;
    for (index = 0; index < pending->length; ++index)
    {
        const lower_text *fragment = (const lower_text *)pending->data + index;
        if (append_prose_fragment(context, *fragment) != LITRYN_OK)
        {
            return context->status;
        }
        if (fragment->start + fragment->length > end)
        {
            end = fragment->start + fragment->length;
        }
    }
    {
        litryn_u32 whole;
        if (add_origin(context, start, end - start, LITRYN_AUTHORED_ORIGIN_WHOLE, 0, &whole) !=
                LITRYN_OK ||
            vector_push(context, &context->text_origins, &whole) != LITRYN_OK)
        {
            return context->status;
        }
    }
    links.origins = (const litryn_u32 *)context->text_origins.data;
    links.origin_count = context->text_origins.length;
    if (litryn_authored_builder_add_text(
            &context->builder, (const litryn_authored_fragment_record *)context->fragments.data,
            context->fragments.length, &links, &text) != LITRYN_OK ||
        vector_push(context, destination, &text) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    litryn_vector_clear(pending);
    return LITRYN_OK;
}

static litryn_result collect_semantic_children(lower_context *context, size_t syntax_node)
{
    size_t child;
    litryn_result result = LITRYN_OK;
    litryn_vector_clear(&context->pending_text);
    litryn_vector_clear(&context->handles);
    for (child = context->nodes[syntax_node].first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        size_t item;
        /* Explicit core headers are owned arguments, never rendered title/body text. */
        const litryn_syntax_kind owner_kind = context->nodes[syntax_node].info.kind;
        if (context->nodes[child].info.kind == LITRYN_SYNTAX_ARGUMENTS &&
            (owner_kind == LITRYN_SYNTAX_STRONG || owner_kind == LITRYN_SYNTAX_EMPHASIS ||
             owner_kind == LITRYN_SYNTAX_STRIKE || owner_kind == LITRYN_SYNTAX_UNDERLINE ||
             owner_kind == LITRYN_SYNTAX_SUPERSCRIPT || owner_kind == LITRYN_SYNTAX_SUBSCRIPT))
        {
            continue;
        }
        if (context->nodes[child].left_out)
        {
            result = flush_text(context, &context->pending_text, &context->handles);
            const litryn_authored_left_place place = {.run = run_left_out(context, child),
                                                      .at = context->handles.length};
            if (result != LITRYN_OK || vector_push(context, context->places, &place) != LITRYN_OK)
            {
                return context->status;
            }
        }
        for (item = 0; item < context->nodes[child].output_count; ++item)
        {
            const lower_item value =
                ((const lower_item *)
                     context->outputs.data)[context->nodes[child].output_start + item];
            if (value.kind == LOWER_ITEM_TEXT)
            {
                lower_text merged = value.text;
                if (context->pending_text.length != 0)
                {
                    lower_text *last =
                        (lower_text *)context->pending_text.data + context->pending_text.length - 1;
                    if (last->kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES &&
                        merged.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES &&
                        last->start + last->length == merged.start)
                    {
                        last->length += merged.length;
                        continue;
                    }
                }
                result = litryn_vector_append(&context->pending_text, &merged, 1);
            }
            else
            {
                result = flush_text(context, &context->pending_text, &context->handles);
                if (result == LITRYN_OK)
                {
                    result = litryn_vector_append(&context->handles, &value.handle, 1);
                }
            }
            if (result != LITRYN_OK)
            {
                lower_fail(context, result);
                return context->status;
            }
        }
    }
    return flush_text(context, &context->pending_text, &context->handles);
}

static litryn_result add_plain_container(lower_context *context, size_t syntax_node,
                                         litryn_authored_kind kind)
{
    litryn_authored_builder_links links = {0};
    litryn_authored_handle handle;
    if (collect_semantic_children(context, syntax_node) != LITRYN_OK ||
        prepare_node(context, syntax_node, &links) != LITRYN_OK)
    {
        return context->status;
    }
    links.children = (const litryn_authored_handle *)context->handles.data;
    links.child_count = context->handles.length;
    if (litryn_authored_builder_add_plain(&context->builder, kind, &links, &handle) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

static litryn_result core_header_and_origins(lower_context *context, size_t syntax_node)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    size_t body_start = SIZE_MAX;
    size_t body_end = node->info.start + node->info.length;
    litryn_vector_clear(&context->entries);
    for (size_t child = node->first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        const litryn_syntax_node_info info = context->nodes[child].info;
        if (info.kind == LITRYN_SYNTAX_ARGUMENTS)
        {
            for (size_t i = 0; i < context->nodes[child].output_count; ++i)
            {
                const lower_item item =
                    ((const lower_item *)
                         context->outputs.data)[context->nodes[child].output_start + i];
                if (item.kind == LOWER_ITEM_HANDLE &&
                    append_entry(context, LITRYN_AUTHORED_ENTRY_ARGUMENT, item.handle) != LITRYN_OK)
                {
                    return context->status;
                }
            }
            if (append_name_origin(context, child, LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST) !=
                LITRYN_OK)
            {
                return context->status;
            }
        }
        else if (info.kind == LITRYN_SYNTAX_LITERAL && body_start == SIZE_MAX)
        {
            /* A literal input is the whole body; its delimiters are its own. */
            body_start = info.start;
            body_end = info.start + info.length;
        }
        else if (info.kind == LITRYN_SYNTAX_TOKEN && info.length != 0)
        {
            const int last = byte_at(context, info.start + info.length - 1);
            const litryn_authored_origin_role role =
                last == '{'   ? LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER
                : last == '}' ? LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER
                              : LITRYN_AUTHORED_ORIGIN_NAME;
            if (append_name_origin(context, child, role) != LITRYN_OK)
            {
                return context->status;
            }
            if (last == '{')
            {
                body_start = info.start + info.length;
            }
            if (last == '}')
            {
                body_end = info.start;
            }
        }
    }
    if (body_start != SIZE_MAX && append_origin(context, body_start, body_end - body_start,
                                                LITRYN_AUTHORED_ORIGIN_BODY, 0) != LITRYN_OK)
    {
        return context->status;
    }
    return LITRYN_OK;
}

static litryn_result lower_delimited_container(lower_context *context, size_t syntax_node,
                                               litryn_authored_kind kind)
{
    litryn_authored_builder_links links = {0};
    litryn_authored_handle handle;
    if (collect_semantic_children(context, syntax_node) != LITRYN_OK ||
        prepare_node(context, syntax_node, &links) != LITRYN_OK ||
        core_header_and_origins(context, syntax_node) != LITRYN_OK)
    {
        return context->status;
    }
    links.entries = (const litryn_authored_entry *)context->entries.data;
    links.entry_count = context->entries.length;
    links.children = (const litryn_authored_handle *)context->handles.data;
    links.child_count = context->handles.length;
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    if (litryn_authored_builder_add_plain(&context->builder, kind, &links, &handle) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

static litryn_result lower_content(lower_context *context, size_t syntax_node)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    litryn_authored_builder_links links = {0};
    litryn_authored_handle handle;
    const size_t first_token = child_of_kind(context, syntax_node, LITRYN_SYNTAX_TOKEN, 0);
    size_t last_token = first_token;
    size_t child;
    const size_t placed = context->places == NULL ? 0 : context->places->length;
    if (collect_semantic_children(context, syntax_node) != LITRYN_OK ||
        prepare_node(context, syntax_node, &links) != LITRYN_OK)
    {
        return context->status;
    }
    for (child = node->first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        if (context->nodes[child].info.kind == LITRYN_SYNTAX_TOKEN)
        {
            last_token = child;
        }
    }
    if (first_token != LITRYN_SYNTAX_NONE &&
        append_name_origin(context, first_token, LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER) !=
            LITRYN_OK)
    {
        return context->status;
    }
    if (last_token != LITRYN_SYNTAX_NONE && last_token != first_token &&
        append_name_origin(context, last_token, LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER) !=
            LITRYN_OK)
    {
        return context->status;
    }
    if (first_token != LITRYN_SYNTAX_NONE)
    {
        const size_t body_start =
            context->nodes[first_token].info.start + context->nodes[first_token].info.length;
        const size_t body_end = last_token != LITRYN_SYNTAX_NONE && last_token != first_token
                                    ? context->nodes[last_token].info.start
                                    : node->info.start + node->info.length;
        if (body_end >= body_start && append_origin(context, body_start, body_end - body_start,
                                                    LITRYN_AUTHORED_ORIGIN_BODY, 0) != LITRYN_OK)
        {
            return context->status;
        }
    }
    links.children = (const litryn_authored_handle *)context->handles.data;
    links.child_count = context->handles.length;
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    if (litryn_authored_builder_add_plain(&context->builder, LITRYN_AUTHORED_CONTENT, &links,
                                          &handle) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    for (size_t i = placed; context->places != NULL && i < context->places->length; ++i)
    {
        ((litryn_authored_left_place *)context->places->data)[i].content = handle;
    }
    return output_handle(context, syntax_node, handle);
}

/* A literal group attached as a command input is Content holding one Text with
 * a single VERBATIM fragment over the exact payload; in a value position it is
 * a String with one literal-bytes fragment. Delimiter origins mirror braces and
 * quotes; the payload is the body. */
static litryn_result lower_literal(lower_context *context, size_t syntax_node)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    const size_t parent = node->parent;
    const litryn_syntax_kind owner =
        parent == LITRYN_SYNTAX_NONE ? LITRYN_SYNTAX_SOURCE : context->nodes[parent].info.kind;
    const bool content = owner == LITRYN_SYNTAX_CONSTRUCT || owner == LITRYN_SYNTAX_STRONG ||
                         owner == LITRYN_SYNTAX_EMPHASIS || owner == LITRYN_SYNTAX_STRIKE ||
                         owner == LITRYN_SYNTAX_UNDERLINE || owner == LITRYN_SYNTAX_SUPERSCRIPT ||
                         owner == LITRYN_SYNTAX_SUBSCRIPT;
    const size_t opener = child_of_kind(context, syntax_node, LITRYN_SYNTAX_TOKEN, 0);
    const size_t closer = child_of_kind(context, syntax_node, LITRYN_SYNTAX_TOKEN, 1);
    const size_t payload = child_of_kind(context, syntax_node, LITRYN_SYNTAX_LITERAL_PAYLOAD, 0);
    size_t body_start = node->info.start;
    for (size_t child = node->first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        const litryn_syntax_node_info info = context->nodes[child].info;
        if (info.kind == LITRYN_SYNTAX_LITERAL_PAYLOAD || child == closer ||
            info.kind == LITRYN_SYNTAX_MISSING)
        {
            break;
        }
        body_start = info.start + info.length;
    }
    const size_t body_length =
        payload == LITRYN_SYNTAX_NONE ? 0 : context->nodes[payload].info.length;
    litryn_authored_builder_links links = {0};
    litryn_authored_handle handle;
    litryn_vector_clear(&context->pending_text);
    litryn_vector_clear(&context->handles);
    litryn_vector_clear(&context->fragments);
    if (content && payload != LITRYN_SYNTAX_NONE)
    {
        const lower_text text = {.kind = LITRYN_AUTHORED_TEXT_VERBATIM,
                                 .start = body_start,
                                 .length = body_length,
                                 .syntax_node = payload};
        if (litryn_vector_append(&context->pending_text, &text, 1) != LITRYN_OK)
        {
            return lower_fail(context, LITRYN_ERROR_OUT_OF_MEMORY);
        }
        if (flush_text(context, &context->pending_text, &context->handles) != LITRYN_OK)
        {
            return context->status;
        }
    }
    else if (payload != LITRYN_SYNTAX_NONE)
    {
        litryn_u32 primary;
        record_source_scan(context, body_length);
        if (add_origin(context, body_start, body_length, LITRYN_AUTHORED_ORIGIN_TEXT_FRAGMENT, 0,
                       &primary) != LITRYN_OK)
        {
            return context->status;
        }
        const litryn_authored_fragment_record fragment = {
            .primary_origin = primary,
            .secondary_origin = LITRYN_AUTHORED_INDEX_NONE,
            .kind = LITRYN_AUTHORED_STRING_LITERAL_BYTES,
        };
        if (vector_push(context, &context->fragments, &fragment) != LITRYN_OK)
        {
            return context->status;
        }
    }
    if (prepare_node(context, syntax_node, &links) != LITRYN_OK)
    {
        return context->status;
    }
    if ((opener != LITRYN_SYNTAX_NONE &&
         append_name_origin(context, opener, LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER) != LITRYN_OK) ||
        (closer != LITRYN_SYNTAX_NONE &&
         append_name_origin(context, closer, LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER) != LITRYN_OK))
    {
        return context->status;
    }
    if (content)
    {
        if (append_origin(context, body_start, body_length, LITRYN_AUTHORED_ORIGIN_BODY, 0) !=
            LITRYN_OK)
        {
            return context->status;
        }
        links.children = (const litryn_authored_handle *)context->handles.data;
        links.child_count = context->handles.length;
        links.origins = (const litryn_u32 *)context->origins.data;
        links.origin_count = context->origins.length;
        if (litryn_authored_builder_add_plain(&context->builder, LITRYN_AUTHORED_CONTENT, &links,
                                              &handle) != LITRYN_OK)
        {
            return lower_fail(context, context->builder.status);
        }
        return output_handle(context, syntax_node, handle);
    }
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    if (litryn_authored_builder_add_string(
            &context->builder, (const litryn_authored_fragment_record *)context->fragments.data,
            context->fragments.length, &links, &handle) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

static litryn_authored_missing_kind missing_kind(const lower_syntax *node)
{
    switch (node->info.expected)
    {
        case LITRYN_SYNTAX_EXPECT_NAME:
            return LITRYN_AUTHORED_MISSING_NAME;
        case LITRYN_SYNTAX_EXPECT_VALUE:
            return LITRYN_AUTHORED_MISSING_VALUE;
        case LITRYN_SYNTAX_EXPECT_CONTENT:
            return LITRYN_AUTHORED_MISSING_CONTENT;
        case LITRYN_SYNTAX_EXPECT_NOTHING:
        case LITRYN_SYNTAX_EXPECT_BYTE:
            return LITRYN_AUTHORED_MISSING_VALUE;
    }
    return LITRYN_AUTHORED_MISSING_VALUE;
}

static litryn_authored_invalid_kind invalid_domain(const lower_context *context, size_t node)
{
    size_t parent = context->nodes[node].parent;
    while (parent != LITRYN_SYNTAX_NONE)
    {
        switch (context->nodes[parent].info.kind)
        {
            case LITRYN_SYNTAX_ARGUMENTS:
            case LITRYN_SYNTAX_CONSTRUCT:
                return LITRYN_AUTHORED_INVALID_DOMAIN_ARGUMENT;
            case LITRYN_SYNTAX_RECORD:
                return LITRYN_AUTHORED_INVALID_DOMAIN_FIELD;
            case LITRYN_SYNTAX_BINDING:
            case LITRYN_SYNTAX_SEQUENCE:
            case LITRYN_SYNTAX_POSITIONAL_ARGUMENT:
                return LITRYN_AUTHORED_INVALID_DOMAIN_VALUE;
            case LITRYN_SYNTAX_GROUP:
            case LITRYN_SYNTAX_UNARY:
            case LITRYN_SYNTAX_BINARY:
                return LITRYN_AUTHORED_INVALID_DOMAIN_EXPRESSION;
            case LITRYN_SYNTAX_SOURCE:
            case LITRYN_SYNTAX_CONTENT:
            case LITRYN_SYNTAX_PARAGRAPH:
            case LITRYN_SYNTAX_EMPHASIS:
            case LITRYN_SYNTAX_STRONG:
            case LITRYN_SYNTAX_STRIKE:
            case LITRYN_SYNTAX_UNDERLINE:
            case LITRYN_SYNTAX_SUPERSCRIPT:
            case LITRYN_SYNTAX_SUBSCRIPT:
                return LITRYN_AUTHORED_INVALID_DOMAIN_CONTENT;
            default:
                break;
        }
        parent = context->nodes[parent].parent;
    }
    return LITRYN_AUTHORED_INVALID_DOMAIN_CONTENT;
}

static litryn_authored_kind invalid_node_kind(litryn_authored_invalid_kind kind)
{
    return (litryn_authored_kind)((int)LITRYN_AUTHORED_INVALID_CONTENT + (int)kind);
}

static litryn_result lower_missing(lower_context *context, size_t syntax_node)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    litryn_authored_builder_links links = {0};
    litryn_authored_missing_payload payload;
    litryn_authored_handle handle;
    litryn_u32 insertion;
    if (!semantic_missing(node))
    {
        return LITRYN_OK;
    }
    litryn_vector_clear(&context->origins);
    litryn_vector_clear(&context->issues);
    if (add_origin(context, node->info.start, 0, LITRYN_AUTHORED_ORIGIN_INSERTION_POINT, 0,
                   &insertion) != LITRYN_OK ||
        vector_push(context, &context->origins, &insertion) != LITRYN_OK ||
        append_syntax_issues(context, syntax_node) != LITRYN_OK)
    {
        return context->status;
    }
    payload.kind = missing_kind(node);
    payload.has_expected_byte = node->info.expected == LITRYN_SYNTAX_EXPECT_BYTE;
    payload.expected_byte = node->info.expected_byte;
    links = (litryn_authored_builder_links){0};
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    links.issues = (const litryn_authored_builder_issue *)context->issues.data;
    links.issue_count = context->issues.length;
    links.flags = LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE;
    if (litryn_authored_builder_add_missing(&context->builder, payload, &links, &handle) !=
        LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

static litryn_result lower_invalid(lower_context *context, size_t syntax_node)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    const litryn_authored_invalid_kind domain = invalid_domain(context, syntax_node);
    litryn_authored_builder_links links = {0};
    litryn_authored_handle handle;
    size_t child;
    litryn_vector_clear(&context->entries);
    for (child = node->first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        size_t item;
        for (item = 0; item < context->nodes[child].output_count; ++item)
        {
            const lower_item value =
                ((const lower_item *)
                     context->outputs.data)[context->nodes[child].output_start + item];
            if (value.kind == LOWER_ITEM_HANDLE)
            {
                litryn_authored_entry entry = {
                    .kind = context->nodes[child].info.kind == LITRYN_SYNTAX_CONTENT
                                ? LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT
                                : LITRYN_AUTHORED_ENTRY_RECOVERY,
                    .target = value.handle,
                };
                if (vector_push(context, &context->entries, &entry) != LITRYN_OK)
                {
                    return context->status;
                }
            }
        }
    }
    if (prepare_node(context, syntax_node, &links) != LITRYN_OK)
    {
        return context->status;
    }
    if (append_enclosing_groups(context, syntax_node) != LITRYN_OK)
    {
        return context->status;
    }
    if (node->info.length != 0)
    {
        litryn_u32 occurrence = 0;
        bool added_invalid = false;
        for (child = node->first_child; child != LITRYN_SYNTAX_NONE;
             child = context->nodes[child].next_sibling)
        {
            const lower_syntax *part = &context->nodes[child];
            if (part->info.length != 0 && part->output_count == 0 &&
                part->info.kind != LITRYN_SYNTAX_TRIVIA && part->info.kind != LITRYN_SYNTAX_COMMENT)
            {
                if (append_origin(context, part->info.start, part->info.length,
                                  LITRYN_AUTHORED_ORIGIN_INVALID_BYTES, occurrence) != LITRYN_OK)
                {
                    return context->status;
                }
                ++occurrence;
                added_invalid = true;
            }
        }
        if (!added_invalid && context->entries.length == 0 &&
            append_origin(context, node->info.start, node->info.length,
                          LITRYN_AUTHORED_ORIGIN_INVALID_BYTES, 0) != LITRYN_OK)
        {
            return context->status;
        }
    }
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    links.entries = (const litryn_authored_entry *)context->entries.data;
    links.entry_count = context->entries.length;
    links.flags |= LITRYN_AUTHORED_NODE_ERROR;
    if (litryn_authored_builder_add_invalid(&context->builder, invalid_node_kind(domain), domain,
                                            &links, &handle) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

/* An explicit space's scalar: a tab for `\\tab`, else ' ', or the kind written first,
 * `\\space(thin)` (the parser has checked the name). */
static litryn_u32 space_scalar(const lower_context *context, size_t syntax_node)
{
    const size_t command = child_of_kind(context, syntax_node, LITRYN_SYNTAX_QUALIFIED_NAME, 0);
    if (command != LITRYN_SYNTAX_NONE && context->nodes[command].info.length == 3 &&
        byte_at(context, context->nodes[command].info.start) == 't' &&
        byte_at(context, context->nodes[command].info.start + 1) == 'a' &&
        byte_at(context, context->nodes[command].info.start + 2) == 'b')
    {
        return '\t';
    }
    const size_t arguments = child_of_kind(context, syntax_node, LITRYN_SYNTAX_ARGUMENTS, 0);
    /* The kind is written first, or named `kind:` (LANGUAGE §2). */
    size_t argument = arguments == LITRYN_SYNTAX_NONE
                          ? LITRYN_SYNTAX_NONE
                          : child_of_kind(context, arguments, LITRYN_SYNTAX_POSITIONAL_ARGUMENT, 0);
    const size_t binding = arguments == LITRYN_SYNTAX_NONE
                               ? LITRYN_SYNTAX_NONE
                               : child_of_kind(context, arguments, LITRYN_SYNTAX_BINDING, 0);
    if (argument == LITRYN_SYNTAX_NONE && binding != LITRYN_SYNTAX_NONE)
    {
        for (size_t child = context->nodes[binding].first_child; child != LITRYN_SYNTAX_NONE;
             child = context->nodes[child].next_sibling)
        {
            const litryn_syntax_kind kind = context->nodes[child].info.kind;
            if (kind != LITRYN_SYNTAX_NAME && kind != LITRYN_SYNTAX_TOKEN &&
                kind != LITRYN_SYNTAX_TRIVIA && kind != LITRYN_SYNTAX_COMMENT)
            {
                argument = child;
            }
        }
    }
    if (argument == LITRYN_SYNTAX_NONE)
    {
        return ' ';
    }
    unsigned char name[8];
    size_t used = 0;
    const lower_syntax *n = &context->nodes[argument];
    for (size_t i = 0; i < n->info.length; ++i)
    {
        const int byte = byte_at(context, n->info.start + i);
        if (byte != ' ' && byte != '\t' && byte != '\n' && byte != '\r')
        {
            if (used == sizeof(name))
            {
                return ' ';
            }
            name[used++] = (unsigned char)byte;
        }
    }
    const litryn_u32 scalar = litryn_space_kind_scalar(name, used);
    return scalar ? scalar : ' ';
}

static litryn_result lower_text_fragment(lower_context *context, size_t syntax_node)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    lower_text text = {0};
    text.start = node->info.start;
    text.length = node->info.length;
    text.syntax_node = syntax_node;
    if (node->info.kind == LITRYN_SYNTAX_NEWLINE)
    {
        text.kind = LITRYN_AUTHORED_TEXT_HARD_BREAK;
        text.value = '\n';
    }
    else if (node->info.kind == LITRYN_SYNTAX_SPACE)
    {
        text.kind = LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE;
        text.value = space_scalar(context, syntax_node);
    }
    else if (node->info.kind == LITRYN_SYNTAX_SOFT_NEWLINE)
    {
        text.kind = LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE;
        text.value = ' ';
    }
    else if (node->info.kind == LITRYN_SYNTAX_PROSE_ESCAPE)
    {
        text.kind = LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION;
        if (node->info.length == 2)
        {
            /* `\\-` is a discretionary hyphen (U+00AD); `\\--` is this escape writing a hyphen,
             * then the second hyphen as text: two hyphens, never a comment's opener. */
            text.value = (litryn_u32)byte_at(context, node->info.start + 1);
            if (text.value == '-' && byte_at(context, node->info.start + 2) != '-')
            {
                text.value = 0x00ad;
            }
            text.has_secondary = true;
            text.secondary_start = node->info.start + 1;
            text.secondary_length = 1;
        }
    }
    else
    {
        const size_t parent = node->parent;
        text.kind =
            parent != LITRYN_SYNTAX_NONE && context->nodes[parent].info.kind == LITRYN_SYNTAX_ERROR
                ? LITRYN_AUTHORED_TEXT_INVALID
                : LITRYN_AUTHORED_TEXT_LITERAL_BYTES;
    }
    return output_text(context, syntax_node, text);
}

static litryn_result lower_string(lower_context *context, size_t syntax_node)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    litryn_parser_cursor cursor;
    litryn_authored_builder_links links = {0};
    litryn_authored_handle handle;
    size_t position = node->info.start;
    size_t end = node->info.start + node->info.length;
    bool closed = node->info.length >= 2 && byte_at(context, end - 1) == '"';
    litryn_vector_clear(&context->fragments);
    if (position < end && byte_at(context, position) == '"')
    {
        ++position;
    }
    if (closed)
    {
        --end;
    }
    if (litryn_parser_cursor_init(context->source, context->revision, &cursor) != LITRYN_OK ||
        litryn_parser_cursor_seek(&cursor, position) != LITRYN_OK)
    {
        return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    record_source_scan(context, end - position);
    while (position < end)
    {
        const size_t start = position;
        const int byte = litryn_parser_peek(&cursor, 0);
        litryn_authored_fragment_record fragment;
        litryn_u32 primary;
        litryn_u32 secondary = LITRYN_AUTHORED_INDEX_NONE;
        litryn_u32 kind = LITRYN_AUTHORED_STRING_LITERAL_BYTES;
        litryn_u32 value = 0;
        size_t length = 1;
        size_t secondary_start = 0;
        size_t secondary_length = 0;
        if (byte == '\\')
        {
            const int escaped = position + 1 < end ? litryn_parser_peek(&cursor, 1) : -1;
            kind = LITRYN_AUTHORED_STRING_INVALID;
            if (escaped == '"' || escaped == '\\' || escaped == 'n' || escaped == 't')
            {
                kind = LITRYN_AUTHORED_STRING_KNOWN_ESCAPE;
                value = escaped == 'n' ? '\n' : escaped == 't' ? '\t' : (litryn_u32)escaped;
                length = 2;
                secondary_start = position + 1;
                secondary_length = 1;
            }
            else if (escaped == 'u' && position + 3 < end && litryn_parser_peek(&cursor, 2) == '{')
            {
                size_t scan = position + 3;
                litryn_u32 scalar = 0;
                size_t digits = 0;
                litryn_parser_cursor unicode = cursor;
                litryn_parser_advance(&unicode, 3);
                while (scan < end && digits < 6)
                {
                    const int hex = litryn_parser_peek(&unicode, 0);
                    unsigned int digit;
                    if (hex >= '0' && hex <= '9')
                    {
                        digit = (unsigned int)(hex - '0');
                    }
                    else if (hex >= 'a' && hex <= 'f')
                    {
                        digit = (unsigned int)(hex - 'a' + 10);
                    }
                    else if (hex >= 'A' && hex <= 'F')
                    {
                        digit = (unsigned int)(hex - 'A' + 10);
                    }
                    else
                    {
                        break;
                    }
                    scalar = scalar * 16u + digit;
                    ++digits;
                    ++scan;
                    litryn_parser_advance(&unicode, 1);
                }
                if (digits != 0 && scan < end && litryn_parser_peek(&unicode, 0) == '}')
                {
                    kind = LITRYN_AUTHORED_STRING_UNICODE_ESCAPE;
                    value = scalar;
                    length = scan + 1 - position;
                    secondary_start = position + 3;
                    secondary_length = digits;
                }
            }
        }
        else if (byte < 0x20 || byte == 0x7f)
        {
            kind = LITRYN_AUTHORED_STRING_INVALID;
        }
        else
        {
            litryn_parser_cursor run = cursor;
            size_t run_position = position;
            while (run_position < end)
            {
                const int current = litryn_parser_peek(&run, 0);
                if (current == '\\' || current < 0x20 || current == 0x7f)
                {
                    break;
                }
                ++run_position;
                litryn_parser_advance(&run, 1);
            }
            length = run_position - position;
        }
        if (add_origin(context, start, length,
                       kind == LITRYN_AUTHORED_STRING_INVALID ? LITRYN_AUTHORED_ORIGIN_INVALID_BYTES
                       : kind == LITRYN_AUTHORED_STRING_LITERAL_BYTES
                           ? LITRYN_AUTHORED_ORIGIN_TEXT_FRAGMENT
                           : LITRYN_AUTHORED_ORIGIN_ESCAPE_PAIR,
                       (litryn_u32)context->fragments.length, &primary) != LITRYN_OK)
        {
            return context->status;
        }
        if (secondary_length != 0 &&
            add_origin(context, secondary_start, secondary_length,
                       LITRYN_AUTHORED_ORIGIN_ESCAPED_BYTE, (litryn_u32)context->fragments.length,
                       &secondary) != LITRYN_OK)
        {
            return context->status;
        }
        fragment = (litryn_authored_fragment_record){
            .primary_origin = primary,
            .secondary_origin = secondary,
            .value = value,
            .kind = kind,
        };
        if (vector_push(context, &context->fragments, &fragment) != LITRYN_OK)
        {
            return context->status;
        }
        litryn_parser_advance(&cursor, length);
        position += length;
    }
    if (prepare_node(context, syntax_node, &links) != LITRYN_OK)
    {
        return context->status;
    }
    if (append_origin(context, node->info.start, node->info.length == 0 ? 0 : 1,
                      LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER, 0) != LITRYN_OK ||
        (closed && append_origin(context, node->info.start + node->info.length - 1, 1,
                                 LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER, 0) != LITRYN_OK))
    {
        return context->status;
    }
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    if (!closed)
    {
        links.flags |= LITRYN_AUTHORED_NODE_INCOMPLETE;
    }
    if (litryn_authored_builder_add_string(
            &context->builder, (const litryn_authored_fragment_record *)context->fragments.data,
            context->fragments.length, &links, &handle) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

static litryn_result lower_number(lower_context *context, size_t syntax_node)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    litryn_authored_number_payload payload = {0};
    litryn_authored_builder_links links = {0};
    litryn_authored_handle handle;
    litryn_parser_cursor cursor;
    size_t position = node->info.start;
    size_t end = position + node->info.length;
    payload.category = node->info.kind == LITRYN_SYNTAX_INTEGER   ? LITRYN_AUTHORED_NUMBER_INTEGER
                       : node->info.kind == LITRYN_SYNTAX_DECIMAL ? LITRYN_AUTHORED_NUMBER_DECIMAL
                       : node->info.kind == LITRYN_SYNTAX_QUANTITY
                           ? LITRYN_AUTHORED_NUMBER_QUANTITY
                           : LITRYN_AUTHORED_NUMBER_PERCENTAGE;
    if (litryn_parser_cursor_init(context->source, context->revision, &cursor) != LITRYN_OK ||
        litryn_parser_cursor_seek(&cursor, position) != LITRYN_OK)
    {
        return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    record_source_scan(context, node->info.length);
    if (position < end &&
        (litryn_parser_peek(&cursor, 0) == '+' || litryn_parser_peek(&cursor, 0) == '-'))
    {
        payload.spelling_flags |= LITRYN_AUTHORED_NUMBER_HAS_SIGN;
        ++position;
        litryn_parser_advance(&cursor, 1);
    }
    while (position < end && litryn_parser_peek(&cursor, 0) >= '0' &&
           litryn_parser_peek(&cursor, 0) <= '9')
    {
        ++position;
        litryn_parser_advance(&cursor, 1);
    }
    if (position < end && litryn_parser_peek(&cursor, 0) == '.')
    {
        payload.spelling_flags |= LITRYN_AUTHORED_NUMBER_HAS_FRACTION;
        ++position;
        litryn_parser_advance(&cursor, 1);
        while (position < end && litryn_parser_peek(&cursor, 0) >= '0' &&
               litryn_parser_peek(&cursor, 0) <= '9')
        {
            ++position;
            litryn_parser_advance(&cursor, 1);
        }
    }
    if (position < end && litryn_parser_peek(&cursor, 0) == '%')
    {
        payload.spelling_flags |= LITRYN_AUTHORED_NUMBER_HAS_PERCENT;
    }
    else if (position < end)
    {
        payload.spelling_flags |= LITRYN_AUTHORED_NUMBER_HAS_UNIT;
    }
    if (prepare_node(context, syntax_node, &links) != LITRYN_OK ||
        append_origin(context, node->info.start, node->info.length, LITRYN_AUTHORED_ORIGIN_VALUE,
                      0) != LITRYN_OK ||
        append_enclosing_groups(context, syntax_node) != LITRYN_OK)
    {
        return context->status;
    }
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    if (litryn_authored_builder_add_number(&context->builder, payload, &links, &handle) !=
        LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

static litryn_authored_operator operator_from_node(lower_context *context, size_t syntax_node,
                                                   bool unary)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    if (range_equals(context, node->info.start, node->info.length, "+"))
    {
        return unary ? LITRYN_AUTHORED_OPERATOR_POSITIVE : LITRYN_AUTHORED_OPERATOR_ADD;
    }
    if (range_equals(context, node->info.start, node->info.length, "-"))
    {
        return unary ? LITRYN_AUTHORED_OPERATOR_NEGATIVE : LITRYN_AUTHORED_OPERATOR_SUBTRACT;
    }
    if (range_equals(context, node->info.start, node->info.length, "*"))
    {
        return LITRYN_AUTHORED_OPERATOR_MULTIPLY;
    }
    if (range_equals(context, node->info.start, node->info.length, "/"))
    {
        return LITRYN_AUTHORED_OPERATOR_DIVIDE;
    }
    return LITRYN_AUTHORED_OPERATOR_NONE;
}

static litryn_result add_named_node(lower_context *context, size_t syntax_node,
                                    litryn_authored_kind kind, size_t name_syntax)
{
    litryn_authored_name name = {LITRYN_AUTHORED_INDEX_NONE};
    litryn_authored_builder_links links = {0};
    litryn_authored_handle handle;
    litryn_vector_clear(&context->entries);
    if (name_syntax != LITRYN_SYNTAX_NONE && build_name(context, name_syntax, &name) != LITRYN_OK)
    {
        return context->status;
    }
    if (name_syntax != LITRYN_SYNTAX_NONE)
    {
        size_t item;
        for (item = 0; item < context->nodes[name_syntax].output_count; ++item)
        {
            const lower_item output =
                ((const lower_item *)
                     context->outputs.data)[context->nodes[name_syntax].output_start + item];
            if (output.kind == LOWER_ITEM_HANDLE &&
                append_entry(context, LITRYN_AUTHORED_ENTRY_RECOVERY, output.handle) != LITRYN_OK)
            {
                return context->status;
            }
        }
    }
    if ((name.index == LITRYN_AUTHORED_INDEX_NONE && kind == LITRYN_AUTHORED_SYMBOL) ||
        prepare_node(context, syntax_node, &links) != LITRYN_OK ||
        (name.index != LITRYN_AUTHORED_INDEX_NONE &&
         append_name_origin(context, name_syntax, LITRYN_AUTHORED_ORIGIN_NAME) != LITRYN_OK) ||
        append_enclosing_groups(context, syntax_node) != LITRYN_OK)
    {
        return context->status == LITRYN_OK ? lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT)
                                            : context->status;
    }
    links.entries = (const litryn_authored_entry *)context->entries.data;
    links.entry_count = context->entries.length;
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    if (litryn_authored_builder_add_named(&context->builder, kind, name, &links, &handle) !=
        LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

static litryn_result append_entry(lower_context *context, litryn_authored_entry_kind kind,
                                  litryn_authored_handle handle)
{
    const litryn_authored_entry entry = {
        .kind = kind,
        .target = handle,
    };
    return vector_push(context, &context->entries, &entry);
}

static litryn_result lower_named_subject(lower_context *context, size_t syntax_node);

static litryn_result lower_binding(lower_context *context, size_t syntax_node)
{
    if (named_subject(context, syntax_node))
    {
        return lower_named_subject(context, syntax_node);
    }
    const lower_syntax *node = &context->nodes[syntax_node];
    size_t child;
    size_t name_node = LITRYN_SYNTAX_NONE;
    size_t value_node = LITRYN_SYNTAX_NONE;
    size_t operator_node = LITRYN_SYNTAX_NONE;
    litryn_authored_name name = {LITRYN_AUTHORED_INDEX_NONE};
    litryn_authored_builder_links links = {0};
    litryn_authored_binding_payload payload;
    litryn_authored_handle value;
    litryn_authored_handle handle;
    litryn_vector_clear(&context->entries);
    for (child = node->first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        const litryn_syntax_kind kind = context->nodes[child].info.kind;
        if (kind == LITRYN_SYNTAX_NAME && name_node == LITRYN_SYNTAX_NONE)
        {
            name_node = child;
        }
        else if (kind == LITRYN_SYNTAX_TOKEN &&
                 byte_at(context, context->nodes[child].info.start) == ':')
        {
            operator_node = child;
        }
        else if (kind == LITRYN_SYNTAX_MISSING &&
                 missing_kind(&context->nodes[child]) == LITRYN_AUTHORED_MISSING_NAME)
        {
            litryn_authored_handle missing;
            if (single_child_handle(context, child, &missing) &&
                append_entry(context, LITRYN_AUTHORED_ENTRY_RECOVERY, missing) != LITRYN_OK)
            {
                return context->status;
            }
        }
        else if (context->nodes[child].output_count != 0)
        {
            value_node = child;
        }
    }
    if (name_node != LITRYN_SYNTAX_NONE && build_name(context, name_node, &name) != LITRYN_OK)
    {
        return context->status;
    }
    if (value_node == LITRYN_SYNTAX_NONE ||
        semantic_value_handle(context, value_node, &value) != LITRYN_OK ||
        append_entry(context, LITRYN_AUTHORED_ENTRY_VALUE, value) != LITRYN_OK ||
        prepare_node(context, syntax_node, &links) != LITRYN_OK)
    {
        return context->status == LITRYN_OK ? lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT)
                                            : context->status;
    }
    if (name_node != LITRYN_SYNTAX_NONE &&
        append_name_origin(context, name_node, LITRYN_AUTHORED_ORIGIN_NAME) != LITRYN_OK)
    {
        return context->status;
    }
    if (operator_node != LITRYN_SYNTAX_NONE &&
        append_name_origin(context, operator_node, LITRYN_AUTHORED_ORIGIN_OPERATOR) != LITRYN_OK)
    {
        return context->status;
    }
    if (append_name_origin(context, value_node, LITRYN_AUTHORED_ORIGIN_VALUE) != LITRYN_OK)
    {
        return context->status;
    }
    if (node->parent != LITRYN_SYNTAX_NONE &&
        context->nodes[node->parent].info.kind == LITRYN_SYNTAX_ARGUMENTS &&
        append_origin(context, node->info.start, node->info.length, LITRYN_AUTHORED_ORIGIN_ARGUMENT,
                      0) != LITRYN_OK)
    {
        return context->status;
    }
    /* A construct's subject written twice is the construct's problem (lower_construct), so a call
     * in text stands in whole. */
    if (names_subject(context, syntax_node) &&
        subject_argument(context, node->parent) != syntax_node &&
        (context->nodes[node->parent].parent == LITRYN_SYNTAX_NONE ||
         context->nodes[context->nodes[node->parent].parent].info.kind !=
             LITRYN_SYNTAX_CONSTRUCT) &&
        append_lowering_issue(context, node->info.start, node->info.length,
                              LITRYN_AUTHORED_LOWERING_SUBJECT_TWICE) != LITRYN_OK)
    {
        return context->status;
    }
    links.entries = (const litryn_authored_entry *)context->entries.data;
    links.entry_count = context->entries.length;
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    links.issues = (const litryn_authored_builder_issue *)context->issues.data;
    links.issue_count = context->issues.length;
    payload.name = name.index;
    if (litryn_authored_builder_add_binding(&context->builder, LITRYN_AUTHORED_BINDING, payload,
                                            &links, &handle) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

static litryn_result lower_entries_container(lower_context *context, size_t syntax_node,
                                             litryn_authored_kind kind,
                                             litryn_authored_entry_kind entry_kind, bool values)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    size_t child;
    litryn_authored_builder_links links = {0};
    litryn_authored_handle handle;
    litryn_vector_clear(&context->entries);
    for (child = node->first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        size_t item;
        for (item = 0; item < context->nodes[child].output_count; ++item)
        {
            const lower_item output =
                ((const lower_item *)
                     context->outputs.data)[context->nodes[child].output_start + item];
            litryn_authored_handle target;
            if (output.kind != LOWER_ITEM_HANDLE)
            {
                continue;
            }
            target = output.handle;
            if (values && context->nodes[child].info.kind == LITRYN_SYNTAX_CONTENT &&
                make_content_value(context, child, target, &target) != LITRYN_OK)
            {
                return context->status;
            }
            if (kind == LITRYN_AUTHORED_SEQUENCE &&
                context->nodes[child].info.kind == LITRYN_SYNTAX_BINDING &&
                make_invalid_wrapper(context, child, LITRYN_AUTHORED_INVALID_DOMAIN_VALUE, target,
                                     &target) != LITRYN_OK)
            {
                return context->status;
            }
            if (kind == LITRYN_AUTHORED_RECORD &&
                context->nodes[child].info.kind != LITRYN_SYNTAX_BINDING &&
                context->nodes[child].info.kind != LITRYN_SYNTAX_ERROR &&
                context->nodes[child].info.kind != LITRYN_SYNTAX_MISSING &&
                make_invalid_wrapper(context, child, LITRYN_AUTHORED_INVALID_DOMAIN_FIELD, target,
                                     &target) != LITRYN_OK)
            {
                return context->status;
            }
            if (append_entry(context, entry_kind, target) != LITRYN_OK)
            {
                return context->status;
            }
        }
    }
    if (prepare_node(context, syntax_node, &links) != LITRYN_OK)
    {
        return context->status;
    }
    {
        size_t token = child_of_kind(context, syntax_node, LITRYN_SYNTAX_TOKEN, 0);
        size_t last = token;
        for (child = node->first_child; child != LITRYN_SYNTAX_NONE;
             child = context->nodes[child].next_sibling)
        {
            if (context->nodes[child].info.kind == LITRYN_SYNTAX_TOKEN)
            {
                last = child;
            }
        }
        if (token != LITRYN_SYNTAX_NONE &&
            append_name_origin(context, token, LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER) != LITRYN_OK)
        {
            return context->status;
        }
        if (last != LITRYN_SYNTAX_NONE && last != token &&
            append_name_origin(context, last, LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER) != LITRYN_OK)
        {
            return context->status;
        }
    }
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    links.entries = (const litryn_authored_entry *)context->entries.data;
    links.entry_count = context->entries.length;
    if (litryn_authored_builder_add_plain(&context->builder, kind, &links, &handle) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

static litryn_result lower_expression_operator(lower_context *context, size_t syntax_node,
                                               litryn_authored_kind kind)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    size_t child;
    size_t operator_node = LITRYN_SYNTAX_NONE;
    litryn_authored_builder_links links = {0};
    litryn_authored_handle handle;
    litryn_authored_operator operator_kind;
    litryn_vector_clear(&context->entries);
    for (child = node->first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        litryn_authored_handle operand;
        if (context->nodes[child].info.kind == LITRYN_SYNTAX_OPERATOR)
        {
            operator_node = child;
        }
        else if (single_child_handle(context, child, &operand) &&
                 append_entry(context, LITRYN_AUTHORED_ENTRY_OPERAND, operand) != LITRYN_OK)
        {
            return context->status;
        }
    }
    operator_kind = operator_node == LITRYN_SYNTAX_NONE
                        ? LITRYN_AUTHORED_OPERATOR_NONE
                        : operator_from_node(context, operator_node, kind == LITRYN_AUTHORED_UNARY);
    if (operator_kind == LITRYN_AUTHORED_OPERATOR_NONE)
    {
        return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    if (prepare_node(context, syntax_node, &links) != LITRYN_OK ||
        append_name_origin(context, operator_node, LITRYN_AUTHORED_ORIGIN_OPERATOR) != LITRYN_OK ||
        append_enclosing_groups(context, syntax_node) != LITRYN_OK)
    {
        return context->status;
    }
    links.entries = (const litryn_authored_entry *)context->entries.data;
    links.entry_count = context->entries.length;
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    if (litryn_authored_builder_add_expression(&context->builder, kind, operator_kind, &links,
                                               &handle) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

static litryn_result lower_string_named_scalar(lower_context *context, size_t syntax_node)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    litryn_authored_builder_links links = {0};
    litryn_authored_handle handle;
    litryn_u32 value;
    litryn_authored_kind kind;
    if (node->info.kind == LITRYN_SYNTAX_BOOLEAN)
    {
        kind = LITRYN_AUTHORED_BOOLEAN_LITERAL;
        value = range_equals(context, node->info.start, node->info.length, "true") ? 1u : 0u;
    }
    else
    {
        kind = LITRYN_AUTHORED_SENTINEL_LITERAL;
        value = LITRYN_AUTHORED_SENTINEL_NONE;
    }
    if (prepare_node(context, syntax_node, &links) != LITRYN_OK ||
        append_origin(context, node->info.start, node->info.length, LITRYN_AUTHORED_ORIGIN_VALUE,
                      0) != LITRYN_OK ||
        append_enclosing_groups(context, syntax_node) != LITRYN_OK)
    {
        return context->status;
    }
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    if (litryn_authored_builder_add_scalar(&context->builder, kind, value, &links, &handle) !=
        LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

static litryn_authored_core_form core_form(const lower_context *context, size_t qualified)
{
    const lower_syntax *node = &context->nodes[qualified];
    const size_t name = child_of_kind(context, qualified, LITRYN_SYNTAX_NAME, 0);
    if (name == LITRYN_SYNTAX_NONE ||
        child_of_kind(context, qualified, LITRYN_SYNTAX_NAME, 1) != LITRYN_SYNTAX_NONE)
    {
        return LITRYN_AUTHORED_CORE_NONE;
    }
#define CORE(text, flow, syntax, value) \
    if (range_equals(context, context->nodes[name].info.start, context->nodes[name].info.length, \
                     text)) \
    { \
        return LITRYN_AUTHORED_CORE_##value; \
    }
    LITRYN_COMMAND_CATALOG(CORE)
#undef CORE
    (void)node;
    return LITRYN_AUTHORED_CORE_NONE;
}

/* The subject's name of the built-in command whose argument list holds `argument` (LANGUAGE §2),
 * NULL when no built-in command with a subject owns the list `argument` stands in. */
static const char *subject_name(const lower_context *context, size_t argument)
{
    const size_t list = context->nodes[argument].parent;
    if (list == LITRYN_SYNTAX_NONE || context->nodes[list].info.kind != LITRYN_SYNTAX_ARGUMENTS)
    {
        return NULL;
    }
    const size_t owner = context->nodes[list].parent;
    if (owner == LITRYN_SYNTAX_NONE || context->nodes[owner].info.kind != LITRYN_SYNTAX_CONSTRUCT)
    {
        return NULL;
    }
    const size_t qualified = child_of_kind(context, owner, LITRYN_SYNTAX_QUALIFIED_NAME, 0);
    const size_t name = qualified == LITRYN_SYNTAX_NONE
                            ? LITRYN_SYNTAX_NONE
                            : child_of_kind(context, qualified, LITRYN_SYNTAX_NAME, 0);
    unsigned char bytes[24];
    if (name == LITRYN_SYNTAX_NONE ||
        child_of_kind(context, qualified, LITRYN_SYNTAX_NAME, 1) != LITRYN_SYNTAX_NONE ||
        context->nodes[name].info.length > sizeof(bytes))
    {
        return NULL;
    }
    const size_t length = context->nodes[name].info.length;
    for (size_t i = 0; i < length; ++i)
    {
        const int byte = byte_at(context, context->nodes[name].info.start + i);
        if (byte < 0)
        {
            return NULL;
        }
        bytes[i] = (unsigned char)byte;
    }
    const char *subject = litryn_command_subject(bytes, length);
    return subject != NULL && subject[0] != '\0' ? subject : NULL;
}

/* Whether `argument` is a binding spelled as its call's subject: `id: wall` on `\\figure`. */
static bool names_subject(const lower_context *context, size_t argument)
{
    if (context->nodes[argument].info.kind != LITRYN_SYNTAX_BINDING)
    {
        return false;
    }
    const char *subject = subject_name(context, argument);
    const size_t key = child_of_kind(context, argument, LITRYN_SYNTAX_NAME, 0);
    return subject != NULL && key != LITRYN_SYNTAX_NONE &&
           range_equals(context, context->nodes[key].info.start, context->nodes[key].info.length,
                        subject);
}

/* A call's subject (LANGUAGE §2): its first argument when written without a name, otherwise its
 * first binding spelled as the subject's name, wherever it stands; LITRYN_SYNTAX_NONE for none.
 * Another binding spelled so names the subject twice. */
static size_t subject_argument(const lower_context *context, size_t list)
{
    bool first = true;
    for (size_t child = context->nodes[list].first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        const litryn_syntax_kind kind = context->nodes[child].info.kind;
        if (kind == LITRYN_SYNTAX_POSITIONAL_ARGUMENT && first)
        {
            return child;
        }
        if (kind == LITRYN_SYNTAX_POSITIONAL_ARGUMENT || kind == LITRYN_SYNTAX_BINDING)
        {
            if (names_subject(context, child))
            {
                return child;
            }
            first = false;
        }
    }
    return LITRYN_SYNTAX_NONE;
}

/* Whether `argument` is its call's subject written by name, which lowers as the subject written
 * first without it: one authored form for both spellings. */
static bool named_subject(const lower_context *context, size_t argument)
{
    return names_subject(context, argument) &&
           subject_argument(context, context->nodes[argument].parent) == argument;
}

/* Whether a call is a selector, naming the elements it matches rather than making one: the value
 * of `\\style`'s `for:`, `\\contents`'s subject, written first, or `\\ref`'s target, a heading
 * kind for a running head. Lowering gives it no core form, so `\\heading` there is never a
 * heading. */
static bool selector_site(const lower_context *context, size_t syntax_node)
{
    size_t site = context->nodes[syntax_node].parent;
    for (unsigned climb = 0; site != LITRYN_SYNTAX_NONE && climb < 3 &&
                             context->nodes[site].info.kind != LITRYN_SYNTAX_BINDING &&
                             context->nodes[site].info.kind != LITRYN_SYNTAX_POSITIONAL_ARGUMENT;
         ++climb)
    {
        site = context->nodes[site].parent;
    }
    if (site == LITRYN_SYNTAX_NONE ||
        (context->nodes[site].info.kind != LITRYN_SYNTAX_BINDING &&
         context->nodes[site].info.kind != LITRYN_SYNTAX_POSITIONAL_ARGUMENT))
    {
        return false;
    }
    const bool positional = context->nodes[site].info.kind == LITRYN_SYNTAX_POSITIONAL_ARGUMENT ||
                            named_subject(context, site);
    size_t key = LITRYN_SYNTAX_NONE;
    if (!positional)
    {
        key = child_of_kind(context, site, LITRYN_SYNTAX_QUALIFIED_NAME, 0);
        key = key != LITRYN_SYNTAX_NONE ? child_of_kind(context, key, LITRYN_SYNTAX_NAME, 0)
                                        : child_of_kind(context, site, LITRYN_SYNTAX_NAME, 0);
        if (key == LITRYN_SYNTAX_NONE)
        {
            return false;
        }
    }
    size_t owner = context->nodes[site].parent;
    while (owner != LITRYN_SYNTAX_NONE &&
           context->nodes[owner].info.kind != LITRYN_SYNTAX_CONSTRUCT)
    {
        owner = context->nodes[owner].parent;
    }
    if (owner == LITRYN_SYNTAX_NONE)
    {
        return false;
    }
    const size_t qualified = child_of_kind(context, owner, LITRYN_SYNTAX_QUALIFIED_NAME, 0);
    const size_t name = qualified == LITRYN_SYNTAX_NONE
                            ? LITRYN_SYNTAX_NONE
                            : child_of_kind(context, qualified, LITRYN_SYNTAX_NAME, 0);
    if (name == LITRYN_SYNTAX_NONE ||
        child_of_kind(context, qualified, LITRYN_SYNTAX_NAME, 1) != LITRYN_SYNTAX_NONE)
    {
        return false;
    }
    const lower_syntax *n = &context->nodes[name];
    if (range_equals(context, n->info.start, n->info.length, "contents") ||
        range_equals(context, n->info.start, n->info.length, "ref"))
    {
        return positional;
    }
    /* A style's `for:` selector and its counter's `reset-at: \\heading(level: k)` name elements. */
    if (positional || !range_equals(context, n->info.start, n->info.length, "style"))
    {
        return false;
    }
    const lower_syntax *k = &context->nodes[key];
    return range_equals(context, k->info.start, k->info.length, "for") ||
           range_equals(context, k->info.start, k->info.length, "reset-at");
}

/* Whether a sibling is line-neutral beside a heading: trivia, comments and raw
 * horizontal whitespace. A soft newline ends the heading's physical line. */
static bool heading_neutral(const lower_context *context, size_t node)
{
    const lower_syntax *n = &context->nodes[node];
    if (n->info.kind == LITRYN_SYNTAX_TRIVIA || n->info.kind == LITRYN_SYNTAX_COMMENT)
    {
        return true;
    }
    if (n->info.kind != LITRYN_SYNTAX_RAW_CONTENT)
    {
        return false;
    }
    record_source_scan(context, n->info.length);
    for (size_t i = 0; i < n->info.length; ++i)
    {
        const int c = byte_at(context, n->info.start + i);
        if (c != ' ' && c != '\t')
        {
            return false;
        }
    }
    return true;
}

/* Whether a node stands alone on its physical line(s) among the inline children of a \\block's
 * body, which holds blocks (LANGUAGE §6): only blank text beside it, up to a line break, a
 * blank line or the body's braces. */
static bool alone_in_block(const lower_context *context, size_t content, size_t syntax_node)
{
    bool before = true, line = true;
    for (size_t child = context->nodes[content].first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        const litryn_syntax_kind kind = context->nodes[child].info.kind;
        if (child == syntax_node)
        {
            if (!line)
            {
                return false;
            }
            before = false;
        }
        else if (kind == LITRYN_SYNTAX_SOFT_NEWLINE || kind == LITRYN_SYNTAX_BLANK_LINE ||
                 kind == LITRYN_SYNTAX_TOKEN || kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT)
        {
            /* A standalone construct stands on its own lines, its newline in its trivia. */
            if (!before)
            {
                return true;
            }
            line = true;
        }
        else if (!heading_neutral(context, child))
        {
            if (!before)
            {
                return false;
            }
            line = false;
        }
    }
    return !before;
}

/* The parser admits text in a binding only for a page's header and footer,
 * directly or by page key. Any other braced value has a CONTENT_VALUE error. */
static bool bound_text(const lower_context *context, size_t content)
{
    const lower_syntax *n = context->nodes + content;
    return n->info.kind == LITRYN_SYNTAX_CONTENT && !(n->info.flags & LITRYN_SYNTAX_FLAG_ERROR) &&
           n->parent != LITRYN_SYNTAX_NONE &&
           context->nodes[n->parent].info.kind == LITRYN_SYNTAX_BINDING;
}

/* A block or list within the value still belongs to that same, single place. */
static bool inside_bound_text(const lower_context *context, size_t syntax_node)
{
    for (size_t at = context->nodes[syntax_node].parent; at != LITRYN_SYNTAX_NONE;
         at = context->nodes[at].parent)
    {
        if (bound_text(context, at))
        {
            return true;
        }
    }
    return false;
}

/* Whether a block stands in a text receiver (LANGUAGE "Where blocks stand").
 * A block visual must also stand alone on its lines. */
static bool block_site(const lower_context *context, size_t syntax_node, bool anywhere)
{
    size_t paragraph = context->nodes[syntax_node].parent;
    if (paragraph == LITRYN_SYNTAX_NONE)
    {
        return false;
    }
    if (context->nodes[paragraph].info.kind == LITRYN_SYNTAX_CONTENT)
    {
        /* A \\block's or a note's body is inline Content that holds blocks. */
        const size_t owner = context->nodes[paragraph].parent;
        const size_t name = owner == LITRYN_SYNTAX_NONE
                                ? LITRYN_SYNTAX_NONE
                                : child_of_kind(context, owner, LITRYN_SYNTAX_QUALIFIED_NAME, 0);
        const litryn_authored_core_form core =
            name == LITRYN_SYNTAX_NONE ? LITRYN_AUTHORED_CORE_NONE : core_form(context, name);
        return owner != LITRYN_SYNTAX_NONE &&
               context->nodes[owner].info.kind == LITRYN_SYNTAX_CONSTRUCT &&
               (core == LITRYN_AUTHORED_CORE_BLOCK || litryn_authored_core_note(core)) &&
               (anywhere || alone_in_block(context, paragraph, syntax_node));
    }
    /* Every block but an anchored block visual (`anywhere`) stands anywhere among its text, where
     * its lines break never mattering (LANGUAGE §1 P9, §12 "Paragraphs"): a heading, \\block,
     * \\contents or \\endnotes ends the paragraph before it and starts a new one after it. An
     * anchored block visual stands alone on its lines. */
    if (context->nodes[paragraph].info.kind == LITRYN_SYNTAX_PARAGRAPH)
    {
        bool before = true, line = true;
        for (size_t child = anywhere ? LITRYN_SYNTAX_NONE : context->nodes[paragraph].first_child;
             child != LITRYN_SYNTAX_NONE; child = context->nodes[child].next_sibling)
        {
            const litryn_syntax_kind kind = context->nodes[child].info.kind;
            if (child == syntax_node)
            {
                if (!line)
                {
                    return false;
                }
                before = false;
                continue;
            }
            if (kind == LITRYN_SYNTAX_SOFT_NEWLINE)
            {
                if (!before)
                {
                    break;
                }
                line = true;
            }
            else if (!heading_neutral(context, child))
            {
                if (!before)
                {
                    return false;
                }
                line = false;
            }
        }
    }
    else if (context->nodes[paragraph].info.kind != LITRYN_SYNTAX_STANDALONE_CONSTRUCT)
    {
        return false;
    }
    const size_t container = context->nodes[paragraph].parent;
    if (container == LITRYN_SYNTAX_NONE ||
        context->nodes[container].info.kind == LITRYN_SYNTAX_SOURCE)
    {
        return container != LITRYN_SYNTAX_NONE;
    }
    if (context->nodes[container].info.kind != LITRYN_SYNTAX_CONTENT)
    {
        return false;
    }
    const size_t owner = context->nodes[container].parent;
    if (owner == LITRYN_SYNTAX_NONE || context->nodes[owner].info.kind != LITRYN_SYNTAX_CONSTRUCT)
    {
        return bound_text(context, container);
    }
    const size_t name = child_of_kind(context, owner, LITRYN_SYNTAX_QUALIFIED_NAME, 0);
    const litryn_authored_core_form core =
        name == LITRYN_SYNTAX_NONE ? LITRYN_AUTHORED_CORE_NONE : core_form(context, name);
    /* A text owner's Content, a \\block's, an item's, a table's \\cell's or a note's. */
    return core == LITRYN_AUTHORED_CORE_NONE || core == LITRYN_AUTHORED_CORE_BLOCK ||
           core == LITRYN_AUTHORED_CORE_ITEM || core == LITRYN_AUTHORED_CORE_CELL ||
           litryn_authored_core_note(core);
}

/* The core form of the construct whose Content holds this one, through the
 * inline paragraph envelope. */
static litryn_authored_core_form enclosing_core(const lower_context *context, size_t syntax_node)
{
    size_t at = context->nodes[syntax_node].parent;
    if (at != LITRYN_SYNTAX_NONE &&
        (context->nodes[at].info.kind == LITRYN_SYNTAX_PARAGRAPH ||
         context->nodes[at].info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT))
    {
        at = context->nodes[at].parent;
    }
    if (at == LITRYN_SYNTAX_NONE || context->nodes[at].info.kind != LITRYN_SYNTAX_CONTENT)
    {
        return LITRYN_AUTHORED_CORE_NONE;
    }
    at = context->nodes[at].parent;
    if (at == LITRYN_SYNTAX_NONE || context->nodes[at].info.kind != LITRYN_SYNTAX_CONSTRUCT)
    {
        return LITRYN_AUTHORED_CORE_NONE;
    }
    const size_t name = child_of_kind(context, at, LITRYN_SYNTAX_QUALIFIED_NAME, 0);
    return name == LITRYN_SYNTAX_NONE ? LITRYN_AUTHORED_CORE_NONE : core_form(context, name);
}

/* Whether a construct stands inside a \\footnote's or \\endnote's body: notes do not nest. */
static bool inside_note(const lower_context *context, size_t syntax_node)
{
    for (size_t at = context->nodes[syntax_node].parent; at != LITRYN_SYNTAX_NONE;
         at = context->nodes[at].parent)
    {
        if (context->nodes[at].info.kind != LITRYN_SYNTAX_CONSTRUCT)
        {
            continue;
        }
        const size_t name = child_of_kind(context, at, LITRYN_SYNTAX_QUALIFIED_NAME, 0);
        if (name != LITRYN_SYNTAX_NONE && litryn_authored_core_note(core_form(context, name)))
        {
            return true;
        }
    }
    return false;
}

/* `\\image`, `\\group` or a drawn shape: in a figure's body, the figure's picture (LANGUAGE
 * §8), and in a story's text an anchored visual (anchored_visual). */
static bool figure_visual_name(const lower_context *context, size_t qualified)
{
    const size_t name = child_of_kind(context, qualified, LITRYN_SYNTAX_NAME, 0);
    if (name == LITRYN_SYNTAX_NONE ||
        child_of_kind(context, qualified, LITRYN_SYNTAX_NAME, 1) != LITRYN_SYNTAX_NONE)
    {
        return false;
    }
    static const char *const visuals[] = {"image", "group", "rectangle", "ellipse", "line",
                                          "path",  "union", "intersect", "subtract"};
    const litryn_syntax_node_info info = context->nodes[name].info;
    for (size_t k = 0; k < sizeof(visuals) / sizeof(visuals[0]); ++k)
    {
        if (range_equals(context, info.start, info.length, visuals[k]))
        {
            return true;
        }
    }
    return false;
}

/* Whether `qualified` names a page, a group or an artwork, whose bodies are trees. */
static bool tree_name(const lower_context *context, size_t qualified)
{
    static const char *const trees[] = {"page", "group", "artwork"};
    const size_t word = child_of_kind(context, qualified, LITRYN_SYNTAX_NAME, 0);
    if (word == LITRYN_SYNTAX_NONE ||
        child_of_kind(context, qualified, LITRYN_SYNTAX_NAME, 1) != LITRYN_SYNTAX_NONE)
    {
        return false;
    }
    for (size_t k = 0; k < sizeof(trees) / sizeof(trees[0]); ++k)
    {
        if (range_equals(context, context->nodes[word].info.start, context->nodes[word].info.length,
                         trees[k]))
        {
            return true;
        }
    }
    return false;
}

/* Whether call `construct`, a name no native form has, is an artwork's use whose body is text
 * (LANGUAGE §3, "Names in use"): one written in a `\\page`'s, `\\group`'s or `\\artwork`'s
 * body, or an entry of a `decorations:` list. Its body is shown at the artwork frame's `\\body`,
 * so a visual there stands in that text as in a story's (anchored_visual). */
static bool use_in_tree(const lower_context *context, size_t construct)
{
    size_t inner = LITRYN_SYNTAX_NONE;
    size_t from = construct;
    for (size_t at = context->nodes[construct].parent; at != LITRYN_SYNTAX_NONE;
         inner = from, from = at, at = context->nodes[at].parent)
    {
        if (context->nodes[at].info.kind != LITRYN_SYNTAX_CONSTRUCT)
        {
            continue;
        }
        if (context->nodes[from].info.kind == LITRYN_SYNTAX_ARGUMENTS)
        {
            const size_t name = inner != LITRYN_SYNTAX_NONE &&
                                        context->nodes[inner].info.kind == LITRYN_SYNTAX_BINDING
                                    ? child_of_kind(context, inner, LITRYN_SYNTAX_NAME, 0)
                                    : LITRYN_SYNTAX_NONE;
            return name != LITRYN_SYNTAX_NONE &&
                   range_equals(context, context->nodes[name].info.start,
                                context->nodes[name].info.length, "decorations");
        }
        const size_t owner = child_of_kind(context, at, LITRYN_SYNTAX_QUALIFIED_NAME, 0);
        return context->nodes[from].info.kind == LITRYN_SYNTAX_CONTENT &&
               owner != LITRYN_SYNTAX_NONE && tree_name(context, owner);
    }
    return false;
}

/* Whether call `syntax_node` stands in a story's text (LANGUAGE §5): its nearest enclosing
 * declaration is a paginate's, a story's or a frame's text, a header's or footer's, or an artwork
 * use's body (use_in_tree), through native scopes only; never inside a visual, a page, an artwork
 * or another call's body or argument. */
static bool text_site(const lower_context *context, size_t syntax_node)
{
    static const char *const texts[] = {"paginate", "story", "frame"};
    bool braced = false; /* Between the call and the construct reached, some text in braces. */
    for (size_t from = syntax_node, at = context->nodes[syntax_node].parent;
         at != LITRYN_SYNTAX_NONE; from = at, at = context->nodes[at].parent)
    {
        braced = braced || context->nodes[from].info.kind == LITRYN_SYNTAX_CONTENT;
        if (context->nodes[at].info.kind != LITRYN_SYNTAX_CONSTRUCT)
        {
            continue;
        }
        if (context->nodes[from].info.kind != LITRYN_SYNTAX_CONTENT)
        {
            /* In an option's value, not a body: a clip, mask or shape value is no text; a header's
             * or footer's text, the one value in braces, is. */
            return braced;
        }
        braced = false;
        const size_t owner = child_of_kind(context, at, LITRYN_SYNTAX_QUALIFIED_NAME, 0);
        if (owner == LITRYN_SYNTAX_NONE)
        {
            return false;
        }
        if (core_form(context, owner) != LITRYN_AUTHORED_CORE_NONE)
        {
            continue; /* A native scope: a block, heading, item, cell, note. */
        }
        const size_t word = child_of_kind(context, owner, LITRYN_SYNTAX_NAME, 0);
        if (word != LITRYN_SYNTAX_NONE &&
            child_of_kind(context, owner, LITRYN_SYNTAX_NAME, 1) == LITRYN_SYNTAX_NONE)
        {
            for (size_t k = 0; k < sizeof(texts) / sizeof(texts[0]); ++k)
            {
                if (range_equals(context, context->nodes[word].info.start,
                                 context->nodes[word].info.length, texts[k]))
                {
                    return true;
                }
            }
        }
        /* A shape in a page's, group's or artwork's own body is that tree's child. */
        return !tree_name(context, owner) && !figure_visual_name(context, owner) &&
               use_in_tree(context, at);
    }
    return false;
}

/* A built-in visual written in a story's text (text_site): `\\image`, `\\group` or a drawn
 * shape (`\\rectangle`, `\\ellipse`, `\\line`, `\\path`, `\\union`, `\\intersect`,
 * `\\subtract`). A figure's picture is the same names (figure_visual_name). */
static bool anchored_visual(const lower_context *context, size_t syntax_node, size_t qualified)
{
    return figure_visual_name(context, qualified) && text_site(context, syntax_node);
}

/* Whether an anchored visual, or any other call in text, is written `anchor: above`, `top` or
 * `bottom`, on its own lines; with no anchor or any other word it is set where it stands
 * (`inline`, LANGUAGE §5), a margin note (`outside`, `inside`) beside the line it stands in, and
 * typography reads the word. A call's name is read before any declaration is known, so the word
 * sets where it stands whatever it calls: an artwork's use is anchored as a group is. */
static bool anchored_block(const lower_context *context, size_t syntax_node)
{
    const size_t arguments = child_of_kind(context, syntax_node, LITRYN_SYNTAX_ARGUMENTS, 0);
    if (arguments == LITRYN_SYNTAX_NONE)
    {
        return false;
    }
    for (size_t child = context->nodes[arguments].first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        const size_t name = context->nodes[child].info.kind == LITRYN_SYNTAX_BINDING
                                ? child_of_kind(context, child, LITRYN_SYNTAX_NAME, 0)
                                : LITRYN_SYNTAX_NONE;
        if (name == LITRYN_SYNTAX_NONE || !range_equals(context, context->nodes[name].info.start,
                                                        context->nodes[name].info.length, "anchor"))
        {
            continue;
        }
        const size_t value = child_of_kind(context, child, LITRYN_SYNTAX_SYMBOL, 0);
        if (value == LITRYN_SYNTAX_NONE)
        {
            return false;
        }
        const size_t start = context->nodes[value].info.start;
        const size_t length = context->nodes[value].info.length;
        return range_equals(context, start, length, "above") ||
               range_equals(context, start, length, "top") ||
               range_equals(context, start, length, "bottom");
    }
    return false;
}

static bool root_document_site(const lower_context *context, size_t syntax_node)
{
    const size_t wrapper = context->nodes[syntax_node].parent;
    return wrapper != LITRYN_SYNTAX_NONE &&
           context->nodes[wrapper].info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT &&
           context->nodes[wrapper].parent == 0;
}

/* Sort source-backed option names without evaluating values or copying source.
 * Bottom-up merge sorting bounds comparisons even for adversarial name lists. */
static int option_name_compare(lower_context *context, size_t left, size_t right)
{
    const litryn_syntax_node_info a = context->nodes[left].info;
    const litryn_syntax_node_info b = context->nodes[right].info;
    litryn_parser_cursor x;
    litryn_parser_cursor y;
    litryn_result status = litryn_parser_cursor_init(context->source, context->revision, &x);
    if (status == LITRYN_OK)
    {
        status = litryn_parser_cursor_init(context->source, context->revision, &y);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_parser_cursor_seek(&x, a.start);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_parser_cursor_seek(&y, b.start);
    }
    if (status != LITRYN_OK)
    {
        lower_fail(context, status);
        return 0;
    }
    const size_t length = a.length < b.length ? a.length : b.length;
    for (size_t i = 0; i < length; ++i)
    {
        const int av = litryn_parser_peek(&x, 0);
        const int bv = litryn_parser_peek(&y, 0);
        if (av != bv)
        {
            record_source_scan(context, i + 1);
            record_source_scan(context, i + 1);
            return av < bv ? -1 : 1;
        }
        litryn_parser_advance(&x, 1);
        litryn_parser_advance(&y, 1);
    }
    record_source_scan(context, length);
    record_source_scan(context, length);
    return a.length == b.length ? 0 : a.length < b.length ? -1 : 1;
}

static litryn_result named_arguments(lower_context *context, size_t syntax_node, bool style)
{
    const size_t args = child_of_kind(context, syntax_node, LITRYN_SYNTAX_ARGUMENTS, 0);
    if (args == LITRYN_SYNTAX_NONE)
    {
        return LITRYN_OK;
    }
    size_t count = 0;
    bool first = true;
    for (size_t child = context->nodes[args].first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        const lower_syntax *item = &context->nodes[child];
        const bool argument = item->info.kind == LITRYN_SYNTAX_BINDING ||
                              item->info.kind == LITRYN_SYNTAX_POSITIONAL_ARGUMENT;
        /* A subject, written first without its name: a format's or block's style, an id, a
         * link's address, a \\color's colour. Its reader refuses, located, a value it does not
         * take or a command that has no subject. */
        const bool subject = style && first && item->info.kind == LITRYN_SYNTAX_POSITIONAL_ARGUMENT;
        first = first && !argument;
        if (item->info.kind == LITRYN_SYNTAX_BINDING && !names_subject(context, child))
        {
            ++count; /* A subject written by name is no option; written twice, its own issue. */
        }
        else if (subject)
        {
            continue;
        }
        else if (item->info.kind == LITRYN_SYNTAX_POSITIONAL_ARGUMENT &&
                 append_lowering_issue(context, item->info.start, item->info.length,
                                       (style ? LITRYN_AUTHORED_LOWERING_STYLE_ARGUMENT
                                              : LITRYN_AUTHORED_LOWERING_CONFIGURATION_ARGUMENT)) !=
                     LITRYN_OK)
        {
            return context->status;
        }
    }
    if (count < 2)
    {
        return LITRYN_OK;
    }
    if (count > SIZE_MAX / (2 * sizeof(size_t)))
    {
        return lower_fail(context, LITRYN_ERROR_OVERFLOW);
    }
    const size_t bytes = count * 2 * sizeof(size_t);
    size_t *storage = NULL;
    litryn_result status =
        litryn_allocate(context->allocator, bytes, alignof(size_t), (void **)&storage);
    if (status != LITRYN_OK)
    {
        return lower_fail(context, status);
    }
    size_t *names = storage;
    size_t *scratch = storage + count;
    count = 0;
    for (size_t child = context->nodes[args].first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        if (context->nodes[child].info.kind != LITRYN_SYNTAX_BINDING ||
            names_subject(context, child))
        {
            continue;
        }
        const size_t name = child_of_kind(context, child, LITRYN_SYNTAX_NAME, 0);
        if (name != LITRYN_SYNTAX_NONE)
        {
            names[count++] = name;
        }
    }
    for (size_t width = 1; width < count; width *= 2)
    {
        for (size_t start = 0; start < count;)
        {
            const size_t mid = count - start < width ? count : start + width;
            const size_t end = count - mid < width ? count : mid + width;
            size_t a = start;
            size_t b = mid;
            for (size_t out = start; out < end; ++out)
            {
                scratch[out] =
                    a < mid && (b == end || option_name_compare(context, names[a], names[b]) <= 0)
                        ? names[a++]
                        : names[b++];
            }
            start = end;
        }
        size_t *swap = names;
        names = scratch;
        scratch = swap;
        if (width > count / 2)
        {
            break;
        }
    }
    for (size_t i = 0; context->status == LITRYN_OK && i < count; ++i)
    {
        if ((i != 0 && option_name_compare(context, names[i - 1], names[i]) == 0) ||
            (i + 1 < count && option_name_compare(context, names[i], names[i + 1]) == 0))
        {
            const litryn_syntax_node_info name = context->nodes[names[i]].info;
            append_lowering_issue(context, name.start, name.length,
                                  style ? LITRYN_AUTHORED_LOWERING_STYLE_DUPLICATE
                                        : LITRYN_AUTHORED_LOWERING_CONFIGURATION_DUPLICATE);
        }
    }
    litryn_deallocate(context->allocator, storage, bytes, alignof(size_t));
    return context->status;
}

/* The body, delimiter and payload origins of one Lua body, for \lua and \command. */
static litryn_result lua_body_origins(lower_context *context, size_t body)
{
    const size_t open = child_of_kind(context, body, LITRYN_SYNTAX_TOKEN, 0);
    const size_t close = child_of_kind(context, body, LITRYN_SYNTAX_TOKEN, 1);
    const size_t bytes = child_of_kind(context, body, LITRYN_SYNTAX_LUA_PAYLOAD, 0);
    if (open == LITRYN_SYNTAX_NONE || context->nodes[open].info.length != 1)
    {
        return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    if (append_name_origin(context, body, LITRYN_AUTHORED_ORIGIN_LUA_BODY) != LITRYN_OK ||
        append_name_origin(context, open, LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER) != LITRYN_OK ||
        (close != LITRYN_SYNTAX_NONE &&
         append_name_origin(context, close, LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER) != LITRYN_OK))
    {
        return context->status;
    }
    const size_t start = bytes == LITRYN_SYNTAX_NONE ? context->nodes[open].info.start + 1
                                                     : context->nodes[bytes].info.start;
    const size_t length = bytes == LITRYN_SYNTAX_NONE ? 0 : context->nodes[bytes].info.length;
    return append_origin(context, start, length, LITRYN_AUTHORED_ORIGIN_PAYLOAD, 0);
}

static litryn_result lower_construct(lower_context *context, size_t syntax_node)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    size_t child;
    size_t qualified = child_of_kind(context, syntax_node, LITRYN_SYNTAX_QUALIFIED_NAME, 0);
    litryn_authored_name name = {LITRYN_AUTHORED_INDEX_NONE};
    litryn_authored_core_form core = LITRYN_AUTHORED_CORE_NONE;
    /* A call in text of a name no native form has: an artwork's use, perhaps (anchored_block). */
    bool placed_call = false;
    litryn_authored_construct_payload payload;
    litryn_authored_builder_links links = {0};
    litryn_authored_handle handle;
    litryn_vector_clear(&context->entries);
    if (qualified != LITRYN_SYNTAX_NONE)
    {
        if (build_name(context, qualified, &name) != LITRYN_OK)
        {
            return context->status;
        }
        core = selector_site(context, syntax_node) ? LITRYN_AUTHORED_CORE_NONE
                                                   : core_form(context, qualified);
        if (core == LITRYN_AUTHORED_CORE_NONE && figure_visual_name(context, qualified) &&
            enclosing_core(context, syntax_node) == LITRYN_AUTHORED_CORE_FIGURE)
        {
            core = LITRYN_AUTHORED_CORE_FIGURE_VISUAL;
        }
        else if (core == LITRYN_AUTHORED_CORE_NONE && !selector_site(context, syntax_node) &&
                 enclosing_core(context, syntax_node) != LITRYN_AUTHORED_CORE_FIGURE &&
                 anchored_visual(context, syntax_node, qualified))
        {
            core = LITRYN_AUTHORED_CORE_ANCHORED;
        }
        else if (core == LITRYN_AUTHORED_CORE_NONE && !selector_site(context, syntax_node) &&
                 !figure_visual_name(context, qualified) &&
                 enclosing_core(context, syntax_node) != LITRYN_AUTHORED_CORE_FIGURE)
        {
            placed_call = text_site(context, syntax_node);
        }
    }
    for (child = node->first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        const litryn_syntax_kind child_kind = context->nodes[child].info.kind;
        size_t item;
        if (child_kind == LITRYN_SYNTAX_ARGUMENTS)
        {
            /* A subject written by name is the first argument, as one written first without it. */
            const size_t subject = subject_argument(context, child);
            const bool named = subject != LITRYN_SYNTAX_NONE &&
                               context->nodes[subject].info.kind == LITRYN_SYNTAX_BINDING &&
                               context->nodes[subject].output_count == 1;
            const lower_item *outputs = (const lower_item *)context->outputs.data;
            const litryn_authored_handle first =
                named ? outputs[context->nodes[subject].output_start].handle
                      : litryn_authored_handle_null();
            if (named && append_entry(context, LITRYN_AUTHORED_ENTRY_ARGUMENT, first) != LITRYN_OK)
            {
                return context->status;
            }
            for (item = 0; item < context->nodes[child].output_count; ++item)
            {
                const lower_item output =
                    ((const lower_item *)
                         context->outputs.data)[context->nodes[child].output_start + item];
                if (output.kind == LOWER_ITEM_HANDLE &&
                    !(named && output.handle.index == first.index) &&
                    append_entry(context, LITRYN_AUTHORED_ENTRY_ARGUMENT, output.handle) !=
                        LITRYN_OK)
                {
                    return context->status;
                }
            }
        }
        else if (child_kind == LITRYN_SYNTAX_QUALIFIED_NAME)
        {
            for (item = 0; item < context->nodes[child].output_count; ++item)
            {
                const lower_item output =
                    ((const lower_item *)
                         context->outputs.data)[context->nodes[child].output_start + item];
                if (output.kind == LOWER_ITEM_HANDLE &&
                    append_entry(context, LITRYN_AUTHORED_ENTRY_RECOVERY, output.handle) !=
                        LITRYN_OK)
                {
                    return context->status;
                }
            }
        }
        else if (child_kind == LITRYN_SYNTAX_CONTENT || child_kind == LITRYN_SYNTAX_LITERAL)
        {
            litryn_authored_handle attachment;
            if (!single_child_handle(context, child, &attachment) ||
                append_entry(context, LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT, attachment) !=
                    LITRYN_OK)
            {
                return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
            }
        }
        else if (child_kind == LITRYN_SYNTAX_ERROR)
        {
            litryn_authored_handle recovery;
            if (single_child_handle(context, child, &recovery) &&
                append_entry(context, LITRYN_AUTHORED_ENTRY_RECOVERY, recovery) != LITRYN_OK)
            {
                return context->status;
            }
        }
    }
    if (prepare_node(context, syntax_node, &links) != LITRYN_OK)
    {
        return context->status;
    }
    /* Another binding spelled as the subject names it twice: the call's problem, located at that
     * binding (LANGUAGE §2), so a call in text stands in whole. */
    const size_t twice_list = child_of_kind(context, syntax_node, LITRYN_SYNTAX_ARGUMENTS, 0);
    if (twice_list != LITRYN_SYNTAX_NONE)
    {
        const size_t subject = subject_argument(context, twice_list);
        for (size_t arg = context->nodes[twice_list].first_child; arg != LITRYN_SYNTAX_NONE;
             arg = context->nodes[arg].next_sibling)
        {
            if (arg != subject && names_subject(context, arg) &&
                append_lowering_issue(context, context->nodes[arg].info.start,
                                      context->nodes[arg].info.length,
                                      LITRYN_AUTHORED_LOWERING_SUBJECT_TWICE) != LITRYN_OK)
            {
                return context->status;
            }
        }
    }
    if (core == LITRYN_AUTHORED_CORE_EQUATION)
    {
        /* An equation's notation is its closed literal body. */
        const size_t literal = child_of_kind(context, syntax_node, LITRYN_SYNTAX_LITERAL, 0);
        const size_t notation =
            literal == LITRYN_SYNTAX_NONE
                ? LITRYN_SYNTAX_NONE
                : child_of_kind(context, literal, LITRYN_SYNTAX_LITERAL_PAYLOAD, 0);
        bool has_issue = false;
        litryn_authored_lowering_issue_code code;
        size_t at = 0;
        size_t length = 0;
        if (notation != LITRYN_SYNTAX_NONE &&
            child_of_kind(context, literal, LITRYN_SYNTAX_TOKEN, 1) != LITRYN_SYNTAX_NONE &&
            (math_issue(context, notation, true, &has_issue, &code, &at, &length) != LITRYN_OK ||
             (has_issue && append_lowering_issue(context, at, length, code) != LITRYN_OK)))
        {
            return context->status;
        }
    }
    if (qualified != LITRYN_SYNTAX_NONE &&
        append_name_origin(context, qualified, LITRYN_AUTHORED_ORIGIN_NAME) != LITRYN_OK)
    {
        return context->status;
    }
    {
        const size_t arguments = child_of_kind(context, syntax_node, LITRYN_SYNTAX_ARGUMENTS, 0);
        if (arguments != LITRYN_SYNTAX_NONE &&
            append_name_origin(context, arguments, LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST) !=
                LITRYN_OK)
        {
            return context->status;
        }
    }
    if (node->parent != LITRYN_SYNTAX_NONE &&
        context->nodes[node->parent].info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT &&
        append_name_origin(context, node->parent, LITRYN_AUTHORED_ORIGIN_WHOLE) != LITRYN_OK)
    {
        return context->status;
    }
    {
        /* A \command's Lua body is opaque: its delimiters and payload are origins, never an
         * entry, exactly as for \lua. */
        const size_t body = child_of_kind(context, syntax_node, LITRYN_SYNTAX_LUA_BODY, 0);
        if (body != LITRYN_SYNTAX_NONE && lua_body_origins(context, body) != LITRYN_OK)
        {
            return context->status;
        }
    }
    litryn_u32 ordinal = 0;
    for (child = node->first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        const litryn_syntax_kind child_kind = context->nodes[child].info.kind;
        if ((child_kind == LITRYN_SYNTAX_CONTENT || child_kind == LITRYN_SYNTAX_LITERAL) &&
            append_origin(context, context->nodes[child].info.start,
                          context->nodes[child].info.length,
                          LITRYN_AUTHORED_ORIGIN_CONTENT_ARGUMENT, ordinal++) != LITRYN_OK)
        {
            return context->status;
        }
    }
    if (core == LITRYN_AUTHORED_CORE_HEADING && !block_site(context, syntax_node, true) &&
        append_lowering_issue(context, node->info.start, node->info.length,
                              LITRYN_AUTHORED_LOWERING_HEADING_SITE) != LITRYN_OK)
    {
        return context->status;
    }
    if (core == LITRYN_AUTHORED_CORE_LISTING && !block_site(context, syntax_node, true) &&
        append_lowering_issue(context, node->info.start, node->info.length,
                              LITRYN_AUTHORED_LOWERING_LISTING_SITE) != LITRYN_OK)
    {
        return context->status;
    }
    /* A bare cell can have a single empty paragraph. */
    const bool block =
        core == LITRYN_AUTHORED_CORE_BLOCK ||
        (core == LITRYN_AUTHORED_CORE_BLANKLINE &&
         enclosing_core(context, syntax_node) != LITRYN_AUTHORED_CORE_ROW) ||
        core == LITRYN_AUTHORED_CORE_LIST || core == LITRYN_AUTHORED_CORE_FIGURE ||
        core == LITRYN_AUTHORED_CORE_CONTENTS || core == LITRYN_AUTHORED_CORE_TABLE ||
        core == LITRYN_AUTHORED_CORE_ENDNOTES || core == LITRYN_AUTHORED_CORE_BREAK ||
        ((core == LITRYN_AUTHORED_CORE_ANCHORED || placed_call) &&
         anchored_block(context, syntax_node));
    if (block)
    {
        const bool anywhere = core != LITRYN_AUTHORED_CORE_ANCHORED && !placed_call;
        const bool in_value =
            core == LITRYN_AUTHORED_CORE_BREAK && inside_bound_text(context, syntax_node);
        if ((in_value || !block_site(context, syntax_node, anywhere)) &&
            append_lowering_issue(context, node->info.start, node->info.length,
                                  in_value ? LITRYN_AUTHORED_LOWERING_BREAK_IN_VALUE
                                           : LITRYN_AUTHORED_LOWERING_BLOCK_SITE) != LITRYN_OK)
        {
            return context->status;
        }
    }
    if (((core == LITRYN_AUTHORED_CORE_ITEM &&
          enclosing_core(context, syntax_node) != LITRYN_AUTHORED_CORE_LIST) ||
         (litryn_authored_core_note(core) && inside_note(context, syntax_node)) ||
         (core == LITRYN_AUTHORED_CORE_CAPTION &&
          enclosing_core(context, syntax_node) != LITRYN_AUTHORED_CORE_FIGURE &&
          enclosing_core(context, syntax_node) != LITRYN_AUTHORED_CORE_TABLE) ||
         (core == LITRYN_AUTHORED_CORE_ROW &&
          enclosing_core(context, syntax_node) != LITRYN_AUTHORED_CORE_TABLE) ||
         (core == LITRYN_AUTHORED_CORE_CELL &&
          enclosing_core(context, syntax_node) != LITRYN_AUTHORED_CORE_ROW)) &&
        append_lowering_issue(context, node->info.start, node->info.length,
                              LITRYN_AUTHORED_LOWERING_CHILD_SITE) != LITRYN_OK)
    {
        return context->status;
    }
    if (core == LITRYN_AUTHORED_CORE_DOCUMENT && !root_document_site(context, syntax_node) &&
        append_lowering_issue(context, node->info.start, node->info.length,
                              LITRYN_AUTHORED_LOWERING_DOCUMENT_WRONG_SITE) != LITRYN_OK)
    {
        return context->status;
    }
    if ((core == LITRYN_AUTHORED_CORE_DOCUMENT || core == LITRYN_AUTHORED_CORE_STYLE ||
         core == LITRYN_AUTHORED_CORE_BLOCK || core == LITRYN_AUTHORED_CORE_HEADING ||
         core == LITRYN_AUTHORED_CORE_LINK || core == LITRYN_AUTHORED_CORE_REF ||
         core == LITRYN_AUTHORED_CORE_LIST || core == LITRYN_AUTHORED_CORE_FIGURE ||
         core == LITRYN_AUTHORED_CORE_CONTENTS || core == LITRYN_AUTHORED_CORE_TABLE ||
         core == LITRYN_AUTHORED_CORE_ROW || core == LITRYN_AUTHORED_CORE_CELL ||
         litryn_authored_core_note(core) || core == LITRYN_AUTHORED_CORE_ENDNOTES ||
         core == LITRYN_AUTHORED_CORE_BREAK || core == LITRYN_AUTHORED_CORE_TODAY) &&
        named_arguments(context, syntax_node, core != LITRYN_AUTHORED_CORE_DOCUMENT) != LITRYN_OK)
    {
        return context->status;
    }
    links.entries = (const litryn_authored_entry *)context->entries.data;
    links.entry_count = context->entries.length;
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    links.issues = (const litryn_authored_builder_issue *)context->issues.data;
    links.issue_count = context->issues.length;
    payload = (litryn_authored_construct_payload){
        .name = name.index,
        .core_form = core,
    };
    if (litryn_authored_builder_add_construct(&context->builder,
                                              LITRYN_AUTHORED_CONSTRUCT_INVOCATION, payload, &links,
                                              &handle) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

/* Interpret only an already classified Integer terminal. No expression evaluation,
 * defaults, truncation or source search outside the level value. */
static litryn_result lower_positional(lower_context *context, size_t syntax_node)
{
    litryn_authored_handle value;
    litryn_authored_handle handle;
    litryn_authored_builder_links links = {0};
    size_t child = context->nodes[syntax_node].first_child;
    if (child == LITRYN_SYNTAX_NONE || semantic_value_handle(context, child, &value) != LITRYN_OK)
    {
        return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
    }

    litryn_vector_clear(&context->entries);
    if (append_entry(context, LITRYN_AUTHORED_ENTRY_VALUE, value) != LITRYN_OK ||
        prepare_node(context, syntax_node, &links) != LITRYN_OK)
    {
        return context->status;
    }
    if (append_origin(context, context->nodes[syntax_node].info.start,
                      context->nodes[syntax_node].info.length, LITRYN_AUTHORED_ORIGIN_ARGUMENT,
                      0) != LITRYN_OK)
    {
        return context->status;
    }
    links.entries = (const litryn_authored_entry *)context->entries.data;
    links.entry_count = context->entries.length;
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    if (litryn_authored_builder_add_plain(&context->builder, LITRYN_AUTHORED_POSITIONAL_ARGUMENT,
                                          &links, &handle) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

/* `id: wall` as `\\figure`'s subject: the positional argument `wall` written first would be, its
 * origins those of the whole binding, so every reader of a subject reads both spellings alike. */
static litryn_result lower_named_subject(lower_context *context, size_t syntax_node)
{
    size_t value_node = LITRYN_SYNTAX_NONE;
    for (size_t child = context->nodes[syntax_node].first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        if (context->nodes[child].info.kind != LITRYN_SYNTAX_NAME &&
            context->nodes[child].output_count != 0)
        {
            value_node = child;
        }
    }
    litryn_authored_handle value;
    litryn_authored_handle handle;
    litryn_authored_builder_links links = {0};
    litryn_vector_clear(&context->entries);
    if (value_node == LITRYN_SYNTAX_NONE ||
        semantic_value_handle(context, value_node, &value) != LITRYN_OK)
    {
        return context->status == LITRYN_OK ? lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT)
                                            : context->status;
    }
    if (append_entry(context, LITRYN_AUTHORED_ENTRY_VALUE, value) != LITRYN_OK ||
        prepare_node(context, syntax_node, &links) != LITRYN_OK)
    {
        return context->status;
    }
    if (append_origin(context, context->nodes[syntax_node].info.start,
                      context->nodes[syntax_node].info.length, LITRYN_AUTHORED_ORIGIN_ARGUMENT,
                      0) != LITRYN_OK)
    {
        return context->status;
    }
    links.entries = (const litryn_authored_entry *)context->entries.data;
    links.entry_count = context->entries.length;
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    if (litryn_authored_builder_add_plain(&context->builder, LITRYN_AUTHORED_POSITIONAL_ARGUMENT,
                                          &links, &handle) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

static litryn_result lower_group(lower_context *context, size_t syntax_node)
{
    size_t child = context->nodes[syntax_node].first_child;
    size_t handle_count = 0;
    litryn_authored_handle sole = litryn_authored_handle_null();
    litryn_vector_clear(&context->entries);
    while (child != LITRYN_SYNTAX_NONE)
    {
        size_t item;
        for (item = 0; item < context->nodes[child].output_count; ++item)
        {
            const lower_item output =
                ((const lower_item *)
                     context->outputs.data)[context->nodes[child].output_start + item];
            litryn_authored_handle handle;
            if (output.kind != LOWER_ITEM_HANDLE)
            {
                continue;
            }
            handle = output.handle;
            if (context->nodes[child].info.kind == LITRYN_SYNTAX_CONTENT &&
                make_content_value(context, child, handle, &handle) != LITRYN_OK)
            {
                return context->status;
            }
            sole = handle;
            ++handle_count;
            if (append_entry(context, LITRYN_AUTHORED_ENTRY_RECOVERY, handle) != LITRYN_OK)
            {
                return context->status;
            }
        }
        child = context->nodes[child].next_sibling;
    }
    if (handle_count == 1)
    {
        return output_handle(context, syntax_node, sole);
    }
    if (handle_count > 1)
    {
        litryn_authored_builder_links links = {0};
        litryn_authored_handle invalid;
        if (prepare_node(context, syntax_node, &links) != LITRYN_OK ||
            append_origin(context, context->nodes[syntax_node].info.start,
                          context->nodes[syntax_node].info.length, LITRYN_AUTHORED_ORIGIN_GROUPING,
                          0) != LITRYN_OK)
        {
            return context->status;
        }
        links.entries = (const litryn_authored_entry *)context->entries.data;
        links.entry_count = context->entries.length;
        links.origins = (const litryn_u32 *)context->origins.data;
        links.origin_count = context->origins.length;
        /* A group makes no node of its own (produces_node), so the closer it misses is an issue
         * of the node round this one, and missing in that one alone. */
        links.flags = LITRYN_AUTHORED_NODE_ERROR;
        if (litryn_authored_builder_add_invalid(
                &context->builder, LITRYN_AUTHORED_INVALID_EXPRESSION,
                LITRYN_AUTHORED_INVALID_DOMAIN_EXPRESSION, &links, &invalid) != LITRYN_OK)
        {
            return lower_fail(context, context->builder.status);
        }
        return output_handle(context, syntax_node, invalid);
    }
    return copy_child_outputs(context, syntax_node);
}

static bool builder_document_candidate(const lower_context *context, litryn_authored_handle handle)
{
    const litryn_authored_node_record *node =
        (const litryn_authored_node_record *)litryn_authored_table_get(&context->builder.nodes,
                                                                       handle.index);
    const litryn_authored_construct_payload *payload;
    if (node->kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return false;
    }
    payload = (const litryn_authored_construct_payload *)litryn_authored_table_get(
        &context->builder.constructs, node->payload_index);
    return payload->core_form == LITRYN_AUTHORED_CORE_DOCUMENT;
}

/* Which file a lowered node's first origin is in, and where it starts there. */
static bool builder_node_place(const lower_context *context, litryn_authored_handle handle,
                               litryn_u32 *entry, size_t *start)
{
    const litryn_authored_node_record *record =
        (const litryn_authored_node_record *)litryn_authored_table_get(&context->builder.nodes,
                                                                       handle.index);
    if (record->origins.count == 0)
    {
        return false;
    }
    const litryn_u32 origin_index = *(const litryn_u32 *)litryn_authored_table_get(
        &context->builder.origin_refs, record->origins.start);
    const litryn_authored_origin_record origin =
        *(const litryn_authored_origin_record *)litryn_authored_table_get(
            &context->builder.origin_records, origin_index);
    const litryn_authored_origin_group_record group =
        *(const litryn_authored_origin_group_record *)litryn_authored_table_get(
            &context->builder.origin_groups, origin.group);
    *entry = group.source_entry;
    *start = group.base + origin.relative_start;
    return true;
}

/* One file's root children, each file it includes after the \include that names it, depth
 * first; a book's tree is never deeper than it has files. */
static litryn_result splice_file(lower_context *context, litryn_u32 file,
                                 const litryn_authored_handle *children, size_t count, size_t depth,
                                 size_t *placed)
{
    if (depth > context->splice_count)
    {
        return lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
    }
    for (size_t i = 0; i < count; ++i)
    {
        if (vector_push(context, &context->spliced, children + i) != LITRYN_OK)
        {
            return context->status;
        }
        litryn_u32 entry;
        size_t start;
        if (!builder_node_place(context, children[i], &entry, &start) || entry != file)
        {
            continue;
        }
        for (size_t k = 0; k < context->splice_count; ++k)
        {
            const litryn_authored_splice *child = context->splices + k;
            if (child->parent == file && child->at == start)
            {
                const litryn_vector *roots = context->splice_roots + k;
                ++*placed;
                if (splice_file(context, (litryn_u32)k, roots->data, roots->length, depth + 1,
                                placed) != LITRYN_OK)
                {
                    return context->status;
                }
                break; /* One file per include: the caller checked. */
            }
        }
    }
    return LITRYN_OK;
}

/* The main root children, each included file's after the \include that names it. */
static litryn_result splice_roots(lower_context *context)
{
    litryn_vector_clear(&context->spliced);
    size_t placed = 0;
    if (splice_file(context, context->main_entry, context->root_children.data,
                    context->root_children.length, 0, &placed) != LITRYN_OK)
    {
        return context->status;
    }
    /* Every file must stand after its \include, exactly once; a detached entry 0 nowhere. */
    const size_t detached = context->splices[0].parent == LITRYN_AUTHORED_SPLICE_DETACHED;
    return placed + 1 + detached == context->splice_count
               ? LITRYN_OK
               : lower_fail(context, LITRYN_ERROR_INVALID_ARGUMENT);
}

/* The document over the owner's children lowered: a file's own over its root children, or for a
 * body's the Content an update takes them from. */
static litryn_result lower_source(lower_context *context)
{
    const size_t syntax_node = context->above - 1;
    const lower_syntax *node = &context->nodes[syntax_node];
    litryn_authored_builder_links content_links;
    litryn_authored_builder_links document_links;
    litryn_authored_document_payload payload = {0};
    litryn_authored_handle root_content;
    litryn_authored_handle document;
    litryn_authored_reference reference;
    size_t candidate_count = 0;
    size_t configured = 0;
    size_t index;
    if (collect_semantic_children(context, syntax_node) != LITRYN_OK)
    {
        return context->status;
    }
    litryn_vector_clear(&context->root_children);
    if (litryn_vector_append(&context->root_children, context->handles.data,
                             context->handles.length) != LITRYN_OK)
    {
        return lower_fail(context, LITRYN_ERROR_OUT_OF_MEMORY);
    }
    litryn_vector_clear(&context->origins);
    if (append_origin(context, node->info.start, node->info.length, LITRYN_AUTHORED_ORIGIN_WHOLE,
                      0) != LITRYN_OK)
    {
        return context->status;
    }
    content_links = (litryn_authored_builder_links){0};
    content_links.children = (const litryn_authored_handle *)context->root_children.data;
    content_links.child_count = context->root_children.length;
    if (context->splice_count != 0)
    {
        if (splice_roots(context) != LITRYN_OK)
        {
            return context->status;
        }
        content_links.children = (const litryn_authored_handle *)context->spliced.data;
        content_links.child_count = context->spliced.length;
    }
    content_links.origins = (const litryn_u32 *)context->origins.data;
    content_links.origin_count = context->origins.length;
    if (litryn_authored_builder_add_plain(&context->builder, LITRYN_AUTHORED_CONTENT,
                                          &content_links, &root_content) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    /* The root content's children, an included file's among them: each \\document there is a
     * declaration too, which the graph refuses in its own bytes. */
    const litryn_vector *children =
        context->splice_count != 0 ? &context->spliced : &context->root_children;
    for (index = 0; index < children->length; ++index)
    {
        const litryn_authored_handle child =
            ((const litryn_authored_handle *)children->data)[index];
        if (builder_document_candidate(context, child))
        {
            ++candidate_count;
        }
    }
    litryn_vector_clear(&context->origins);
    litryn_vector_clear(&context->issues);
    litryn_vector_clear(&context->references);
    if (append_origin(context, node->info.start, node->info.length, LITRYN_AUTHORED_ORIGIN_WHOLE,
                      0) != LITRYN_OK ||
        append_syntax_issues(context, syntax_node) != LITRYN_OK)
    {
        return context->status;
    }
    payload.configuration.declaration_count = candidate_count;
    reference = (litryn_authored_reference){.kind = LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT,
                                            .target = root_content};
    if (vector_push(context, &context->references, &reference) != LITRYN_OK)
    {
        return context->status;
    }
    for (index = 0; index < children->length; ++index)
    {
        const litryn_authored_handle child =
            ((const litryn_authored_handle *)children->data)[index];
        if (!builder_document_candidate(context, child))
        {
            continue;
        }
        const litryn_authored_node_record *candidate =
            (const litryn_authored_node_record *)litryn_authored_table_get(&context->builder.nodes,
                                                                           child.index);
        payload.configuration.structurally_valid =
            candidate_count == 1 &&
            (candidate->flags &
             (LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE |
              LITRYN_AUTHORED_NODE_HAS_ISSUES | LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)) == 0 &&
            candidate->issues.count == 0;
        reference = (litryn_authored_reference){
            .kind = LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION, .target = child};
        if (vector_push(context, &context->references, &reference) != LITRYN_OK)
        {
            return context->status;
        }
        if (candidate_count > 1 && configured++ != 0)
        {
            /* The first configures the document; each later one is the conflict, at its own
             * bytes (LANGUAGE §7). */
            const litryn_u32 origin_index = *(const litryn_u32 *)litryn_authored_table_get(
                &context->builder.origin_refs, candidate->origins.start);
            const litryn_authored_origin_record origin =
                *(const litryn_authored_origin_record *)litryn_authored_table_get(
                    &context->builder.origin_records, origin_index);
            const litryn_authored_origin_group_record group =
                *(const litryn_authored_origin_group_record *)litryn_authored_table_get(
                    &context->builder.origin_groups, origin.group);
            if (group.source_entry == context->main_entry && /* Others: refused in their bytes. */
                append_lowering_issue(context, group.base + origin.relative_start, origin.length,
                                      LITRYN_AUTHORED_LOWERING_CONFIGURATION_CONFLICT) != LITRYN_OK)
            {
                return context->status;
            }
        }
    }
    document_links = (litryn_authored_builder_links){0};
    document_links.children = &root_content;
    document_links.child_count = 1;
    document_links.references = (const litryn_authored_reference *)context->references.data;
    document_links.reference_count = context->references.length;
    document_links.origins = (const litryn_u32 *)context->origins.data;
    document_links.origin_count = context->origins.length;
    document_links.issues = (const litryn_authored_builder_issue *)context->issues.data;
    document_links.issue_count = context->issues.length;
    document_links.flags = context->issues.length == 0 ? 0 : LITRYN_AUTHORED_NODE_ERROR;
    if (litryn_authored_builder_add_document(&context->builder, payload, &document_links,
                                             &document) != LITRYN_OK ||
        litryn_authored_builder_set_root(&context->builder, document) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return LITRYN_OK;
}

/* Lua is opaque source-backed computation, never authored prose.
 * Invalid header arguments still own their lowered recovery records. */
static litryn_result lower_lua(lower_context *context, size_t syntax_node)
{
    const lower_syntax *node = &context->nodes[syntax_node];
    const size_t qualified = child_of_kind(context, syntax_node, LITRYN_SYNTAX_QUALIFIED_NAME, 0);
    const size_t body = child_of_kind(context, syntax_node, LITRYN_SYNTAX_LUA_BODY, 0);
    litryn_authored_builder_links links = {0};
    litryn_authored_handle handle;
    litryn_vector_clear(&context->entries);
    for (size_t child = node->first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        for (size_t item = 0; item < context->nodes[child].output_count; ++item)
        {
            const lower_item output =
                ((const lower_item *)
                     context->outputs.data)[context->nodes[child].output_start + item];
            if (output.kind == LOWER_ITEM_HANDLE &&
                append_entry(context, LITRYN_AUTHORED_ENTRY_RECOVERY, output.handle) != LITRYN_OK)
            {
                return context->status;
            }
        }
    }
    if (prepare_node(context, syntax_node, &links) != LITRYN_OK ||
        append_name_origin(context, qualified, LITRYN_AUTHORED_ORIGIN_NAME) != LITRYN_OK)
    {
        return context->status;
    }
    if (body != LITRYN_SYNTAX_NONE && lua_body_origins(context, body) != LITRYN_OK)
    {
        return context->status;
    }
    const size_t arguments = child_of_kind(context, syntax_node, LITRYN_SYNTAX_ARGUMENTS, 0);
    if (arguments != LITRYN_SYNTAX_NONE &&
        append_name_origin(context, arguments, LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST) != LITRYN_OK)
    {
        return context->status;
    }
    links.entries = (const litryn_authored_entry *)context->entries.data;
    links.entry_count = context->entries.length;
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    const litryn_authored_lua_payload payload = {
        .complete = body != LITRYN_SYNTAX_NONE && !context->nodes[body].has_missing,
    };
    if (litryn_authored_builder_add_lua(&context->builder, payload, &links, &handle) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

/* Maths that does not read (LANGUAGE §12 "Maths"): its notation, the payload `payload` of a
 * closed \\( … \\) or \\equation body, is read here without laying it out, and a refusal is the
 * node's problem (*code when *has_issue), located at the bytes where reading stops (*at,
 * *length_out), so the maths stands in as its bytes and the rest composes. math_parse.c reads it
 * again where it is set. */
static litryn_result math_issue(lower_context *context, size_t payload, bool display,
                                bool *has_issue, litryn_authored_lowering_issue_code *code,
                                size_t *at, size_t *length_out)
{
    *has_issue = false;
    const size_t start = context->nodes[payload].info.start;
    const size_t length = context->nodes[payload].info.length;
    unsigned char held[256];
    unsigned char *bytes = held;
    if (length > sizeof(held) &&
        litryn_allocate(context->allocator, length, 1, (void **)&bytes) != LITRYN_OK)
    {
        return lower_fail(context, LITRYN_ERROR_OUT_OF_MEMORY);
    }
    record_source_scan(context, length);
    litryn_math_tree tree = {0};
    litryn_math_parse_report report = {0};
    litryn_result status =
        length ? litryn_source_copy(context->source, context->revision, start, length, bytes)
               : LITRYN_OK;
    if (status == LITRYN_OK)
    {
        status = litryn_math_parse(context->allocator, bytes, length, display, &tree, &report);
    }
    litryn_math_tree_destroy(&tree);
    if (bytes != held)
    {
        litryn_deallocate(context->allocator, bytes, length, 1);
    }
    if (status != LITRYN_OK)
    {
        return lower_fail(context, status);
    }
    if (report.problem == LITRYN_MATH_PARSED)
    {
        return LITRYN_OK;
    }
    *has_issue = true;
    *code = report.problem == LITRYN_MATH_UNKNOWN_NAME ? LITRYN_AUTHORED_LOWERING_MATH_NAME
            : report.problem == LITRYN_MATH_ALIGNMENT  ? LITRYN_AUTHORED_LOWERING_MATH_ALIGN
            : report.problem == LITRYN_MATH_NESTED     ? LITRYN_AUTHORED_LOWERING_MATH_DEPTH
            : report.problem == LITRYN_MATH_NOT_TEXT   ? LITRYN_AUTHORED_LOWERING_MATH_BYTES
                                                       : LITRYN_AUTHORED_LOWERING_MATH_FORM;
    *at = start + report.start;
    *length_out = report.length;
    return LITRYN_OK;
}

/* Inline maths \\( ... \\) (LANGUAGE §12): one MATH leaf, its delimiters' and payload's bytes
 * as origins. The notation is read by math_parse.c where it is set, never lowered as text. An
 * unterminated one keeps the parser's diagnostic and is an error node. */
static litryn_result lower_math(lower_context *context, size_t syntax_node)
{
    litryn_authored_builder_links links = {0};
    litryn_authored_handle handle;
    if (prepare_node(context, syntax_node, &links) != LITRYN_OK)
    {
        return context->status;
    }
    const size_t opener = child_of_kind(context, syntax_node, LITRYN_SYNTAX_TOKEN, 0);
    const size_t closer = child_of_kind(context, syntax_node, LITRYN_SYNTAX_TOKEN, 1);
    const size_t payload = child_of_kind(context, syntax_node, LITRYN_SYNTAX_MATH_PAYLOAD, 0);
    const size_t parts[] = {opener, payload, closer};
    const litryn_authored_origin_role roles[] = {LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER,
                                                 LITRYN_AUTHORED_ORIGIN_PAYLOAD,
                                                 LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER};
    for (size_t i = 0; i < 3; ++i)
    {
        if (parts[i] != LITRYN_SYNTAX_NONE &&
            append_origin(context, context->nodes[parts[i]].info.start,
                          context->nodes[parts[i]].info.length, roles[i], 0) != LITRYN_OK)
        {
            return context->status;
        }
    }
    /* Maths that does not read stands in whole: its problem names the bytes where reading
     * stopped, and its whole origin the bytes that stand in. */
    if (payload != LITRYN_SYNTAX_NONE && closer != LITRYN_SYNTAX_NONE)
    {
        bool has_issue = false;
        litryn_authored_lowering_issue_code code;
        size_t at = 0;
        size_t length = 0;
        if (math_issue(context, payload, false, &has_issue, &code, &at, &length) != LITRYN_OK ||
            (has_issue && (append_origin(context, context->nodes[syntax_node].info.start,
                                         context->nodes[syntax_node].info.length,
                                         LITRYN_AUTHORED_ORIGIN_WHOLE, 0) != LITRYN_OK ||
                           append_lowering_issue(context, at, length, code) != LITRYN_OK)))
        {
            return context->status;
        }
    }
    if (payload == LITRYN_SYNTAX_NONE &&
        append_origin(context,
                      opener == LITRYN_SYNTAX_NONE
                          ? context->nodes[syntax_node].info.start
                          : context->nodes[opener].info.start + context->nodes[opener].info.length,
                      0, LITRYN_AUTHORED_ORIGIN_PAYLOAD, 0) != LITRYN_OK)
    {
        return context->status;
    }
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    links.issues = (const litryn_authored_builder_issue *)context->issues.data;
    links.issue_count = context->issues.length;
    if (litryn_authored_builder_add_plain(&context->builder, LITRYN_AUTHORED_MATH, &links,
                                          &handle) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

/* Whether a node lies in `\\space(kind)`'s arguments: the space reads its kind from source and
 * nothing inside lowers on its own. */
static bool in_space_arguments(const lower_context *context, size_t syntax_node)
{
    size_t at = syntax_node;
    for (unsigned climb = 0; at != LITRYN_SYNTAX_NONE && climb < 8; ++climb)
    {
        const size_t parent = context->nodes[at].parent;
        if (parent == LITRYN_SYNTAX_NONE ||
            context->nodes[parent].info.kind == LITRYN_SYNTAX_CONTENT ||
            context->nodes[parent].info.kind == LITRYN_SYNTAX_CONSTRUCT)
        {
            return false; /* Text and calls are never inside a space's arguments. */
        }
        if (context->nodes[parent].info.kind == LITRYN_SYNTAX_SPACE)
        {
            /* A refused \\space lowers as invalid content and keeps its arguments. */
            return context->nodes[at].info.kind == LITRYN_SYNTAX_ARGUMENTS &&
                   !produces_node(context, parent);
        }
        at = parent;
    }
    return false;
}

static litryn_result lower_one(lower_context *context, size_t syntax_node)
{
    if (in_space_arguments(context, syntax_node))
    {
        context->nodes[syntax_node].output_start = context->outputs.length;
        context->nodes[syntax_node].output_count = 0;
        return LITRYN_OK;
    }
    const lower_syntax *node;
    litryn_authored_builder_links links = {0};
    litryn_authored_handle handle;
    node = &context->nodes[syntax_node];
    context->nodes[syntax_node].output_start = context->outputs.length;
    context->nodes[syntax_node].output_count = 0;
    switch (node->info.kind)
    {
        case LITRYN_SYNTAX_NEWLINE:
        case LITRYN_SYNTAX_SPACE:
            return produces_node(context, syntax_node) ? lower_invalid(context, syntax_node)
                                                       : lower_text_fragment(context, syntax_node);
        case LITRYN_SYNTAX_LUA:
            return lower_lua(context, syntax_node);
        case LITRYN_SYNTAX_LUA_BODY:
        case LITRYN_SYNTAX_LUA_PAYLOAD:
        case LITRYN_SYNTAX_LITERAL_PAYLOAD:
        case LITRYN_SYNTAX_MATH_PAYLOAD:
            return LITRYN_OK;
        case LITRYN_SYNTAX_MATH:
            return lower_math(context, syntax_node);
        case LITRYN_SYNTAX_LITERAL:
            return lower_literal(context, syntax_node);
        case LITRYN_SYNTAX_SOURCE:
            break; /* The tree's root alone (lower_source). */
        case LITRYN_SYNTAX_CONTENT:
            return lower_content(context, syntax_node);
        case LITRYN_SYNTAX_PROSE_ESCAPE:
            if ((node->info.flags & LITRYN_SYNTAX_FLAG_ERROR) != 0)
            {
                return lower_invalid(context, syntax_node);
            }
            return lower_text_fragment(context, syntax_node);
        case LITRYN_SYNTAX_RAW_CONTENT:
        case LITRYN_SYNTAX_SOFT_NEWLINE:
            return lower_text_fragment(context, syntax_node);
        case LITRYN_SYNTAX_BLANK_LINE:
            if (!presentation_separator(context, syntax_node))
            {
                return LITRYN_OK;
            }
            if (row_body(context, syntax_node))
            {
                /* Only `|` separates a row's cells: a cell of paragraphs is a \\cell. An inline
                 * body never holds a blank line: it ends before one (FRONTEND "Unclosed inline
                 * bodies"). */
                if (prepare_node(context, syntax_node, &links) != LITRYN_OK ||
                    append_lowering_issue(context, node->info.start, node->info.length,
                                          LITRYN_AUTHORED_LOWERING_ROW_BLANK_LINE) != LITRYN_OK)
                {
                    return context->status;
                }
                links.issues = (const litryn_authored_builder_issue *)context->issues.data;
                links.issue_count = context->issues.length;
                links.flags |= LITRYN_AUTHORED_NODE_ERROR;
                if (litryn_authored_builder_add_plain(&context->builder,
                                                      LITRYN_AUTHORED_PARAGRAPH_SEPARATOR, &links,
                                                      &handle) != LITRYN_OK)
                {
                    return lower_fail(context, context->builder.status);
                }
                return output_handle(context, syntax_node, handle);
            }
            return add_plain_container(context, syntax_node, LITRYN_AUTHORED_PARAGRAPH_SEPARATOR);
        case LITRYN_SYNTAX_CELL_SEPARATOR:
            /* A row's `|` (LANGUAGE §8): its cells are the paragraphs it separates. */
            return add_plain_container(context, syntax_node, LITRYN_AUTHORED_PARAGRAPH_SEPARATOR);
        case LITRYN_SYNTAX_NAME:
        case LITRYN_SYNTAX_TOKEN:
        case LITRYN_SYNTAX_OPERATOR:
        case LITRYN_SYNTAX_TRIVIA:
        case LITRYN_SYNTAX_COMMENT:
            return LITRYN_OK;
        case LITRYN_SYNTAX_QUALIFIED_NAME:
            return copy_child_outputs(context, syntax_node);
        case LITRYN_SYNTAX_PARAGRAPH:
            return add_plain_container(context, syntax_node, LITRYN_AUTHORED_PARAGRAPH);
        case LITRYN_SYNTAX_EMPHASIS:
            if (content_count_error(context, syntax_node))
            {
                return lower_invalid(context, syntax_node);
            }
            return lower_delimited_container(context, syntax_node, LITRYN_AUTHORED_EMPHASIS);
        case LITRYN_SYNTAX_STRONG:
            if (content_count_error(context, syntax_node))
            {
                return lower_invalid(context, syntax_node);
            }
            return lower_delimited_container(context, syntax_node, LITRYN_AUTHORED_STRONG);
        case LITRYN_SYNTAX_STRIKE:
            if (content_count_error(context, syntax_node))
            {
                return lower_invalid(context, syntax_node);
            }
            return lower_delimited_container(context, syntax_node, LITRYN_AUTHORED_STRIKE);
        case LITRYN_SYNTAX_UNDERLINE:
            if (content_count_error(context, syntax_node))
            {
                return lower_invalid(context, syntax_node);
            }
            return lower_delimited_container(context, syntax_node, LITRYN_AUTHORED_UNDERLINE);
        case LITRYN_SYNTAX_SUPERSCRIPT:
        case LITRYN_SYNTAX_SUBSCRIPT:
            if (content_count_error(context, syntax_node))
            {
                return lower_invalid(context, syntax_node);
            }
            return lower_delimited_container(context, syntax_node,
                                             node->info.kind == LITRYN_SYNTAX_SUPERSCRIPT
                                                 ? LITRYN_AUTHORED_SUPERSCRIPT
                                                 : LITRYN_AUTHORED_SUBSCRIPT);
        case LITRYN_SYNTAX_STANDALONE_CONSTRUCT:
        case LITRYN_SYNTAX_ARGUMENTS:
            return copy_child_outputs(context, syntax_node);
        case LITRYN_SYNTAX_GROUP:
            return lower_group(context, syntax_node);
        case LITRYN_SYNTAX_CONSTRUCT:
            return lower_construct(context, syntax_node);
        case LITRYN_SYNTAX_POSITIONAL_ARGUMENT:
            return lower_positional(context, syntax_node);
        case LITRYN_SYNTAX_BINDING:
            return lower_binding(context, syntax_node);
        case LITRYN_SYNTAX_STRING:
            return lower_string(context, syntax_node);
        case LITRYN_SYNTAX_INTEGER:
        case LITRYN_SYNTAX_DECIMAL:
        case LITRYN_SYNTAX_QUANTITY:
        case LITRYN_SYNTAX_PERCENTAGE:
            return lower_number(context, syntax_node);
        case LITRYN_SYNTAX_BOOLEAN:
        case LITRYN_SYNTAX_NONE_VALUE:
            return lower_string_named_scalar(context, syntax_node);
        case LITRYN_SYNTAX_SYMBOL:
        {
            const size_t name =
                child_of_kind(context, syntax_node, LITRYN_SYNTAX_QUALIFIED_NAME, 0);
            return add_named_node(context, syntax_node, LITRYN_AUTHORED_SYMBOL, name);
        }
        case LITRYN_SYNTAX_SEQUENCE:
            return lower_entries_container(context, syntax_node, LITRYN_AUTHORED_SEQUENCE,
                                           LITRYN_AUTHORED_ENTRY_ELEMENT, true);
        case LITRYN_SYNTAX_RECORD:
            return lower_entries_container(context, syntax_node, LITRYN_AUTHORED_RECORD,
                                           LITRYN_AUTHORED_ENTRY_FIELD, false);
        case LITRYN_SYNTAX_UNARY:
            return lower_expression_operator(context, syntax_node, LITRYN_AUTHORED_UNARY);
        case LITRYN_SYNTAX_BINARY:
            return lower_expression_operator(context, syntax_node, LITRYN_AUTHORED_BINARY);
        case LITRYN_SYNTAX_MISSING:
            return lower_missing(context, syntax_node);
        case LITRYN_SYNTAX_ERROR:
            return lower_invalid(context, syntax_node);
    }
    if (prepare_node(context, syntax_node, &links) != LITRYN_OK ||
        append_lowering_issue(context, node->info.start, node->info.length,
                              LITRYN_AUTHORED_LOWERING_SHAPE) != LITRYN_OK)
    {
        return context->status;
    }
    links.origins = (const litryn_u32 *)context->origins.data;
    links.origin_count = context->origins.length;
    links.issues = (const litryn_authored_builder_issue *)context->issues.data;
    links.issue_count = context->issues.length;
    links.flags |= LITRYN_AUTHORED_NODE_ERROR;
    if (litryn_authored_builder_add_invalid(&context->builder, LITRYN_AUTHORED_INVALID_CONTENT,
                                            LITRYN_AUTHORED_INVALID_DOMAIN_CONTENT, &links,
                                            &handle) != LITRYN_OK)
    {
        return lower_fail(context, context->builder.status);
    }
    return output_handle(context, syntax_node, handle);
}

static litryn_result init_vectors(lower_context *context)
{
#define INIT_VECTOR(field, type) \
    do \
    { \
        litryn_result result = \
            litryn_vector_init(&context->field, context->allocator, sizeof(type), alignof(type)); \
        if (result != LITRYN_OK) \
        { \
            return lower_fail(context, result); \
        } \
    } while (0)
    INIT_VECTOR(outputs, lower_item);
    INIT_VECTOR(handles, litryn_authored_handle);
    INIT_VECTOR(root_children, litryn_authored_handle);
    INIT_VECTOR(entries, litryn_authored_entry);
    INIT_VECTOR(references, litryn_authored_reference);
    INIT_VECTOR(origins, litryn_u32);
    INIT_VECTOR(issues, litryn_authored_builder_issue);
    INIT_VECTOR(fragments, litryn_authored_fragment_record);
    INIT_VECTOR(name_segments, litryn_u32);
    INIT_VECTOR(text_origins, litryn_u32);
    INIT_VECTOR(pending_text, lower_text);
    INIT_VECTOR(spliced, litryn_authored_handle);
#undef INIT_VECTOR
    return LITRYN_OK;
}

/* What one syntax tree's pass owns, so a composed lowering can read the next file's. */
static void release_tree(lower_context *context)
{
    if (context->nodes != NULL)
    {
        litryn_deallocate(context->allocator, context->nodes,
                          context->node_count * sizeof(*context->nodes), alignof(lower_syntax));
    }
    if (context->diagnostics != NULL)
    {
        litryn_deallocate(context->allocator, context->diagnostics,
                          context->diagnostic_count * sizeof(*context->diagnostics),
                          alignof(litryn_syntax_diagnostic));
    }
    if (context->issue_order != NULL)
    {
        litryn_deallocate(context->allocator, context->issue_order,
                          context->diagnostic_count * sizeof(*context->issue_order),
                          alignof(size_t));
    }
    if (context->issue_starts != NULL)
    {
        litryn_deallocate(context->allocator, context->issue_starts,
                          (context->node_count + 1) * sizeof(*context->issue_starts),
                          alignof(size_t));
    }
    context->nodes = NULL;
    context->diagnostics = NULL;
    context->issue_order = NULL;
    context->issue_starts = NULL;
    context->diagnostic_count = 0;
    litryn_vector_clear(&context->outputs);
}

/* Everything but the builder: what lowering reads and stages, released before the builder's records
 * are copied into the result, so the two never stand beside it. */
static void release_scratch(lower_context *context)
{
    release_tree(context);
    litryn_vector_destroy(&context->runs);
    litryn_vector_destroy(&context->outputs);
    litryn_vector_destroy(&context->handles);
    litryn_vector_destroy(&context->root_children);
    litryn_vector_destroy(&context->entries);
    litryn_vector_destroy(&context->references);
    litryn_vector_destroy(&context->origins);
    litryn_vector_destroy(&context->issues);
    litryn_vector_destroy(&context->fragments);
    litryn_vector_destroy(&context->name_segments);
    litryn_vector_destroy(&context->text_origins);
    litryn_vector_destroy(&context->pending_text);
    litryn_vector_destroy(&context->spliced);
}

static void destroy_context(lower_context *context)
{
    release_scratch(context);
    litryn_authored_builder_destroy(&context->builder);
}

/* The runs of children a region leaves out: each some of one body's inside it, none its last, for
 * what closes the body, or is missing there, is one too. */
static litryn_result select_runs(lower_context *context,
                                 const litryn_authored_syntax_region *region)
{
    const litryn_syntax_tree *syntax = context->syntax;
    const litryn_syntax_record *owner = litryn_syntax_record_at(syntax, region->owner);
    litryn_result status = region->left_out_count == 0 || region->places != NULL
                               ? LITRYN_OK
                               : LITRYN_ERROR_INVALID_ARGUMENT;
    size_t from = region->first;
    for (size_t k = 0; status == LITRYN_OK && k < region->left_out_count; ++k)
    {
        const litryn_authored_left_out *run = &region->left_out[k];
        size_t before[LITRYN_BLOCK_METRICS];
        size_t after[LITRYN_BLOCK_METRICS];
        if (run->first <= from || run->end <= run->first || run->end >= region->end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_syntax_record *first = litryn_syntax_record_at(syntax, run->first);
        const litryn_syntax_record *next = litryn_syntax_record_at(syntax, run->end);
        const size_t body = litryn_syntax_parent_entry(syntax, run->first);
        if (first->type != LITRYN_SYNTAX_RECORD_NODE || next->type != LITRYN_SYNTAX_RECORD_NODE ||
            first->as.node.depth <= owner->as.node.depth + 1 ||
            litryn_syntax_record_at(syntax, body)->as.node.kind != LITRYN_SYNTAX_CONTENT ||
            litryn_syntax_parent_entry(syntax, run->end) != body)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_blocks_prefix(&syntax->records, run->first, before);
        litryn_blocks_prefix(&syntax->records, run->end, after);
        const size_t nodes = after[1] - before[1];
        lower_run left = {.node = before[1],
                          .nodes = nodes,
                          .children = nodes - (after[3] - before[3]),
                          .diagnostic = before[2],
                          .diagnostics = after[2] - before[2],
                          .start = before[0],
                          .length = after[0] - before[0]};
        litryn_blocks_prefix(&syntax->records, body, before);
        left.parent = before[1];
        context->syntax_count -= nodes - 1;
        context->diagnostic_count -= left.diagnostics;
        status = litryn_vector_append(&context->runs, &left, 1);
        from = run->end - 1;
    }
    return status;
}

/* What a pass lowers: `region`'s children of its owner, or for none a whole tree, the Source's. */
static litryn_result select_syntax(lower_context *context, const litryn_source *source,
                                   const litryn_syntax_tree *syntax,
                                   const litryn_authored_syntax_region *region)
{
    context->source = source;
    context->syntax = syntax;
    context->revision = litryn_source_revision(source);
    context->source_length = litryn_source_length(source);
    if (context->revision == 0 || context->revision != litryn_syntax_tree_source_revision(syntax))
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (context->source_length != litryn_syntax_tree_source_length(syntax) ||
        litryn_syntax_tree_node_count(syntax) == 0 || litryn_syntax_tree_root(syntax) != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (region == NULL)
    {
        context->owner = 0;
        context->syntax_first = 1;
        context->syntax_count = litryn_syntax_tree_node_count(syntax) - 1;
        context->selected_children = litryn_syntax_record_at(syntax, 0)->as.node.children;
        context->diagnostic_first = 0;
        context->diagnostic_count = litryn_syntax_tree_diagnostic_count(syntax);
        return LITRYN_OK;
    }
    size_t before[LITRYN_BLOCK_METRICS];
    size_t after[LITRYN_BLOCK_METRICS];
    size_t entry = region->first;
    const litryn_syntax_record *owner = region->owner < syntax->records.count
                                            ? litryn_syntax_record_at(syntax, region->owner)
                                            : NULL;
    if (entry == 0 || entry > region->end || region->end > syntax->records.count || owner == NULL ||
        owner->type != LITRYN_SYNTAX_RECORD_NODE ||
        owner->as.node.kind != (region->owner == 0 ? LITRYN_SYNTAX_SOURCE : LITRYN_SYNTAX_CONTENT))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    while (entry < region->end)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, entry);
        if (record->type != LITRYN_SYNTAX_RECORD_NODE ||
            record->as.node.depth != owner->as.node.depth + 1 ||
            litryn_syntax_parent_entry(syntax, entry) != region->owner ||
            record->as.node.entries == 0 || record->as.node.entries > region->end - entry)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        ++context->selected_children;
        entry += record->as.node.entries;
    }
    litryn_blocks_prefix(&syntax->records, region->first, before);
    litryn_blocks_prefix(&syntax->records, region->end, after);
    context->owner = region->owner;
    context->syntax_first = before[1];
    context->syntax_count = after[1] - before[1];
    context->diagnostic_first = before[2];
    context->diagnostic_count = after[2] - before[2];
    context->places = region->places;
    return select_runs(context, region);
}

/* Every node selected, bottom-up. */
static litryn_result lower_nodes(lower_context *context)
{
    for (size_t index = context->node_count; index-- > context->above;)
    {
        if (lower_one(context, index) != LITRYN_OK)
        {
            return context->status;
        }
        if (context->builder.status != LITRYN_OK)
        {
            return lower_fail(context, context->builder.status);
        }
    }
    return LITRYN_OK;
}

static litryn_result lower_selected(litryn_allocator allocator, const litryn_source *source,
                                    const litryn_syntax_tree *syntax, litryn_source_id source_id,
                                    litryn_authored_lower_measurement *out_measurement,
                                    litryn_authored_result **out_result,
                                    const litryn_authored_syntax_region *region)
{
    lower_context context = {0};
    litryn_authored_result *result = NULL;
    litryn_authored_source_entry source_entry;
    litryn_u32 source_index;
    litryn_result status;
    if (out_measurement != NULL)
    {
        *out_measurement = (litryn_authored_lower_measurement){0};
    }
    if (!litryn_allocator_is_valid(allocator) || !litryn_source_id_is_valid(source_id) ||
        source == NULL || syntax == NULL || out_result == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    context.allocator = allocator;
    context.status = LITRYN_OK;
    context.measurement = out_measurement;
    status = litryn_vector_init(&context.runs, allocator, sizeof(lower_run), alignof(lower_run));
    if (status == LITRYN_OK)
    {
        status = select_syntax(&context, source, syntax, region);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_authored_builder_init(&context.builder, allocator);
    }
    if (status != LITRYN_OK)
    {
        litryn_vector_destroy(&context.runs);
        return status;
    }
    if (init_vectors(&context) != LITRYN_OK || cache_syntax(&context) != LITRYN_OK)
    {
        status = context.status;
        destroy_context(&context);
        return status;
    }
    if (out_measurement != NULL)
    {
        out_measurement->syntax_nodes = context.syntax_count + 1; /* Those lowered, one root. */
        out_measurement->syntax_diagnostics = context.diagnostic_count;
    }
    source_entry = (litryn_authored_source_entry){
        .id = source_id,
        .revision = context.revision,
        .length = context.source_length,
    };
    if (litryn_authored_builder_add_source(&context.builder, source_entry, &source_index) !=
            LITRYN_OK ||
        litryn_authored_builder_add_origin_group(&context.builder, source_index, 0,
                                                 context.source_length,
                                                 &context.origin_group) != LITRYN_OK)
    {
        status = context.builder.status;
        destroy_context(&context);
        return status;
    }
    if (lower_nodes(&context) != LITRYN_OK || lower_source(&context) != LITRYN_OK)
    {
        status = context.status;
        destroy_context(&context);
        return status;
    }
    release_scratch(&context);
    status = litryn_authored_builder_finish(&context.builder, &result);
    if (status == LITRYN_OK)
    {
        if (out_measurement != NULL)
        {
            const litryn_authored_measurement authored = litryn_authored_measure(result);
            out_measurement->semantic_records_produced = authored.records;
            out_measurement->authored_nodes = authored.nodes;
            out_measurement->authored_origins = authored.origins;
            out_measurement->validation_records_visited =
                context.builder.measurement.validation_records_visited;
            out_measurement->validation_relations_visited =
                context.builder.measurement.validation_relations_visited;
            out_measurement->published_blocks = authored.allocated_blocks;
            out_measurement->minimum_payload_bytes = authored.minimum_payload_bytes;
        }
        *out_result = result;
    }
    destroy_context(&context);
    return status;
}

/* One file's pass into the shared builder, every node bottom-up. An included file stops short
 * of its own Source node: its root children are kept for the main file's root content. */
/* Whether a root child is an `\\artwork` declaration. */
static bool artwork_root(const lower_context *context, size_t child)
{
    const size_t construct = context->nodes[child].info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT
                                 ? child_of_kind(context, child, LITRYN_SYNTAX_CONSTRUCT, 0)
                                 : child;
    const size_t qualified =
        construct != LITRYN_SYNTAX_NONE &&
                context->nodes[construct].info.kind == LITRYN_SYNTAX_CONSTRUCT
            ? child_of_kind(context, construct, LITRYN_SYNTAX_QUALIFIED_NAME, 0)
            : LITRYN_SYNTAX_NONE;
    const size_t word = qualified != LITRYN_SYNTAX_NONE
                            ? child_of_kind(context, qualified, LITRYN_SYNTAX_NAME, 0)
                            : LITRYN_SYNTAX_NONE;
    return word != LITRYN_SYNTAX_NONE &&
           child_of_kind(context, qualified, LITRYN_SYNTAX_NAME, 1) == LITRYN_SYNTAX_NONE &&
           range_equals(context, context->nodes[word].info.start, context->nodes[word].info.length,
                        "artwork");
}

/* A library's root children that compose into a document: its `\\artwork` declarations alone,
 * each lowered with what it holds (nodes are in preorder, so a root child's subtree runs to its
 * next sibling), and nothing else of the file. */
static litryn_result artwork_roots(lower_context *context, litryn_vector *roots)
{
    for (size_t child = context->nodes[0].first_child; child != LITRYN_SYNTAX_NONE;
         child = context->nodes[child].next_sibling)
    {
        if (!artwork_root(context, child))
        {
            continue;
        }
        const size_t end = context->nodes[child].next_sibling != LITRYN_SYNTAX_NONE
                               ? context->nodes[child].next_sibling
                               : context->node_count;
        for (size_t index = end; index-- > child;)
        {
            if (lower_one(context, index) != LITRYN_OK)
            {
                return context->status;
            }
            if (context->builder.status != LITRYN_OK)
            {
                return lower_fail(context, context->builder.status);
            }
        }
        for (size_t item = 0; item < context->nodes[child].output_count; ++item)
        {
            const lower_item value =
                ((const lower_item *)
                     context->outputs.data)[context->nodes[child].output_start + item];
            if (value.kind == LOWER_ITEM_HANDLE &&
                litryn_vector_append(roots, &value.handle, 1) != LITRYN_OK)
            {
                return lower_fail(context, LITRYN_ERROR_OUT_OF_MEMORY);
            }
        }
    }
    return LITRYN_OK;
}

static litryn_result lower_tree(lower_context *context, const litryn_source *source,
                                const litryn_syntax_tree *syntax, litryn_u32 source_index,
                                litryn_vector *roots, bool artworks)
{
    const litryn_result selected = select_syntax(context, source, syntax, NULL);
    if (selected != LITRYN_OK)
    {
        return lower_fail(context, selected);
    }
    if (cache_syntax(context) != LITRYN_OK ||
        litryn_authored_builder_add_origin_group(&context->builder, source_index, 0,
                                                 context->source_length,
                                                 &context->origin_group) != LITRYN_OK)
    {
        return context->status != LITRYN_OK ? context->status
                                            : lower_fail(context, context->builder.status);
    }
    if (!artworks && lower_nodes(context) != LITRYN_OK)
    {
        return context->status;
    }
    if (roots != NULL && artworks)
    {
        if (artwork_roots(context, roots) != LITRYN_OK)
        {
            return context->status;
        }
    }
    else if (roots != NULL)
    {
        if (collect_semantic_children(context, 0) != LITRYN_OK)
        {
            return context->status;
        }
        if (litryn_vector_append(roots, context->handles.data, context->handles.length) !=
            LITRYN_OK)
        {
            return lower_fail(context, LITRYN_ERROR_OUT_OF_MEMORY);
        }
    }
    else if (lower_source(context) != LITRYN_OK)
    {
        return context->status;
    }
    release_tree(context);
    return LITRYN_OK;
}

litryn_result litryn_authored_lower_composed(litryn_allocator allocator,
                                             const litryn_authored_splice *files, size_t count,
                                             litryn_authored_result **out_result)
{
    if (!litryn_allocator_is_valid(allocator) || out_result == NULL || count < 2 || files == NULL ||
        count >= UINT32_MAX || count > SIZE_MAX / sizeof(litryn_vector))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* One main file; every other file's parent is a file of the book, never itself, and no two
     * stand at one \include; following parents reaches the main file within count steps. */
    size_t main_entry = SIZE_MAX;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_authored_splice *f = files + i;
        if (f->source == NULL || f->syntax == NULL || !litryn_source_id_is_valid(f->id))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (f->parent == LITRYN_AUTHORED_SPLICE_ROOT)
        {
            if (main_entry != SIZE_MAX)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            main_entry = i;
            continue;
        }
        if (f->parent == LITRYN_AUTHORED_SPLICE_DETACHED)
        {
            if (i)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            continue;
        }
        size_t at = i;
        for (size_t step = 0; files[at].parent != LITRYN_AUTHORED_SPLICE_ROOT; ++step)
        {
            at = files[at].parent;
            if (at >= count || step == count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        for (size_t k = 0; k < i; ++k)
        {
            if (files[k].parent == f->parent && files[k].at == f->at)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    if (main_entry == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    lower_context context = {.allocator = allocator, .status = LITRYN_OK};
    litryn_result status = litryn_authored_builder_init(&context.builder, allocator);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_vector *roots = NULL;
    const litryn_source **bound = NULL;
    status =
        litryn_allocate(allocator, count * sizeof(*roots), alignof(litryn_vector), (void **)&roots);
    if (status == LITRYN_OK)
    {
        memset(roots, 0, count * sizeof(*roots));
        status = litryn_allocate(allocator, count * sizeof(*bound), alignof(litryn_source *),
                                 (void **)&bound);
    }
    for (size_t i = 0; status == LITRYN_OK && i < count; ++i)
    {
        status = litryn_vector_init(roots + i, allocator, sizeof(litryn_authored_handle),
                                    alignof(litryn_authored_handle));
    }
    if (status == LITRYN_OK && init_vectors(&context) != LITRYN_OK)
    {
        status = context.status;
    }
    for (size_t i = 0; status == LITRYN_OK && i < count; ++i)
    {
        const litryn_authored_source_entry entry = {
            .id = files[i].id,
            .revision = litryn_source_revision(files[i].source),
            .length = litryn_source_length(files[i].source)};
        litryn_u32 index;
        status = litryn_authored_builder_add_source(&context.builder, entry, &index);
        bound[i] = files[i].source;
    }
    for (size_t i = 0; status == LITRYN_OK && i < count; ++i)
    {
        if (i != main_entry && files[i].parent != LITRYN_AUTHORED_SPLICE_DETACHED)
        {
            status = lower_tree(&context, files[i].source, files[i].syntax, (litryn_u32)i,
                                roots + i, files[i].artworks);
        }
    }
    if (status == LITRYN_OK)
    {
        context.splices = files;
        context.splice_count = count;
        context.splice_roots = roots;
        context.main_entry = (litryn_u32)main_entry;
        status = lower_tree(&context, files[main_entry].source, files[main_entry].syntax,
                            (litryn_u32)main_entry, NULL, false);
    }
    litryn_authored_result *result = NULL;
    if (status == LITRYN_OK)
    {
        release_scratch(&context);
        status = litryn_authored_builder_finish(&context.builder, &result);
    }
    if (status == LITRYN_OK)
    {
        bound[0] = NULL; /* Entry 0's Source is always the caller's. */
        result->bound = bound;
        result->bound_count = count;
        result->main_entry = (litryn_u32)main_entry;
        result->detached = files[0].parent == LITRYN_AUTHORED_SPLICE_DETACHED;
        bound = NULL;
        *out_result = result;
    }
    if (bound != NULL)
    {
        litryn_deallocate(allocator, (void *)bound, count * sizeof(*bound),
                          alignof(litryn_source *));
    }
    if (roots != NULL)
    {
        for (size_t i = 0; i < count; ++i)
        {
            litryn_vector_destroy(roots + i);
        }
        litryn_deallocate(allocator, roots, count * sizeof(*roots), alignof(litryn_vector));
    }
    destroy_context(&context);
    return status;
}

litryn_result litryn_authored_lower_full(litryn_allocator allocator, const litryn_source *source,
                                         const litryn_syntax_tree *syntax,
                                         litryn_source_id source_id,
                                         litryn_authored_result **out_result)
{
    return litryn_authored_lower_full_measured(allocator, source, syntax, source_id, NULL,
                                               out_result);
}

litryn_result litryn_authored_lower_full_measured(litryn_allocator allocator,
                                                  const litryn_source *source,
                                                  const litryn_syntax_tree *syntax,
                                                  litryn_source_id source_id,
                                                  litryn_authored_lower_measurement *measurement,
                                                  litryn_authored_result **out_result)
{
    return lower_selected(allocator, source, syntax, source_id, measurement, out_result, NULL);
}

bool litryn_authored_region_edge(litryn_syntax_kind kind)
{
    return kind == LITRYN_SYNTAX_PARAGRAPH || kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT ||
           kind == LITRYN_SYNTAX_BLANK_LINE || kind == LITRYN_SYNTAX_CELL_SEPARATOR ||
           kind == LITRYN_SYNTAX_TOKEN;
}

litryn_result litryn_authored_lower_region(litryn_allocator allocator, const litryn_source *source,
                                           const litryn_syntax_tree *syntax,
                                           litryn_source_id source_id,
                                           const litryn_authored_syntax_region *region,
                                           litryn_authored_lower_measurement *measurement,
                                           litryn_authored_result **out_result)
{
    if (region == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return lower_selected(allocator, source, syntax, source_id, measurement, out_result, region);
}
