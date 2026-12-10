#include "syntax_internal.h"
#include <assert.h>
#include <string.h>

static litryn_block_metric measure_syntax(const void *entry)
{
    const litryn_syntax_record *r = entry;
    litryn_block_metric m = {
        .sum = {0, 0, 0},
        .minimum = SIZE_MAX,
    };
    if (r->type == LITRYN_SYNTAX_RECORD_NODE)
    {
        m.sum[0] = r->as.node.owns_bytes ? r->as.node.length : 0;
        m.sum[1] = 1;
        m.minimum = r->as.node.depth;
    }
    else if (r->type == LITRYN_SYNTAX_RECORD_DIAGNOSTIC)
    {
        m.sum[2] = 1;
    }
    return m;
}

litryn_result litryn_syntax_storage_init(litryn_syntax_tree *t, litryn_allocator a)
{
    litryn_result result;
    *t = (litryn_syntax_tree){0};
    t->allocator = a;
    t->root = LITRYN_SYNTAX_NONE;
    result = litryn_blocks_init(&t->records, a, sizeof(litryn_syntax_record), measure_syntax);
    if (result == LITRYN_OK)
    {
        result = litryn_tokens_init(&t->ledger, a);
    }
    return result;
}

void litryn_syntax_storage_destroy(litryn_syntax_tree *t)
{
    litryn_blocks_destroy(&t->records);
    litryn_blocks_destroy(&t->ledger);
}

litryn_result litryn_syntax_builder_init(litryn_syntax_builder *b, litryn_allocator a)
{
    litryn_result r;
    *b = (litryn_syntax_builder){0};
    b->allocator = a;
    b->root = LITRYN_SYNTAX_NONE;
    r = litryn_vector_init(&b->nodes, a, sizeof(litryn_syntax_node_record),
                           _Alignof(litryn_syntax_node_record));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&b->diagnostics, a, sizeof(litryn_syntax_diagnostic),
                               _Alignof(litryn_syntax_diagnostic));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&b->checkpoints, a, sizeof(litryn_syntax_checkpoint),
                               _Alignof(litryn_syntax_checkpoint));
    }
    return r;
}

void litryn_syntax_builder_destroy(litryn_syntax_builder *b)
{
    litryn_vector_destroy(&b->nodes);
    litryn_vector_destroy(&b->diagnostics);
    litryn_vector_destroy(&b->checkpoints);
}

litryn_result litryn_syntax_freeze(litryn_blocks *out, litryn_syntax_builder *b, size_t root,
                                   size_t depth)
{
    litryn_vector entries = {0};
    litryn_vector heads = {0};
    litryn_vector links = {0};
    litryn_syntax_node_record *nodes = b->nodes.data;
    const litryn_syntax_diagnostic *diags = b->diagnostics.data;
    size_t id = root;
    size_t count = 0;
    litryn_result result = litryn_vector_init(&entries, b->allocator, sizeof(litryn_syntax_record),
                                              _Alignof(litryn_syntax_record));
    if (result == LITRYN_OK)
    {
        result = litryn_vector_init(&heads, b->allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (result == LITRYN_OK)
    {
        result = litryn_vector_init(&links, b->allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (result == LITRYN_OK)
    {
        result = litryn_vector_reserve(&heads, b->nodes.length);
    }
    if (result == LITRYN_OK)
    {
        result = litryn_vector_reserve(&links, b->diagnostics.length);
    }
    if (result != LITRYN_OK)
    {
        goto done;
    }
    heads.length = b->nodes.length;
    links.length = b->diagnostics.length;
    for (size_t i = 0; i < heads.length; ++i)
    {
        ((size_t *)heads.data)[i] = LITRYN_SYNTAX_NONE;
    }
    for (size_t i = b->diagnostics.length; i != 0; --i)
    {
        const size_t owner = diags[i - 1].node;
        ((size_t *)links.data)[i - 1] = ((size_t *)heads.data)[owner];
        ((size_t *)heads.data)[owner] = i - 1;
    }
    while (id != LITRYN_SYNTAX_NONE && result == LITRYN_OK)
    {
        litryn_syntax_node_record *n = &nodes[id];
        litryn_syntax_record r = {0};
        r.type = LITRYN_SYNTAX_RECORD_NODE;
        r.as.node.length = n->info.length;
        r.as.node.children = n->info.child_count;
        r.as.node.kind = n->info.kind;
        r.as.node.flags = n->info.flags;
        r.as.node.expected = n->info.expected;
        r.as.node.expected_byte = n->info.expected_byte;
        r.as.node.last_child = n->next_sibling == LITRYN_SYNTAX_NONE;
        r.as.node.owns_bytes = n->info.child_count == 0 && n->info.length != 0;
        r.as.node.depth = depth;
        r.as.node.nodes = count++;
        n->serial = entries.length;
        result = litryn_vector_append(&entries, &r, 1);
        if (result != LITRYN_OK)
        {
            break;
        }
        if (n->checkpoint != LITRYN_SYNTAX_NONE)
        {
            r = (litryn_syntax_record){0};
            r.type = LITRYN_SYNTAX_RECORD_CHECKPOINT;
            r.as.checkpoint = ((litryn_syntax_checkpoint *)b->checkpoints.data)[n->checkpoint];
            result = litryn_vector_append(&entries, &r, 1);
        }
        for (size_t i = ((size_t *)heads.data)[id]; i != LITRYN_SYNTAX_NONE && result == LITRYN_OK;
             i = ((size_t *)links.data)[i])
        {
            r = (litryn_syntax_record){0};
            r.type = LITRYN_SYNTAX_RECORD_DIAGNOSTIC;
            r.as.diagnostic.code = diags[i].code;
            r.as.diagnostic.offset = diags[i].start - n->info.start;
            r.as.diagnostic.length = diags[i].length;
            result = litryn_vector_append(&entries, &r, 1);
        }
        if (result != LITRYN_OK)
        {
            break;
        }
        ((litryn_syntax_record *)entries.data)[n->serial].as.node.metadata =
            entries.length - n->serial - 1;
        if (n->first_child != LITRYN_SYNTAX_NONE)
        {
            id = n->first_child;
            ++depth;
            continue;
        }
        for (;;)
        {
            litryn_syntax_record *record =
                &((litryn_syntax_record *)entries.data)[nodes[id].serial];
            record->as.node.entries = entries.length - nodes[id].serial;
            record->as.node.nodes = count - record->as.node.nodes;
            if (id == root)
            {
                id = LITRYN_SYNTAX_NONE;
                break;
            }
            if (nodes[id].next_sibling != LITRYN_SYNTAX_NONE)
            {
                id = nodes[id].next_sibling;
                break;
            }
            id = nodes[id].parent;
            --depth;
        }
    }
    for (size_t i = 0; result == LITRYN_OK && i < entries.length; ++i)
    {
        result = litryn_blocks_append(out, &((litryn_syntax_record *)entries.data)[i]);
    }
    if (result == LITRYN_OK)
    {
        result = litryn_blocks_finish(out);
    }
done:
    litryn_vector_destroy(&entries);
    litryn_vector_destroy(&heads);
    litryn_vector_destroy(&links);
    return result;
}

litryn_result litryn_syntax_tree_create(litryn_allocator a, litryn_syntax_tree **out)
{
    void *memory = NULL;
    litryn_syntax_tree *t;
    litryn_result result;
    if (out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    result = litryn_allocate(a, sizeof(*t), _Alignof(litryn_syntax_tree), &memory);
    if (result != LITRYN_OK)
    {
        return result;
    }
    t = memory;
    result = litryn_syntax_storage_init(t, a);
    if (result != LITRYN_OK)
    {
        litryn_syntax_tree_destroy(t);
        return result;
    }
    *out = t;
    return LITRYN_OK;
}

void litryn_syntax_tree_destroy(litryn_syntax_tree *t)
{
    if (t != NULL)
    {
        const litryn_allocator a = t->allocator;
        litryn_syntax_storage_destroy(t);
        litryn_deallocate(a, t, sizeof(*t), _Alignof(litryn_syntax_tree));
    }
}

void litryn_syntax_tree_test_fail_ledger_retain(litryn_syntax_tree *tree, size_t retain_ordinal)
{
    if (tree != NULL)
    {
        tree->test_ledger_retain_failure = retain_ordinal;
    }
}

litryn_u64 litryn_syntax_tree_source_revision(const litryn_syntax_tree *t)
{
    return t == NULL ? 0 : t->source_revision;
}

size_t litryn_syntax_tree_source_length(const litryn_syntax_tree *t)
{
    return t == NULL ? 0 : t->source_length;
}

size_t litryn_syntax_tree_node_count(const litryn_syntax_tree *t)
{
    return t == NULL ? 0 : t->records.total[1];
}

size_t litryn_syntax_tree_root(const litryn_syntax_tree *t)
{
    return t == NULL ? LITRYN_SYNTAX_NONE : t->root;
}

size_t litryn_syntax_tree_ledger_count(const litryn_syntax_tree *t)
{
    return t == NULL ? 0 : t->ledger.count;
}

size_t litryn_syntax_tree_diagnostic_count(const litryn_syntax_tree *t)
{
    return t == NULL ? 0 : t->records.total[2];
}

size_t litryn_syntax_entry(const litryn_syntax_tree *t, size_t id)
{
    return litryn_blocks_find(&t->records, 1, id);
}

const litryn_syntax_record *litryn_syntax_record_at(const litryn_syntax_tree *t, size_t e)
{
    return litryn_blocks_get(&t->records, e);
}

const litryn_syntax_checkpoint *litryn_syntax_checkpoint_at(const litryn_syntax_tree *t, size_t e)
{
    const litryn_syntax_record *r = litryn_syntax_record_at(t, e);
    if (r->as.node.metadata != 0)
    {
        r = litryn_syntax_record_at(t, e + 1);
        if (r->type == LITRYN_SYNTAX_RECORD_CHECKPOINT)
        {
            return &r->as.checkpoint;
        }
    }
    return NULL;
}

size_t litryn_syntax_parent_entry(const litryn_syntax_tree *t, size_t entry)
{
    const size_t depth = litryn_syntax_record_at(t, entry)->as.node.depth;
    if (depth == 0)
    {
        return LITRYN_SYNTAX_NONE;
    }
    return litryn_blocks_find_previous_minimum(&t->records, entry, depth);
}

static size_t entry_node(const litryn_syntax_tree *t, size_t e)
{
    size_t prefix[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&t->records, e, prefix);
    return prefix[1];
}

litryn_result litryn_syntax_tree_node(const litryn_syntax_tree *t, size_t id,
                                      litryn_syntax_node_info *out)
{
    const litryn_syntax_record *r;
    litryn_syntax_node_info info = {0};
    size_t prefix[LITRYN_BLOCK_METRICS];
    size_t e;
    if (t == NULL || out == NULL || id >= t->records.total[1])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    e = litryn_syntax_entry(t, id);
    r = litryn_syntax_record_at(t, e);
    litryn_blocks_prefix(&t->records, e, prefix);
    info.kind = r->as.node.kind;
    info.flags = r->as.node.flags;
    info.start = prefix[0];
    info.length = r->as.node.length;
    info.child_count = r->as.node.children;
    info.expected = r->as.node.expected;
    info.expected_byte = r->as.node.expected_byte;
    if (r->as.node.owns_bytes)
    {
        const size_t first = litryn_blocks_find(&t->ledger, 0, info.start);
        const size_t last = litryn_blocks_find(&t->ledger, 0, info.start + info.length - 1);
        info.slice_count = last - first + 1;
    }
    *out = info;
    return LITRYN_OK;
}

litryn_result litryn_syntax_tree_first_child(const litryn_syntax_tree *t, size_t id, size_t *out)
{
    const litryn_syntax_record *r;
    if (t == NULL || out == NULL || id >= t->records.total[1])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    r = litryn_syntax_record_at(t, litryn_syntax_entry(t, id));
    *out = r->as.node.children == 0 ? LITRYN_SYNTAX_NONE : id + 1;
    return LITRYN_OK;
}

litryn_result litryn_syntax_tree_next_sibling(const litryn_syntax_tree *t, size_t id, size_t *out)
{
    const litryn_syntax_record *r;
    if (t == NULL || out == NULL || id >= t->records.total[1])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    r = litryn_syntax_record_at(t, litryn_syntax_entry(t, id));
    *out = r->as.node.last_child ? LITRYN_SYNTAX_NONE : id + r->as.node.nodes;
    return LITRYN_OK;
}

litryn_result litryn_syntax_tree_slice(const litryn_syntax_tree *t, size_t id, size_t index,
                                       litryn_syntax_slice *out)
{
    litryn_syntax_node_info n;
    litryn_syntax_slice slice;
    litryn_token token;
    size_t end;
    if (out == NULL || litryn_syntax_tree_node(t, id, &n) != LITRYN_OK || index >= n.slice_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    slice.token_index = litryn_blocks_find(&t->ledger, 0, n.start) + index;
    token = litryn_tokens_get(&t->ledger, slice.token_index);
    slice.start = token.start > n.start ? token.start : n.start;
    end = token.start + token.length < n.start + n.length ? token.start + token.length
                                                          : n.start + n.length;
    slice.length = end - slice.start;
    *out = slice;
    return LITRYN_OK;
}

litryn_result litryn_syntax_tree_ledger_token(const litryn_syntax_tree *t, size_t index,
                                              litryn_token *out)
{
    if (t == NULL || out == NULL || index >= t->ledger.count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = litryn_tokens_get(&t->ledger, index);
    return LITRYN_OK;
}

litryn_result litryn_syntax_tree_diagnostic(const litryn_syntax_tree *t, size_t index,
                                            litryn_syntax_diagnostic *out)
{
    size_t e;
    size_t owner;
    size_t prefix[LITRYN_BLOCK_METRICS];
    const litryn_syntax_record *r;
    if (t == NULL || out == NULL || index >= t->records.total[2])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    e = litryn_blocks_find(&t->records, 2, index);
    owner = e;
    r = litryn_syntax_record_at(t, e);
    while (litryn_syntax_record_at(t, owner)->type != LITRYN_SYNTAX_RECORD_NODE)
    {
        --owner;
    }
    litryn_blocks_prefix(&t->records, owner, prefix);
    *out = (litryn_syntax_diagnostic){
        .code = r->as.diagnostic.code,
        .start = prefix[0] + r->as.diagnostic.offset,
        .length = r->as.diagnostic.length,
        .node = entry_node(t, owner),
    };
    return LITRYN_OK;
}

const char *litryn_syntax_kind_name(litryn_syntax_kind value)
{
    switch (value)
    {
        case LITRYN_SYNTAX_SOURCE:
            return "SOURCE";
        case LITRYN_SYNTAX_CONTENT:
            return "CONTENT";
        case LITRYN_SYNTAX_RAW_CONTENT:
            return "RAW_CONTENT";
        case LITRYN_SYNTAX_BLANK_LINE:
            return "BLANK_LINE";
        case LITRYN_SYNTAX_PARAGRAPH:
            return "PARAGRAPH";
        case LITRYN_SYNTAX_SOFT_NEWLINE:
            return "SOFT_NEWLINE";
        case LITRYN_SYNTAX_PROSE_ESCAPE:
            return "PROSE_ESCAPE";
        case LITRYN_SYNTAX_EMPHASIS:
            return "EMPHASIS";
        case LITRYN_SYNTAX_STRONG:
            return "STRONG";
        case LITRYN_SYNTAX_STRIKE:
            return "STRIKE";
        case LITRYN_SYNTAX_STANDALONE_CONSTRUCT:
            return "STANDALONE_CONSTRUCT";
        case LITRYN_SYNTAX_CONSTRUCT:
            return "CONSTRUCT";
        case LITRYN_SYNTAX_NAME:
            return "NAME";
        case LITRYN_SYNTAX_QUALIFIED_NAME:
            return "QUALIFIED_NAME";
        case LITRYN_SYNTAX_ARGUMENTS:
            return "ARGUMENTS";
        case LITRYN_SYNTAX_POSITIONAL_ARGUMENT:
            return "POSITIONAL_ARGUMENT";
        case LITRYN_SYNTAX_BINDING:
            return "BINDING";
        case LITRYN_SYNTAX_STRING:
            return "STRING";
        case LITRYN_SYNTAX_INTEGER:
            return "INTEGER";
        case LITRYN_SYNTAX_DECIMAL:
            return "DECIMAL";
        case LITRYN_SYNTAX_QUANTITY:
            return "QUANTITY";
        case LITRYN_SYNTAX_PERCENTAGE:
            return "PERCENTAGE";
        case LITRYN_SYNTAX_BOOLEAN:
            return "BOOLEAN";
        case LITRYN_SYNTAX_NONE_VALUE:
            return "NONE_VALUE";
        case LITRYN_SYNTAX_SYMBOL:
            return "SYMBOL";
        case LITRYN_SYNTAX_SEQUENCE:
            return "SEQUENCE";
        case LITRYN_SYNTAX_RECORD:
            return "RECORD";
        case LITRYN_SYNTAX_GROUP:
            return "GROUP";
        case LITRYN_SYNTAX_UNARY:
            return "UNARY";
        case LITRYN_SYNTAX_BINARY:
            return "BINARY";
        case LITRYN_SYNTAX_TOKEN:
            return "TOKEN";
        case LITRYN_SYNTAX_OPERATOR:
            return "OPERATOR";
        case LITRYN_SYNTAX_TRIVIA:
            return "TRIVIA";
        case LITRYN_SYNTAX_COMMENT:
            return "COMMENT";
        case LITRYN_SYNTAX_MISSING:
            return "MISSING";
        case LITRYN_SYNTAX_LUA:
            return "LUA";
        case LITRYN_SYNTAX_LUA_BODY:
            return "LUA_BODY";
        case LITRYN_SYNTAX_NEWLINE:
        case LITRYN_SYNTAX_SPACE:
            return "SPACE";
        case LITRYN_SYNTAX_LUA_PAYLOAD:
            return "LUA_PAYLOAD";
        case LITRYN_SYNTAX_LITERAL:
            return "LITERAL";
        case LITRYN_SYNTAX_LITERAL_PAYLOAD:
            return "LITERAL_PAYLOAD";
        case LITRYN_SYNTAX_MATH:
            return "MATH";
        case LITRYN_SYNTAX_MATH_PAYLOAD:
            return "MATH_PAYLOAD";
        case LITRYN_SYNTAX_SUPERSCRIPT:
            return "SUPERSCRIPT";
        case LITRYN_SYNTAX_SUBSCRIPT:
            return "SUBSCRIPT";
        case LITRYN_SYNTAX_CELL_SEPARATOR:
            return "CELL_SEPARATOR";
        case LITRYN_SYNTAX_ERROR:
            return "ERROR";
        default:
            return "UNKNOWN_SYNTAX_CODE";
    }
}

const char *litryn_syntax_diagnostic_name(litryn_syntax_diagnostic_code value)
{
    switch (value)
    {
        case LITRYN_SYNTAX_DIAG_QUANTITY_OPERAND:
            return "QUANTITY_OPERAND";
        case LITRYN_SYNTAX_DIAG_LUA_HEADER:
            return "LUA_HEADER";
        case LITRYN_SYNTAX_DIAG_CONTENT_COUNT:
            return "CONTENT_COUNT";
        case LITRYN_SYNTAX_DIAG_UNTERMINATED_LITERAL:
            return "UNTERMINATED_LITERAL";
        case LITRYN_SYNTAX_DIAG_UNTERMINATED_MATH:
            return "UNTERMINATED_MATH";
        case LITRYN_SYNTAX_DIAG_SPACE_KIND:
            return "SPACE_KIND";
        case LITRYN_SYNTAX_DIAG_EMPTY_OPTIONS:
            return "EMPTY_OPTIONS";
        case LITRYN_SYNTAX_DIAG_CONTENT_VALUE:
            return "CONTENT_VALUE";
        case LITRYN_SYNTAX_DIAG_BARE_GROUP:
            return "BARE_GROUP";
        case LITRYN_SYNTAX_DIAG_OPERATOR_SPACING:
            return "OPERATOR_SPACING";
        case LITRYN_SYNTAX_DIAG_LUA_STRING:
            return "LUA_STRING";
        case LITRYN_SYNTAX_DIAG_MISSING:
            return "MISSING";
        case LITRYN_SYNTAX_DIAG_UNEXPECTED:
            return "UNEXPECTED";
        case LITRYN_SYNTAX_DIAG_AGGREGATE:
            return "AGGREGATE";
        case LITRYN_SYNTAX_DIAG_STRING_ESCAPE:
            return "STRING_ESCAPE";
        case LITRYN_SYNTAX_DIAG_STRING_BYTE:
            return "STRING_BYTE";
        case LITRYN_SYNTAX_DIAG_NESTING:
            return "NESTING";
        case LITRYN_SYNTAX_DIAG_PROSE_ESCAPE:
            return "PROSE_ESCAPE";
        default:
            return "UNKNOWN_SYNTAX_CODE";
    }
}
