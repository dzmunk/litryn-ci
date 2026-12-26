#include "authored_profile.h"

#include "litryn/vector.h"
#include "syntax_internal.h"

#include <stdalign.h>
#include <string.h>

typedef enum profile_task_kind
{
    PROFILE_TASK_NODE,
    PROFILE_TASK_END_CONTEXT
} profile_task_kind;

typedef struct profile_task
{
    profile_task_kind kind;
    litryn_authored_handle node;
    size_t context;
    size_t depth;
} profile_task;

typedef struct profile_shape
{
    litryn_authored_handle body;
    litryn_authored_profile_mark strong;
    litryn_authored_profile_mark emphasis;
} profile_shape;

struct litryn_authored_profile_projection
{
    litryn_allocator allocator;
    const litryn_authored_result *result; /* Borrowed through every query. */
    litryn_authored_profile_disposition disposition;
    litryn_authored_profile_reason reason;
    litryn_vector blocks;
    litryn_vector contexts;
    litryn_vector events;
    litryn_authored_profile_measurement measurement;
    bool windowed, bounded;
    size_t window_start, window_end;
    const litryn_authored_profile_request *request; /* Borrowed while projecting. */
    litryn_authored_realized realized;              /* Its caller's, as `result` is. */
};

static bool add_size(size_t left, size_t right, size_t *out)
{
    if (right > SIZE_MAX - left)
    {
        return false;
    }
    *out = left + right;
    return true;
}

static litryn_result append_measured(litryn_authored_profile_projection *projection,
                                     litryn_vector *vector, const void *value)
{
    const size_t old_capacity = vector->capacity;
    litryn_result status = litryn_vector_append(vector, value, 1);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (vector->capacity != old_capacity)
    {
        const size_t bytes = vector->capacity * vector->element_size;
        if (!add_size(projection->measurement.allocated_bytes, bytes,
                      &projection->measurement.allocated_bytes))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        ++projection->measurement.allocation_calls;
    }
    return LITRYN_OK;
}

static litryn_result node_info(litryn_authored_profile_projection *projection,
                               litryn_authored_handle node, litryn_authored_node_info *out)
{
    ++projection->measurement.authored_records_inspected;
    return litryn_authored_result_node(projection->result, node, out);
}

static litryn_result origin_with_role(const litryn_authored_result *result,
                                      litryn_authored_handle node, litryn_authored_origin_role role,
                                      litryn_authored_origin *out_origin)
{
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, node, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        status = litryn_authored_result_origin(result, node, i, &origin);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (origin.role == role)
        {
            *out_origin = origin;
            return LITRYN_OK;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static bool node_has_profile_issue(const litryn_authored_node_info *info)
{
    return info->issue_count != 0 ||
           (info->flags &
            (LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE |
             LITRYN_AUTHORED_NODE_HAS_ISSUES | LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)) != 0;
}

/* The projection refused, for a reason: no blocks, contexts or events. */
static litryn_result refuse(litryn_authored_profile_projection *projection,
                            litryn_authored_profile_disposition disposition,
                            litryn_authored_profile_reason reason)
{
    projection->disposition = disposition;
    projection->reason = reason;
    projection->blocks.length = 0;
    litryn_vector_clear(&projection->contexts);
    litryn_vector_clear(&projection->events);
    return LITRYN_OK;
}

static size_t syntax_record_start(const litryn_syntax_tree *syntax, size_t entry)
{
    size_t prefix[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&syntax->records, entry, prefix);
    return prefix[0];
}

static litryn_result syntax_leaf_at(const litryn_syntax_tree *syntax, size_t position,
                                    size_t *out_entry,
                                    litryn_authored_profile_measurement *measurement)
{
    if (position >= syntax->source_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t entry = litryn_blocks_find(&syntax->records, 0, position);
    const litryn_syntax_record *record = litryn_syntax_record_at(syntax, entry);
    ++measurement->syntax_records_inspected;
    if (record == NULL || record->type != LITRYN_SYNTAX_RECORD_NODE ||
        !record->as.node.owns_bytes || position < syntax_record_start(syntax, entry) ||
        position - syntax_record_start(syntax, entry) >= record->as.node.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_entry = entry;
    return LITRYN_OK;
}

litryn_result litryn_authored_profile_root_content(const litryn_authored_result *result,
                                                   litryn_authored_handle *out_body,
                                                   litryn_authored_origin *out_origin)
{
    if (out_body == NULL || out_origin == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_authored_result_root_content(result, out_body);
    if (status != LITRYN_OK)
    {
        return status;
    }
    return origin_with_role(result, *out_body, LITRYN_AUTHORED_ORIGIN_WHOLE, out_origin);
}

/* Shared private association helpers for consumers of the current profile. */
static litryn_result litryn_authored_profile_validate_association(
    const litryn_source *source, const litryn_syntax_tree *syntax,
    const litryn_authored_result *result, litryn_source_id source_id, litryn_u64 expected_revision,
    size_t expected_length)
{
    if (source == NULL || syntax == NULL || result == NULL || !litryn_source_id_is_valid(source_id))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(source) != expected_revision ||
        litryn_syntax_tree_source_revision(syntax) != expected_revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (litryn_source_length(source) != expected_length ||
        litryn_syntax_tree_source_length(syntax) != expected_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_authored_result_validate_source(result, 0, source_id, source);
}

static litryn_result validate_state(const litryn_authored_profile_request *request)
{
    if (request == NULL || !litryn_authored_handle_is_valid(request->root))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_authored_profile_validate_association(
        request->source, request->syntax, request->result, request->source_id,
        request->expected_revision, request->expected_length);
}

static litryn_result source_origin_equals(litryn_authored_profile_projection *projection,
                                          const litryn_authored_profile_request *request,
                                          litryn_authored_origin origin, const char *expected,
                                          bool *out_equal)
{
    const size_t length = strlen(expected);
    unsigned char bytes[16];
    if (origin.source_entry != 0 || origin.length != length || length > sizeof(bytes))
    {
        *out_equal = false;
        return LITRYN_OK;
    }
    litryn_result status = litryn_source_copy(request->source, request->expected_revision,
                                              origin.start, origin.length, bytes);
    if (status != LITRYN_OK)
    {
        return status;
    }
    projection->measurement.source_bytes_inspected += origin.length;
    *out_equal = memcmp(bytes, expected, length) == 0;
    return LITRYN_OK;
}

static litryn_result name_relation(litryn_authored_profile_projection *projection,
                                   const litryn_authored_profile_request *request,
                                   litryn_authored_handle node, const char *expected,
                                   bool *out_exact, bool *out_qualified_tail,
                                   litryn_authored_origin *out_name_origin)
{
    litryn_authored_name name;
    size_t count;
    litryn_result status = litryn_authored_result_name(request->result, node, &name);
    ++projection->measurement.authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_authored_result_name_segment_count(request->result, name, &count);
    ++projection->measurement.authored_records_inspected;
    if (status != LITRYN_OK || count == 0)
    {
        return status == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : status;
    }
    status = litryn_authored_result_name_segment(request->result, name, count - 1, out_name_origin);
    ++projection->measurement.authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    bool equal;
    status = source_origin_equals(projection, request, *out_name_origin, expected, &equal);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_exact = count == 1 && equal;
    *out_qualified_tail = count > 1 && equal;
    return LITRYN_OK;
}

static litryn_result verify_root_placement(litryn_authored_profile_projection *projection,
                                           const litryn_authored_profile_request *request,
                                           litryn_authored_profile_root_kind kind,
                                           litryn_authored_handle content)
{
    litryn_authored_handle body;
    litryn_authored_origin body_origin;
    litryn_authored_origin root_origin;
    litryn_result status =
        litryn_authored_handle_is_valid(content)
            ? origin_with_role(request->result, content, LITRYN_AUTHORED_ORIGIN_WHOLE, &body_origin)
            : litryn_authored_profile_root_content(request->result, &body, &body_origin);
    projection->measurement.authored_records_inspected += 2;
    if (status != LITRYN_OK)
    {
        return status;
    }

    status = origin_with_role(request->result, request->root, LITRYN_AUTHORED_ORIGIN_WHOLE,
                              &root_origin);
    ++projection->measurement.authored_records_inspected;
    if (status != LITRYN_OK || root_origin.source_entry != 0)
    {
        return status == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : status;
    }
    size_t entry;
    status = syntax_leaf_at(request->syntax, root_origin.start, &entry, &projection->measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (kind == LITRYN_AUTHORED_PROFILE_ROOT_CONTENT)
    {
        /* Explicit query of a real Content body, or for pieces a literal group. It does not
         * authorize changing its enclosing wrapper; the operation must prove that separately. */
        while (entry != LITRYN_SYNTAX_NONE)
        {
            const litryn_syntax_record *record = litryn_syntax_record_at(request->syntax, entry);
            ++projection->measurement.syntax_records_inspected;
            if (record && record->type == LITRYN_SYNTAX_RECORD_NODE &&
                (record->as.node.kind == LITRYN_SYNTAX_CONTENT ||
                 (request->pieces && record->as.node.kind == LITRYN_SYNTAX_LITERAL)) &&
                syntax_record_start(request->syntax, entry) == root_origin.start &&
                record->as.node.length == root_origin.length && !record->as.node.flags)
            {
                return LITRYN_OK;
            }
            entry = litryn_syntax_parent_entry(request->syntax, entry);
        }
        return refuse(projection, LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE,
                      LITRYN_AUTHORED_PROFILE_REASON_ROOT_CONTENT);
    }
    const litryn_syntax_kind wanted = kind == LITRYN_AUTHORED_PROFILE_ROOT_PARAGRAPH
                                          ? LITRYN_SYNTAX_PARAGRAPH
                                          : LITRYN_SYNTAX_CONSTRUCT;
    while (entry != LITRYN_SYNTAX_NONE)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(request->syntax, entry);
        ++projection->measurement.syntax_records_inspected;
        if (record != NULL && record->type == LITRYN_SYNTAX_RECORD_NODE &&
            record->as.node.kind == wanted &&
            syntax_record_start(request->syntax, entry) == root_origin.start)
        {
            if (wanted != LITRYN_SYNTAX_PARAGRAPH || record->as.node.length == root_origin.length)
            {
                break;
            }
        }
        entry = litryn_syntax_parent_entry(request->syntax, entry);
    }
    if (entry == LITRYN_SYNTAX_NONE)
    {
        return refuse(projection, LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE,
                      LITRYN_AUTHORED_PROFILE_REASON_ROOT_CONTENT);
    }
    size_t owner = litryn_syntax_parent_entry(request->syntax, entry);
    if (kind != LITRYN_AUTHORED_PROFILE_ROOT_PARAGRAPH)
    {
        const litryn_syntax_record *wrapper = litryn_syntax_record_at(request->syntax, owner);
        if (kind == LITRYN_AUTHORED_PROFILE_ROOT_STYLE && wrapper != NULL &&
            wrapper->type == LITRYN_SYNTAX_RECORD_NODE &&
            wrapper->as.node.kind == LITRYN_SYNTAX_PARAGRAPH)
        {
            /* A selected wrapper is a complete flow only when this Paragraph
             * has no other meaningful source children. */
            for (size_t i = owner + 1 + wrapper->as.node.metadata;
                 i < owner + wrapper->as.node.entries;)
            {
                const litryn_syntax_record *child = litryn_syntax_record_at(request->syntax, i);
                ++projection->measurement.syntax_records_inspected;
                if (child->type != LITRYN_SYNTAX_RECORD_NODE ||
                    (i != entry && child->as.node.kind != LITRYN_SYNTAX_TRIVIA &&
                     child->as.node.kind != LITRYN_SYNTAX_COMMENT))
                {
                    return refuse(projection, LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE,
                                  LITRYN_AUTHORED_PROFILE_REASON_ROOT_CONTENT);
                }
                i += child->as.node.entries;
            }
        }
        else if (wrapper == NULL || wrapper->type != LITRYN_SYNTAX_RECORD_NODE ||
                 wrapper->as.node.kind != LITRYN_SYNTAX_STANDALONE_CONSTRUCT)
        {
            return refuse(projection, LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE,
                          LITRYN_AUTHORED_PROFILE_REASON_ROOT_CONTENT);
        }
        owner = litryn_syntax_parent_entry(request->syntax, owner);
    }
    const litryn_syntax_record *owner_record = litryn_syntax_record_at(request->syntax, owner);
    ++projection->measurement.syntax_records_inspected;
    if (owner == LITRYN_SYNTAX_NONE || owner_record == NULL ||
        owner_record->type != LITRYN_SYNTAX_RECORD_NODE ||
        (owner_record->as.node.kind != LITRYN_SYNTAX_SOURCE &&
         owner_record->as.node.kind != LITRYN_SYNTAX_CONTENT) ||
        body_origin.source_entry != 0 ||
        syntax_record_start(request->syntax, owner) != body_origin.start ||
        owner_record->as.node.length != body_origin.length)
    {
        return refuse(projection, LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE,
                      LITRYN_AUTHORED_PROFILE_REASON_ROOT_CONTENT);
    }
    if (litryn_authored_handle_is_valid(content))
    {
        litryn_authored_node_info info;
        status = node_info(projection, content, &info);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (info.kind != LITRYN_AUTHORED_CONTENT)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        bool found = false;
        size_t low = 0;
        size_t high = info.child_count;
        while (low < high)
        {
            const size_t mid = low + (high - low) / 2;
            litryn_authored_handle child;
            litryn_authored_origin origin;
            status = litryn_authored_result_child(request->result, content, mid, &child);
            if (status == LITRYN_OK)
            {
                status =
                    origin_with_role(request->result, child, LITRYN_AUTHORED_ORIGIN_WHOLE, &origin);
            }
            projection->measurement.authored_records_inspected += 2;
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (origin.start < root_origin.start)
            {
                low = mid + 1;
            }
            else
            {
                high = mid;
            }
        }
        if (low < info.child_count)
        {
            litryn_authored_handle child;
            status = litryn_authored_result_child(request->result, content, low, &child);
            ++projection->measurement.authored_records_inspected;
            if (status != LITRYN_OK)
            {
                return status;
            }
            found = litryn_authored_handle_equal(child, request->root);
        }
        if (!found)
        {
            return refuse(projection, LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE,
                          LITRYN_AUTHORED_PROFILE_REASON_ROOT_CONTENT);
        }
    }
    return LITRYN_OK;
}

static litryn_authored_profile_mark unspecified_mark(void)
{
    litryn_authored_profile_mark mark = {0};
    mark.value = LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED;
    mark.supplier = litryn_authored_handle_null();
    return mark;
}

static litryn_result read_boolean_property(litryn_authored_profile_projection *projection,
                                           const litryn_authored_profile_request *request,
                                           litryn_authored_handle binding, bool weight,
                                           litryn_authored_profile_mark *out_mark)
{
    litryn_authored_node_info info;
    litryn_result status = node_info(projection, binding, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (info.kind != LITRYN_AUTHORED_BINDING || info.entry_count != 1)
    {
        return refuse(projection, LITRYN_AUTHORED_PROFILE_REJECTED,
                      LITRYN_AUTHORED_PROFILE_REASON_PROPERTY_TYPE);
    }
    litryn_authored_entry value_entry;
    status = litryn_authored_result_entry(request->result, binding, 0, &value_entry);
    ++projection->measurement.authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (value_entry.kind != LITRYN_AUTHORED_ENTRY_VALUE)
    {
        return refuse(projection, LITRYN_AUTHORED_PROFILE_REJECTED,
                      LITRYN_AUTHORED_PROFILE_REASON_PROPERTY_TYPE);
    }
    status = node_info(projection, value_entry.target, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* A weight may be a shared value's name or a value function's call: valid, but computed. */
    if (info.kind == LITRYN_AUTHORED_LUA || info.kind == LITRYN_AUTHORED_BINARY ||
        info.kind == LITRYN_AUTHORED_UNARY ||
        (weight && (info.kind == LITRYN_AUTHORED_SYMBOL ||
                    info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)))
    {
        return refuse(projection, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
                      LITRYN_AUTHORED_PROFILE_REASON_COMPUTED_PROPERTY);
    }
    /* `italic` is a Boolean; `font-weight` a whole number from 1 to 1000 (LANGUAGE §6). */
    if (info.kind != (weight ? LITRYN_AUTHORED_NUMBER_LITERAL : LITRYN_AUTHORED_BOOLEAN_LITERAL) ||
        node_has_profile_issue(&info))
    {
        return refuse(projection, LITRYN_AUTHORED_PROFILE_REJECTED,
                      LITRYN_AUTHORED_PROFILE_REASON_PROPERTY_TYPE);
    }
    litryn_u32 value = 0;
    if (weight)
    {
        /* Plain digits only, no leading zero: a profile reads shapes, never arithmetic. The mark
         * is strong from 700, the weight \strong sets: Bold turns a lighter weight to 700 and
         * splits a heavier one's scope as it splits \strong's. */
        litryn_authored_origin spelled;
        status = origin_with_role(request->result, value_entry.target, LITRYN_AUTHORED_ORIGIN_WHOLE,
                                  &spelled);
        ++projection->measurement.authored_records_inspected;
        char digits[4];
        if (status == LITRYN_OK && spelled.length && spelled.length <= sizeof(digits))
        {
            status = litryn_authored_result_copy_origin(
                request->result, &spelled, request->source_id, request->source, digits);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        unsigned number = 0;
        bool plain = spelled.length && spelled.length <= sizeof(digits) && digits[0] != '0';
        for (size_t k = 0; plain && k < spelled.length; ++k)
        {
            plain = digits[k] >= '0' && digits[k] <= '9';
            number = number * 10u + (unsigned)(digits[k] - '0');
        }
        if (!plain || number > 1000u)
        {
            return refuse(projection, LITRYN_AUTHORED_PROFILE_REJECTED,
                          LITRYN_AUTHORED_PROFILE_REASON_PROPERTY_TYPE);
        }
        value = number >= 700u;
    }
    else
    {
        status = litryn_authored_result_scalar(request->result, value_entry.target, &value);
        ++projection->measurement.authored_records_inspected;
        if (status != LITRYN_OK || value > 1)
        {
            return status == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : status;
        }
    }
    out_mark->value =
        value == 0 ? LITRYN_AUTHORED_PROFILE_MARK_FALSE : LITRYN_AUTHORED_PROFILE_MARK_TRUE;
    out_mark->has_supplier = true;
    out_mark->supplier = binding;
    status = origin_with_role(request->result, value_entry.target, LITRYN_AUTHORED_ORIGIN_WHOLE,
                              &out_mark->origin);
    ++projection->measurement.authored_records_inspected;
    return status;
}

static litryn_result read_profile_shape(litryn_authored_profile_projection *projection,
                                        const litryn_authored_profile_request *request,
                                        litryn_authored_handle construct, profile_shape *out_shape)
{
    litryn_authored_node_info info;
    litryn_authored_construct_info construct_info;
    litryn_result status = node_info(projection, construct, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return refuse(projection, LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE,
                      LITRYN_AUTHORED_PROFILE_REASON_ROOT_KIND);
    }
    status = litryn_authored_result_construct(request->result, construct, &construct_info);
    ++projection->measurement.authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* A range's projection holding text in a heading, a list item, a caption or a table's cell
     * plans that text in place: the scope is its container, its options untouched, and a range
     * never leaves it (litryn_edit_format_projection_scopes). */
    const litryn_authored_core_form core = construct_info.core_form;
    if (projection->windowed && litryn_authored_text_container(core))
    {
        if (!construct_info.complete || node_has_profile_issue(&info))
        {
            return refuse(projection, LITRYN_AUTHORED_PROFILE_REJECTED,
                          LITRYN_AUTHORED_PROFILE_REASON_SOURCE_ISSUE);
        }
        *out_shape = (profile_shape){.body = litryn_authored_handle_null(),
                                     .strong = unspecified_mark(),
                                     .emphasis = unspecified_mark()};
        for (size_t i = 0; i < info.entry_count; ++i)
        {
            litryn_authored_entry entry;
            status = litryn_authored_result_entry(request->result, construct, i, &entry);
            ++projection->measurement.authored_records_inspected;
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
            {
                if (litryn_authored_handle_is_valid(out_shape->body))
                {
                    return refuse(projection, LITRYN_AUTHORED_PROFILE_REJECTED,
                                  LITRYN_AUTHORED_PROFILE_REASON_BODY_SHAPE);
                }
                out_shape->body = entry.target;
            }
        }
        if (!litryn_authored_handle_is_valid(out_shape->body))
        {
            return refuse(projection, LITRYN_AUTHORED_PROFILE_REJECTED,
                          LITRYN_AUTHORED_PROFILE_REASON_MISSING_BODY);
        }
        return LITRYN_OK;
    }
    litryn_authored_origin name_origin;
    bool exact, qualified;
    /* A \\block is a scope like \\format: its named style and paragraph properties leave strong
     * and emphasis unspecified here; the evaluated text says whether a style sets them. */
    const bool block = construct_info.core_form == LITRYN_AUTHORED_CORE_BLOCK;
    status = name_relation(projection, request, construct, block ? "block" : "format", &exact,
                           &qualified, &name_origin);
    /* A \quote, a \title and an \author are blocks too (LANGUAGE "\quote", "\title, \author"),
     * their only option `style:`. */
    bool quote = false;
    static const char *const quotes[] = {"quote", "title", "author"};
    for (size_t i = 0; i < sizeof(quotes) / sizeof(*quotes) && status == LITRYN_OK && block &&
                       !exact && !qualified;
         ++i)
    {
        status = name_relation(projection, request, construct, quotes[i], &quote, &qualified,
                               &name_origin);
        exact = quote;
    }
    /* A windowed projection (deletion, Enter, typing over a range) plans text in `\color` and
     * `\nobreak{…}` too: a colour, or text kept on one line, as a \format's properties other
     * than font-weight and italic, sets no mark. */
    bool short_form = false;
    static const char *const short_forms[] = {"color", "nobreak"};
    for (size_t i = 0; i < sizeof(short_forms) / sizeof(short_forms[0]) && status == LITRYN_OK &&
                       projection->windowed && !block && !exact && !qualified;
         ++i)
    {
        status = name_relation(projection, request, construct, short_forms[i], &short_form,
                               &qualified, &name_origin);
        exact = short_form;
    }
    /* And in `\\nobreak`, which sets no mark and no property: its text kept on one line. */
    if (status == LITRYN_OK && projection->windowed && !block && !exact && !qualified)
    {
        status = name_relation(projection, request, construct, "nobreak", &short_form, &qualified,
                               &name_origin);
        exact = short_form;
    }
    /* A windowed projection plans a link's text in place too: its one target, positional, and
     * its text properties are a short form's (no mark unless a property sets one); deleting all
     * of its text deletes the link (EDITING "Inside fixed formatting"). Its
     * header is never split or copied (litryn_edit_span_scope_header). */
    const bool link = projection->windowed && core == LITRYN_AUTHORED_CORE_LINK;
    if (status == LITRYN_OK && link)
    {
        short_form = true;
        exact = true;
        qualified = false;
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!exact || (construct_info.core_form != LITRYN_AUTHORED_CORE_STYLE && !block && !link))
    {
        return refuse(projection, LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE,
                      qualified ? LITRYN_AUTHORED_PROFILE_REASON_QUALIFIED_NAME
                                : LITRYN_AUTHORED_PROFILE_REASON_ROOT_KIND);
    }
    const bool source_issue = !construct_info.complete || node_has_profile_issue(&info);
    *out_shape = (profile_shape){
        .body = litryn_authored_handle_null(),
        .strong = unspecified_mark(),
        .emphasis = unspecified_mark(),
    };
    bool has_body = false, has_strong = false, has_emphasis = false;
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        status = litryn_authored_result_entry(request->result, construct, i, &entry);
        ++projection->measurement.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            if (has_body)
            {
                return refuse(projection, LITRYN_AUTHORED_PROFILE_REJECTED,
                              LITRYN_AUTHORED_PROFILE_REASON_BODY_SHAPE);
            }
            has_body = true;
            out_shape->body = entry.target;
            continue;
        }
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT)
        {
            return refuse(projection, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
                          LITRYN_AUTHORED_PROFILE_REASON_POSITIONAL_ARGUMENT);
        }
        litryn_authored_node_info binding_info;
        status = node_info(projection, entry.target, &binding_info);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (binding_info.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT)
        {
            /* Its style's name (a \\format's in a windowed projection, as its other properties
             * are), or a short form's value. */
            if ((!quote && i == 0 && (block || projection->windowed)) || short_form)
            {
                continue;
            }
            return refuse(projection, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
                          LITRYN_AUTHORED_PROFILE_REASON_POSITIONAL_ARGUMENT);
        }

        litryn_authored_origin property_origin;
        bool strong, strong_qualified, emphasis, emphasis_qualified;
        status = name_relation(projection, request, entry.target, "font-weight", &strong,
                               &strong_qualified, &property_origin);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!strong)
        {
            status = name_relation(projection, request, entry.target, "italic", &emphasis,
                                   &emphasis_qualified, &property_origin);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        else
        {
            emphasis = false;
            emphasis_qualified = false;
        }
        if (!strong && !emphasis && (block || projection->windowed))
        {
            continue; /* Another property: no strong or emphasis of its own. */
        }
        if (!strong && !emphasis)
        {
            (void)strong_qualified;
            (void)emphasis_qualified;
            return refuse(projection, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
                          LITRYN_AUTHORED_PROFILE_REASON_UNKNOWN_PROPERTY);
        }
        bool *seen = strong ? &has_strong : &has_emphasis;
        if (*seen)
        {
            return refuse(projection, LITRYN_AUTHORED_PROFILE_REJECTED,
                          LITRYN_AUTHORED_PROFILE_REASON_DUPLICATE_PROPERTY);
        }
        *seen = true;
        status = read_boolean_property(projection, request, entry.target, strong,
                                       strong ? &out_shape->strong : &out_shape->emphasis);
        if (status != LITRYN_OK || projection->disposition != LITRYN_AUTHORED_PROFILE_VALID)
        {
            return status;
        }
    }
    if (!has_body)
    {
        return refuse(projection, LITRYN_AUTHORED_PROFILE_REJECTED,
                      LITRYN_AUTHORED_PROFILE_REASON_MISSING_BODY);
    }
    if (source_issue)
    {
        return refuse(projection, LITRYN_AUTHORED_PROFILE_REJECTED,
                      LITRYN_AUTHORED_PROFILE_REASON_SOURCE_ISSUE);
    }
    litryn_authored_node_info body_info;
    status = node_info(projection, out_shape->body, &body_info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (body_info.kind != LITRYN_AUTHORED_CONTENT || node_has_profile_issue(&body_info))
    {
        return refuse(projection, LITRYN_AUTHORED_PROFILE_REJECTED,
                      LITRYN_AUTHORED_PROFILE_REASON_SOURCE_ISSUE);
    }
    return LITRYN_OK;
}

static litryn_result add_context(litryn_authored_profile_projection *projection,
                                 litryn_authored_profile_context_kind kind,
                                 litryn_authored_handle owner, litryn_authored_handle body,
                                 size_t parent, litryn_authored_profile_mark local_strong,
                                 litryn_authored_profile_mark local_emphasis,
                                 litryn_authored_profile_mark local_strike, size_t *out_context)
{
    litryn_authored_profile_context context = {0};
    context.kind = kind;
    context.owner = owner;
    context.parent = parent;
    context.local_strong = local_strong;
    context.local_emphasis = local_emphasis;
    context.local_strike = local_strike;
    context.effective_strong =
        local_strong.has_supplier ? local_strong
        : parent == LITRYN_AUTHORED_PROFILE_INDEX_NONE
            ? unspecified_mark()
            : ((const litryn_authored_profile_context *)projection->contexts.data)[parent]
                  .effective_strong;
    context.effective_emphasis =
        local_emphasis.has_supplier ? local_emphasis
        : parent == LITRYN_AUTHORED_PROFILE_INDEX_NONE
            ? unspecified_mark()
            : ((const litryn_authored_profile_context *)projection->contexts.data)[parent]
                  .effective_emphasis;
    context.effective_strike =
        local_strike.has_supplier ? local_strike
        : parent == LITRYN_AUTHORED_PROFILE_INDEX_NONE
            ? unspecified_mark()
            : ((const litryn_authored_profile_context *)projection->contexts.data)[parent]
                  .effective_strike;
    context.has_whole_origin =
        origin_with_role(projection->result, owner, LITRYN_AUTHORED_ORIGIN_WHOLE,
                         &context.whole_origin) == LITRYN_OK;
    const litryn_authored_profile_context *up =
        parent == LITRYN_AUTHORED_PROFILE_INDEX_NONE
            ? NULL
            : &((const litryn_authored_profile_context *)projection->contexts.data)[parent];
    /* \\underline's mark is its own, as \\strike's is: the wrapper and its whole origin. */
    context.local_underline =
        kind == LITRYN_AUTHORED_PROFILE_CONTEXT_UNDERLINE && context.has_whole_origin
            ? (litryn_authored_profile_mark){.value = LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                                             .has_supplier = true,
                                             .supplier = owner,
                                             .origin = context.whole_origin}
            : unspecified_mark();
    context.effective_underline = context.local_underline.has_supplier ? context.local_underline
                                  : up                                 ? up->effective_underline
                                                                       : unspecified_mark();
    context.effective_superscript = up ? up->effective_superscript : unspecified_mark();
    context.effective_subscript = up ? up->effective_subscript : unspecified_mark();
    if ((kind == LITRYN_AUTHORED_PROFILE_CONTEXT_SUPERSCRIPT ||
         kind == LITRYN_AUTHORED_PROFILE_CONTEXT_SUBSCRIPT) &&
        context.has_whole_origin)
    {
        litryn_authored_profile_mark *own = kind == LITRYN_AUTHORED_PROFILE_CONTEXT_SUPERSCRIPT
                                                ? &context.effective_superscript
                                                : &context.effective_subscript;
        *own = (litryn_authored_profile_mark){.value = LITRYN_AUTHORED_PROFILE_MARK_TRUE,
                                              .has_supplier = true,
                                              .supplier = owner,
                                              .origin = context.whole_origin};
    }
    const litryn_authored_handle delimiters = litryn_authored_handle_is_valid(body) ? body : owner;
    context.has_open_origin =
        origin_with_role(projection->result, delimiters, LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER,
                         &context.open_origin) == LITRYN_OK;
    context.has_close_origin =
        origin_with_role(projection->result, delimiters, LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER,
                         &context.close_origin) == LITRYN_OK;
    *out_context = projection->contexts.length;
    litryn_result status = append_measured(projection, &projection->contexts, &context);
    if (status == LITRYN_OK)
    {
        ++projection->measurement.contexts_created;
    }
    return status;
}

static litryn_result add_event(litryn_authored_profile_projection *projection,
                               litryn_authored_profile_event_kind kind, size_t context,
                               litryn_authored_handle owner, size_t fragment)
{
    const litryn_authored_profile_event event = {
        .kind = kind,
        .context = context,
        .owner = owner,
        .fragment = fragment,
    };
    litryn_result status = append_measured(projection, &projection->events, &event);
    if (status == LITRYN_OK)
    {
        ++projection->measurement.events_created;
    }
    return status;
}

static litryn_result push_task(litryn_authored_profile_projection *projection, litryn_vector *tasks,
                               profile_task task)
{
    if (task.depth > projection->measurement.maximum_depth)
    {
        projection->measurement.maximum_depth = task.depth;
    }
    return append_measured(projection, tasks, &task);
}

/* What a range beside it never enters: a construct standing apart
 * (litryn_authored_block_neighbour) or an empty paragraph's marker. Its text is not this
 * paragraph's to plan. */
static litryn_result opaque_neighbour(litryn_authored_profile_projection *projection,
                                      litryn_authored_handle child, bool *out)
{
    *out = false;
    litryn_authored_node_info info;
    litryn_result status = node_info(projection, child, &info);
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
        node_has_profile_issue(&info))
    {
        return status;
    }
    litryn_authored_construct_info construct;
    status = litryn_authored_result_construct(projection->result, child, &construct);
    ++projection->measurement.authored_records_inspected;
    const litryn_authored_core_form core = construct.core_form;
    *out = status == LITRYN_OK && construct.complete &&
           (litryn_authored_block_neighbour(core, LITRYN_AUTHORED_STANDS_APART) ||
            core == LITRYN_AUTHORED_CORE_BLANKLINE);
    return status;
}

/* A figure's picture beside a window in its caption: never text, so never projected. */
static litryn_result figure_picture(litryn_authored_profile_projection *projection,
                                    litryn_authored_handle child, bool *out)
{
    *out = false;
    litryn_authored_node_info info;
    litryn_result status = node_info(projection, child, &info);
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return status;
    }
    litryn_authored_construct_info construct;
    litryn_authored_origin whole;
    status = litryn_authored_result_construct(projection->result, child, &construct);
    ++projection->measurement.authored_records_inspected;
    if (status == LITRYN_OK && construct.core_form == LITRYN_AUTHORED_CORE_FIGURE_VISUAL)
    {
        status = origin_with_role(projection->result, child, LITRYN_AUTHORED_ORIGIN_WHOLE, &whole);
        ++projection->measurement.authored_records_inspected;
        *out = status == LITRYN_OK && !whole.source_entry &&
               (whole.start + whole.length <= projection->window_start ||
                whole.start >= projection->window_end);
    }
    return status;
}

static litryn_result anchored_block(litryn_authored_profile_projection *projection,
                                    const litryn_authored_profile_request *request,
                                    litryn_authored_handle node, bool *out);

/* An object anchored off its line beside a window, wholly outside it: it stands alone on its
 * lines, the text after it a paragraph of its own (LANGUAGE "Anchored objects"), so it is an
 * opaque neighbour of the text beside it, never projected, as structure a separator parts is.
 * One the publication realized as an object of its line (a free object or a margin note written
 * after text) is an atom of that line instead. */
static litryn_result object_apart(litryn_authored_profile_projection *projection,
                                  litryn_authored_handle child, bool *out)
{
    *out = false;
    litryn_authored_node_info info;
    litryn_result status = node_info(projection, child, &info);
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
        node_has_profile_issue(&info))
    {
        return status;
    }
    litryn_authored_construct_info construct;
    status = litryn_authored_result_construct(projection->result, child, &construct);
    ++projection->measurement.authored_records_inspected;
    if (status != LITRYN_OK || !construct.complete ||
        construct.core_form != LITRYN_AUTHORED_CORE_ANCHORED ||
        litryn_authored_realized_object(projection->request->realized, child))
    {
        return status;
    }
    litryn_authored_origin whole;
    status = origin_with_role(projection->result, child, LITRYN_AUTHORED_ORIGIN_WHOLE, &whole);
    ++projection->measurement.authored_records_inspected;
    if (status != LITRYN_OK || whole.source_entry ||
        (whole.start + whole.length > projection->window_start &&
         whole.start < projection->window_end))
    {
        return status;
    }
    return anchored_block(projection, projection->request, child, out);
}

/* Whether child `index` of `owner` is an empty paragraph's marker, a complete `\\blankline` with a
 * paragraph separator or the body's edge on each side: a paragraph of its own holding no text,
 * never projected as text of the paragraphs beside it. */
static litryn_result lone_marker(litryn_authored_profile_projection *projection,
                                 litryn_authored_handle owner, size_t index, size_t count,
                                 litryn_authored_handle child, bool *out)
{
    *out = false;
    litryn_authored_node_info info;
    litryn_result status = node_info(projection, child, &info);
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
        node_has_profile_issue(&info))
    {
        return status;
    }
    litryn_authored_construct_info construct;
    status = litryn_authored_result_construct(projection->result, child, &construct);
    ++projection->measurement.authored_records_inspected;
    if (status != LITRYN_OK || !construct.complete ||
        construct.core_form != LITRYN_AUTHORED_CORE_BLANKLINE)
    {
        return status;
    }
    /* In a body of paragraphs only: an inline scope's marker is that scope's text. */
    litryn_authored_node_info body;
    status = node_info(projection, owner, &body);
    if (status != LITRYN_OK || body.kind != LITRYN_AUTHORED_CONTENT)
    {
        return status;
    }
    bool lone = true;
    for (int side = 0; status == LITRYN_OK && lone && side < 2; ++side)
    {
        if (side ? index + 1 == count : index == 0)
        {
            continue;
        }
        litryn_authored_handle beside;
        litryn_authored_node_info held;
        status = litryn_authored_result_child(projection->result, owner,
                                              side ? index + 1 : index - 1, &beside);
        ++projection->measurement.authored_records_inspected;
        if (status == LITRYN_OK)
        {
            status = node_info(projection, beside, &held);
        }
        lone = status == LITRYN_OK && held.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR;
    }
    *out = status == LITRYN_OK && lone;
    return status;
}

/* Child `index` of `owner`: its place in the source, and whether it separates paragraphs. */
static litryn_result child_place(litryn_authored_profile_projection *projection,
                                 litryn_authored_handle owner, size_t index,
                                 litryn_authored_handle *child, litryn_authored_origin *whole,
                                 bool *separator)
{
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_child(projection->result, owner, index, child);
    ++projection->measurement.authored_records_inspected;
    if (status == LITRYN_OK)
    {
        status = node_info(projection, *child, &info);
    }
    if (status == LITRYN_OK)
    {
        status = origin_with_role(projection->result, *child, LITRYN_AUTHORED_ORIGIN_WHOLE, whole);
        ++projection->measurement.authored_records_inspected;
    }
    *separator = status == LITRYN_OK && info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR;
    return status;
}

/* The children of `owner` round a window, found from it so that a body of any length is read there
 * alone. */
typedef struct window_children
{
    /* Those of its own paragraph: from the last separator ending at or before the window to the
     * first starting at or after it, all of them without one. */
    size_t low, high;
    /* And the nearest paragraph on each side that is not all opaque neighbours: whether the
     * window's stands alone in its body is told by there being another. */
    size_t first, end;
} window_children;

static litryn_result nearest_beside(litryn_authored_profile_projection *projection,
                                    litryn_authored_handle owner, size_t count, bool after,
                                    size_t *edge)
{
    bool text = false;
    while (after ? *edge < count : *edge != 0)
    {
        litryn_authored_handle child;
        litryn_authored_origin whole;
        bool separator;
        litryn_result status =
            child_place(projection, owner, after ? *edge : *edge - 1, &child, &whole, &separator);
        bool opaque = false;
        if (status == LITRYN_OK && !separator)
        {
            status = opaque_neighbour(projection, child, &opaque);
        }
        if (status != LITRYN_OK || (separator && text))
        {
            return status;
        }
        text |= !separator && !opaque;
        *edge = after ? *edge + 1 : *edge - 1;
    }
    return LITRYN_OK;
}

static litryn_result window_children_of(litryn_authored_profile_projection *projection,
                                        litryn_authored_handle owner, size_t count,
                                        window_children *out)
{
    *out = (window_children){.high = count, .end = count};
    if (!projection->bounded)
    {
        return LITRYN_OK;
    }
    litryn_authored_handle child;
    litryn_authored_origin whole;
    bool separator;
    size_t at = 0; /* The children starting at or before the window's start. */
    for (size_t past = count; at < past;)
    {
        const size_t mid = at + (past - at) / 2;
        const litryn_result status =
            child_place(projection, owner, mid, &child, &whole, &separator);
        if (status != LITRYN_OK)
        {
            return status;
        }
        const bool before = whole.start <= projection->window_start;
        at = before ? mid + 1 : at;
        past = before ? past : mid;
    }
    for (size_t i = at; i && !out->low; --i)
    {
        const litryn_result status =
            child_place(projection, owner, i - 1, &child, &whole, &separator);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (separator && whole.length <= projection->window_start - whole.start)
        {
            out->low = i - 1;
            break;
        }
    }
    for (size_t i = at ? at - 1 : 0; i < count; ++i)
    {
        const litryn_result status = child_place(projection, owner, i, &child, &whole, &separator);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (separator && whole.start >= projection->window_end)
        {
            out->high = i + 1;
            break;
        }
    }
    out->first = out->low;
    out->end = out->high;
    const litryn_result status = nearest_beside(projection, owner, count, false, &out->first);
    return status == LITRYN_OK ? nearest_beside(projection, owner, count, true, &out->end) : status;
}

static litryn_result push_owned_children(litryn_authored_profile_projection *projection,
                                         litryn_vector *tasks, litryn_authored_handle owner,
                                         size_t context, size_t depth)
{
    litryn_authored_node_info info;
    litryn_result status = node_info(projection, owner, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (node_has_profile_issue(&info))
    {
        return refuse(projection, LITRYN_AUTHORED_PROFILE_REJECTED,
                      LITRYN_AUTHORED_PROFILE_REASON_SOURCE_ISSUE);
    }
    window_children held;
    status = window_children_of(projection, owner, info.child_count, &held);
    if (status != LITRYN_OK)
    {
        return status;
    }
    for (size_t i = held.end; i > held.first; --i)
    {
        litryn_authored_handle child;
        status = litryn_authored_result_child(projection->result, owner, i - 1, &child);
        ++projection->measurement.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        bool opaque = false;
        if (projection->windowed && (i - 1 < held.low || i - 1 >= held.high))
        {
            status = opaque_neighbour(projection, child, &opaque);
        }
        else if (projection->windowed)
        {
            status = figure_picture(projection, child, &opaque);
        }
        if (status == LITRYN_OK && !opaque && projection->windowed)
        {
            status = object_apart(projection, child, &opaque);
        }
        if (status == LITRYN_OK && !opaque)
        {
            status = lone_marker(projection, owner, i - 1, info.child_count, child, &opaque);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (opaque)
        {
            continue; /* Parted from the window by a separator: never projected. */
        }
        status = push_task(
            projection, tasks,
            (profile_task){
                .kind = PROFILE_TASK_NODE, .node = child, .context = context, .depth = depth});
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    return LITRYN_OK;
}

static litryn_result push_paragraph_children(litryn_authored_profile_projection *projection,
                                             litryn_vector *tasks, litryn_authored_handle paragraph,
                                             size_t context, size_t depth)
{
    litryn_authored_node_info info;
    litryn_result status = node_info(projection, paragraph, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (info.kind != LITRYN_AUTHORED_PARAGRAPH)
    {
        return refuse(projection, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
                      LITRYN_AUTHORED_PROFILE_REASON_BODY_SHAPE);
    }
    return push_owned_children(projection, tasks, paragraph, context, depth);
}

static litryn_result begin_wrapper(litryn_authored_profile_projection *projection,
                                   const litryn_authored_profile_request *request,
                                   litryn_vector *tasks, litryn_authored_handle node,
                                   size_t parent_context, size_t depth,
                                   litryn_authored_profile_context_kind kind)
{
    profile_shape shape = {0};
    litryn_authored_profile_mark strong = unspecified_mark();
    litryn_authored_profile_mark emphasis = unspecified_mark();
    litryn_authored_profile_mark strike = unspecified_mark();
    litryn_authored_handle body = litryn_authored_handle_null();
    litryn_authored_handle children;
    litryn_result status;
    if (kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE)
    {
        status = read_profile_shape(projection, request, node, &shape);
        if (status != LITRYN_OK || projection->disposition != LITRYN_AUTHORED_PROFILE_VALID)
        {
            return status;
        }
        strong = shape.strong;
        emphasis = shape.emphasis;
        body = shape.body;
        children = shape.body;
    }
    else
    {
        litryn_authored_node_info info;
        status = node_info(projection, node, &info);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (node_has_profile_issue(&info))
        {
            return refuse(projection, LITRYN_AUTHORED_PROFILE_REJECTED,
                          LITRYN_AUTHORED_PROFILE_REASON_SOURCE_ISSUE);
        }
        litryn_authored_origin whole;
        status = origin_with_role(projection->result, node, LITRYN_AUTHORED_ORIGIN_WHOLE, &whole);
        ++projection->measurement.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        litryn_authored_profile_mark *mark =
            kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STRONG     ? &strong
            : kind == LITRYN_AUTHORED_PROFILE_CONTEXT_EMPHASIS ? &emphasis
            : kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STRIKE   ? &strike
                                                               : NULL;
        if (mark)
        {
            mark->value = LITRYN_AUTHORED_PROFILE_MARK_TRUE;
            mark->has_supplier = true;
            mark->supplier = node;
            mark->origin = whole;
        }
        children = node;
        if (info.child_count == 1)
        {
            /* A literal group is a Content of its own. */
            litryn_authored_handle child;
            litryn_authored_node_info part;
            status = litryn_authored_result_child(projection->result, node, 0, &child);
            status = status == LITRYN_OK ? node_info(projection, child, &part) : status;
            if (status != LITRYN_OK)
            {
                return status;
            }
            children = part.kind == LITRYN_AUTHORED_CONTENT ? child : node;
        }
    }
    size_t context;
    status = add_context(projection, kind, node, body, parent_context, strong, emphasis, strike,
                         &context);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = add_event(projection, LITRYN_AUTHORED_PROFILE_CONTEXT_BEGIN, context, node,
                       LITRYN_AUTHORED_PROFILE_INDEX_NONE);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = push_task(
        projection, tasks,
        (profile_task){
            .kind = PROFILE_TASK_END_CONTEXT, .node = node, .context = context, .depth = depth});
    if (status != LITRYN_OK)
    {
        return status;
    }
    return push_owned_children(projection, tasks, children, context, depth + 1);
}

/* Whether an anchored visual stands on its own lines (`anchor: above`, `top`, `bottom`, `outside`,
 * `inside` or `free`), as lowering reads it; with no anchor, `inline` or another word it is set in
 * its line (LANGUAGE §5). */
static litryn_result anchored_block(litryn_authored_profile_projection *projection,
                                    const litryn_authored_profile_request *request,
                                    litryn_authored_handle node, bool *out)
{
    *out = false;
    litryn_authored_node_info info;
    litryn_result status = node_info(projection, node, &info);
    for (size_t i = 0; status == LITRYN_OK && i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        status = litryn_authored_result_entry(request->result, node, i, &entry);
        ++projection->measurement.authored_records_inspected;
        if (status != LITRYN_OK || entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT)
        {
            continue;
        }
        litryn_authored_node_info binding;
        status = node_info(projection, entry.target, &binding);
        if (status != LITRYN_OK || binding.kind != LITRYN_AUTHORED_BINDING ||
            binding.entry_count != 1)
        {
            continue;
        }
        bool named = false, qualified = false;
        litryn_authored_origin name;
        status =
            name_relation(projection, request, entry.target, "anchor", &named, &qualified, &name);
        if (status != LITRYN_OK || !named)
        {
            continue;
        }
        litryn_authored_entry value;
        status = litryn_authored_result_entry(request->result, entry.target, 0, &value);
        ++projection->measurement.authored_records_inspected;
        litryn_authored_origin spelled = {0};
        if (status == LITRYN_OK)
        {
            status = origin_with_role(request->result, value.target, LITRYN_AUTHORED_ORIGIN_WHOLE,
                                      &spelled);
            ++projection->measurement.authored_records_inspected;
        }
        char word[7];
        if (status == LITRYN_OK && spelled.length >= 3 && spelled.length <= sizeof(word))
        {
            status = litryn_authored_result_copy_origin(request->result, &spelled,
                                                        request->source_id, request->source, word);
            projection->measurement.source_bytes_inspected += spelled.length;
            *out = status == LITRYN_OK && ((spelled.length == 5 && !memcmp(word, "above", 5)) ||
                                           (spelled.length == 3 && !memcmp(word, "top", 3)) ||
                                           (spelled.length == 4 && !memcmp(word, "free", 4)) ||
                                           (spelled.length == 6 && (!memcmp(word, "bottom", 6) ||
                                                                    !memcmp(word, "inside", 6))) ||
                                           (spelled.length == 7 && !memcmp(word, "outside", 7)));
        }
        return status;
    }
    return status;
}

/* One construct of the paragraph's flow, whole: an atom, or for a format a piece. */
static litryn_result add_piece(litryn_authored_profile_projection *projection, profile_task task)
{
    litryn_authored_origin whole = {0};
    litryn_result status =
        origin_with_role(projection->result, task.node, LITRYN_AUTHORED_ORIGIN_WHOLE, &whole);
    ++projection->measurement.authored_records_inspected;
    if (status == LITRYN_OK)
    {
        status = add_event(projection,
                           projection->request->pieces ? LITRYN_AUTHORED_PROFILE_PIECE
                                                       : LITRYN_AUTHORED_PROFILE_ATOM,
                           task.context, task.node, LITRYN_AUTHORED_PROFILE_INDEX_NONE);
    }
    if (status == LITRYN_OK)
    {
        ((litryn_authored_profile_event *)projection->events.data)[projection->events.length - 1]
            .fragment_length = whole.length;
    }
    return status;
}

static litryn_result process_node(litryn_authored_profile_projection *projection,
                                  const litryn_authored_profile_request *request,
                                  litryn_vector *tasks, profile_task task)
{
    if (task.kind == PROFILE_TASK_END_CONTEXT)
    {
        return add_event(projection, LITRYN_AUTHORED_PROFILE_CONTEXT_END, task.context, task.node,
                         LITRYN_AUTHORED_PROFILE_INDEX_NONE);
    }
    litryn_authored_node_info info;
    litryn_result status = node_info(projection, task.node, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (node_has_profile_issue(&info))
    {
        if (request->pieces && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
            !(info.flags & LITRYN_AUTHORED_NODE_INCOMPLETE))
        {
            return add_piece(projection, task);
        }
        return refuse(projection, LITRYN_AUTHORED_PROFILE_REJECTED,
                      LITRYN_AUTHORED_PROFILE_REASON_SOURCE_ISSUE);
    }
    if (info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
    {
        return add_event(projection, LITRYN_AUTHORED_PROFILE_PARAGRAPH_SEPARATOR, task.context,
                         task.node, LITRYN_AUTHORED_PROFILE_INDEX_NONE);
    }
    if (info.kind == LITRYN_AUTHORED_PARAGRAPH && projection->windowed)
    {
        /* A paragraph of a container's body (a list item's, a cell's): the one holding the window
         * is its text, the others are opaque neighbours; a window across two is no one text. */
        litryn_authored_origin whole = {0};
        status =
            origin_with_role(projection->result, task.node, LITRYN_AUTHORED_ORIGIN_WHOLE, &whole);
        ++projection->measurement.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        const size_t end = whole.start + whole.length;
        if (!whole.source_entry && whole.start <= projection->window_start &&
            projection->window_end <= end)
        {
            return push_owned_children(projection, tasks, task.node, task.context, task.depth);
        }
        if (!whole.source_entry &&
            (end <= projection->window_start || whole.start >= projection->window_end))
        {
            return LITRYN_OK;
        }
        return refuse(projection, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
                      LITRYN_AUTHORED_PROFILE_REASON_BODY_SHAPE);
    }
    if (info.kind == LITRYN_AUTHORED_TEXT)
    {
        size_t count;
        status = litryn_authored_result_text_fragment_count(request->result, task.node, &count);
        ++projection->measurement.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        for (size_t i = 0; i < count; ++i)
        {
            litryn_authored_text_fragment fragment;
            status = litryn_authored_result_text_fragment(request->result, task.node, i, &fragment);
            ++projection->measurement.authored_records_inspected;
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (fragment.kind == LITRYN_AUTHORED_TEXT_INVALID)
            {
                return refuse(projection, LITRYN_AUTHORED_PROFILE_REJECTED,
                              LITRYN_AUTHORED_PROFILE_REASON_SOURCE_ISSUE);
            }
            /* Nothing is written into a literal group: prose in one is planned on the source
             * with the group opened (src/prose_group.h). A request for pieces changes what stands
             * round its text alone. */
            if (fragment.kind == LITRYN_AUTHORED_TEXT_VERBATIM && !request->pieces)
            {
                return refuse(projection, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
                              LITRYN_AUTHORED_PROFILE_REASON_UNSUPPORTED_CONTENT);
            }
            status = add_event(projection, LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT, task.context,
                               task.node, i);
            if (status != LITRYN_OK)
            {
                return status;
            }
            ((litryn_authored_profile_event *)
                 projection->events.data)[projection->events.length - 1]
                .fragment_length = fragment.origin.length;
            ++projection->measurement.fragments_projected;
        }
        return LITRYN_OK;
    }
    if (info.kind == LITRYN_AUTHORED_STRONG)
    {
        return begin_wrapper(projection, request, tasks, task.node, task.context, task.depth,
                             LITRYN_AUTHORED_PROFILE_CONTEXT_STRONG);
    }
    if (info.kind == LITRYN_AUTHORED_EMPHASIS)
    {
        return begin_wrapper(projection, request, tasks, task.node, task.context, task.depth,
                             LITRYN_AUTHORED_PROFILE_CONTEXT_EMPHASIS);
    }
    if (info.kind == LITRYN_AUTHORED_STRIKE)
    {
        return begin_wrapper(projection, request, tasks, task.node, task.context, task.depth,
                             LITRYN_AUTHORED_PROFILE_CONTEXT_STRIKE);
    }
    if (info.kind == LITRYN_AUTHORED_UNDERLINE)
    {
        return begin_wrapper(projection, request, tasks, task.node, task.context, task.depth,
                             LITRYN_AUTHORED_PROFILE_CONTEXT_UNDERLINE);
    }
    if (info.kind == LITRYN_AUTHORED_SUPERSCRIPT || info.kind == LITRYN_AUTHORED_SUBSCRIPT)
    {
        return begin_wrapper(projection, request, tasks, task.node, task.context, task.depth,
                             info.kind == LITRYN_AUTHORED_SUPERSCRIPT
                                 ? LITRYN_AUTHORED_PROFILE_CONTEXT_SUPERSCRIPT
                                 : LITRYN_AUTHORED_PROFILE_CONTEXT_SUBSCRIPT);
    }
    if (info.kind == LITRYN_AUTHORED_MATH && projection->windowed && !info.flags &&
        !info.issue_count)
    {
        /* Inline maths (LANGUAGE §12): one atom of its paragraph's flow, edited in Source. */
        return add_piece(projection, task);
    }
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info construct;
        status = litryn_authored_result_construct(request->result, task.node, &construct);
        ++projection->measurement.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        /* A captionless figure in a page margin written in its line, which the publication
         * realized as one object of that line: an atom, as a group there is. */
        const bool realized_figure = projection->windowed && construct.complete &&
                                     construct.core_form == LITRYN_AUTHORED_CORE_FIGURE &&
                                     litryn_authored_realized_object(request->realized, task.node);
        if (litryn_authored_core_scope(construct.core_form) && !realized_figure)
        {
            return begin_wrapper(projection, request, tasks, task.node, task.context, task.depth,
                                 LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE);
        }
        bool above = !realized_figure;
        if (projection->windowed && construct.complete &&
            construct.core_form == LITRYN_AUTHORED_CORE_ANCHORED)
        {
            status = anchored_block(projection, request, task.node, &above);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        /* A use the publication realized as one object of its line (an artwork's, written in
         * text, or a margin note written after text in its paragraph): an atom, as an inline
         * group is. */
        if (projection->windowed &&
            (construct.core_form == LITRYN_AUTHORED_CORE_NONE ||
             (construct.complete && construct.core_form == LITRYN_AUTHORED_CORE_ANCHORED)) &&
            litryn_authored_realized_object(request->realized, task.node))
        {
            above = false;
        }
        /* A note's mark, a \ref, a \page-number or a \page-count beside the window: its
         * generated label or number is one atom of the paragraph's flow, its bytes untouched (a
         * note's body is planned on its own); a \verb's literal text likewise, typed into in
         * place. */
        if (projection->windowed && construct.complete &&
            (litryn_authored_core_note(construct.core_form) ||
             construct.core_form == LITRYN_AUTHORED_CORE_CODE ||
             construct.core_form == LITRYN_AUTHORED_CORE_REF ||
             construct.core_form == LITRYN_AUTHORED_CORE_PAGE_NUMBER ||
             construct.core_form == LITRYN_AUTHORED_CORE_PAGE_COUNT ||
             construct.core_form == LITRYN_AUTHORED_CORE_TODAY))
        {
            litryn_authored_origin whole = {0};
            status = origin_with_role(projection->result, task.node, LITRYN_AUTHORED_ORIGIN_WHOLE,
                                      &whole);
            ++projection->measurement.authored_records_inspected;
            if (status != LITRYN_OK)
            {
                return status;
            }
            above =
                whole.source_entry || (!request->pieces && whole.start < projection->window_end &&
                                       projection->window_start < whole.start + whole.length);
        }
        /* A document command's use: the text it returns stands in this line. */
        above = above && !(request->pieces && projection->windowed && construct.complete &&
                           construct.core_form == LITRYN_AUTHORED_CORE_NONE);
        if (!above)
        {
            /* An inline object: one atom of its paragraph's flow (LANGUAGE §5). */
            return add_piece(projection, task);
        }
    }
    return refuse(projection, LITRYN_AUTHORED_PROFILE_UNSUPPORTED,
                  LITRYN_AUTHORED_PROFILE_REASON_UNSUPPORTED_CONTENT);
}

/* The spaces, tabs and line endings a literal group's text begins and ends with: they show as
 * prose's do. */
static litryn_result verbatim_blanks(litryn_authored_profile_projection *projection,
                                     const litryn_authored_profile_request *request,
                                     const litryn_authored_origin *text, size_t *prefix,
                                     size_t *suffix)
{
    litryn_result status = LITRYN_OK;
    size_t *const run[2] = {prefix, suffix};
    for (size_t side = 0; side < 2; ++side)
    {
        size_t length = 0;
        while (status == LITRYN_OK && length < text->length)
        {
            unsigned char byte = 0;
            status = litryn_source_copy(
                request->source, request->expected_revision,
                side ? text->start + text->length - 1 - length : text->start + length, 1, &byte);
            ++projection->measurement.source_bytes_inspected;
            if (byte != ' ' && byte != '\t' && byte != '\n' && byte != '\r')
            {
                break;
            }
            ++length;
        }
        *run[side] = length;
    }
    return status;
}

/* Walk the Paragraph's complete event sequence, across transparent formatting
 * contexts. A wrapper's first/last Text is not independently an edge. */
static litryn_result suppress_paragraph_edges(litryn_authored_profile_projection *projection,
                                              const litryn_authored_profile_request *request,
                                              size_t begin, size_t end)
{
    litryn_authored_profile_event *events = projection->events.data;
    bool previous_horizontal = false, leading = true, hard_break_seen = false;
    size_t trailing_start = begin;
    size_t supplier = SIZE_MAX;
    size_t ordinary_end = 0;
    size_t ordinary_start = 0;
    bool supplier_break = false, supplier_whole = false;
    size_t last_break = SIZE_MAX;
    for (size_t i = begin; i < end; ++i)
    {
        litryn_authored_profile_event *event = &events[i];
        if (event->kind == LITRYN_AUTHORED_PROFILE_ATOM ||
            event->kind == LITRYN_AUTHORED_PROFILE_PIECE)
        {
            /* An inline object is content: no space beside it is a paragraph edge's. */
            leading = previous_horizontal = false;
            for (size_t j = trailing_start; j < i; ++j)
            {
                events[j].suppressed_suffix = 0;
            }
            trailing_start = i + 1;
        }
        if (event->kind != LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
        {
            supplier = SIZE_MAX;
            continue;
        }
        litryn_authored_text_fragment fragment;
        litryn_result status = litryn_authored_result_text_fragment(request->result, event->owner,
                                                                    event->fragment, &fragment);
        ++projection->measurement.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK)
        {
            if (!leading && supplier != SIZE_MAX && !supplier_break &&
                ordinary_end == fragment.origin.start &&
                litryn_authored_handle_equal(events[supplier].owner, event->owner))
            {
                event->line_prefix = fragment.origin.start - ordinary_start;
                event->line_prefix_fragments =
                    events[supplier].ordinary_fragments + (supplier_whole ? 1u : 0u);
                /* Coverage transfers to the break. A clipped literal supplier
                 * must not also claim the hidden sequence at its visible end. */
                events[supplier].ordinary_extension = 0;
                events[supplier].ordinary_fragments = 0;
            }
            /* The pending suffix stays suppressed at this forced line edge.
             * Whitespace between repeated breaks belongs to the earlier break. */
            trailing_start = i + 1;
            leading = previous_horizontal = hard_break_seen = true;
            supplier = last_break = i;
            supplier_break = true;
            ordinary_end = fragment.origin.start + fragment.origin.length;
            continue;
        }
        size_t prefix = 0;
        size_t suffix = 0;
        if (fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE ||
            fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE)
        {
            prefix = suffix = fragment.origin.length;
        }
        else if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
        {
            /* Canonical literals contain only isolated raw spaces. Multi-byte
             * runs/tabs are horizontal atoms, independent of storage pieces. */
            unsigned char first;
            unsigned char last;
            status = litryn_source_copy(request->source, request->expected_revision,
                                        fragment.origin.start, 1, &first);
            if (status == LITRYN_OK)
            {
                status = litryn_source_copy(request->source, request->expected_revision,
                                            fragment.origin.start + fragment.origin.length - 1, 1,
                                            &last);
            }
            projection->measurement.source_bytes_inspected += 2;
            if (status != LITRYN_OK)
            {
                return status;
            }
            prefix = first == ' ' ? 1u : 0u;
            suffix = last == ' ' ? 1u : 0u;
        }
        else if (fragment.kind == LITRYN_AUTHORED_TEXT_VERBATIM)
        {
            status = verbatim_blanks(projection, request, &fragment.origin, &prefix, &suffix);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        if (prefix != 0 && supplier != SIZE_MAX &&
            litryn_authored_handle_equal(events[supplier].owner, event->owner) &&
            ordinary_end == fragment.origin.start)
        {
            if (!add_size(events[supplier].ordinary_extension, prefix,
                          &events[supplier].ordinary_extension) ||
                !add_size(events[supplier].ordinary_fragments,
                          prefix == fragment.origin.length ? 1u : 0u,
                          &events[supplier].ordinary_fragments) ||
                !add_size(ordinary_end, prefix, &ordinary_end))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
        }
        event->suppressed_prefix = leading || previous_horizontal ? prefix : 0;
        if (prefix != fragment.origin.length)
        {
            leading = false;
            /* New content makes the preceding candidate suffix interior.
             * These disjoint intervals visit each earlier event at most once. */
            for (size_t j = trailing_start; j < i; ++j)
            {
                events[j].suppressed_suffix = 0;
            }
            trailing_start = i;
        }
        event->suppressed_suffix = suffix > fragment.origin.length - event->suppressed_prefix
                                       ? fragment.origin.length - event->suppressed_prefix
                                       : suffix;
        if (suffix == 0)
        {
            supplier = SIZE_MAX;
        }
        else if (prefix != fragment.origin.length || !previous_horizontal)
        {
            supplier = i;
            supplier_break = false;
            supplier_whole = suffix == fragment.origin.length;
            ordinary_start = fragment.origin.start + fragment.origin.length - suffix;
            ordinary_end = fragment.origin.start + fragment.origin.length;
        }
        previous_horizontal = suffix != 0;
    }
    if (hard_break_seen)
    {
        /* A suppressed line-end supplier cannot keep a second endpoint through
         * its hidden suffix, including when a formatting boundary prevented
         * transferring that source coverage into the next break's Text. */
        for (size_t i = begin; i < end; ++i)
        {
            if (events[i].suppressed_suffix != 0)
            {
                events[i].ordinary_extension = 0;
                events[i].ordinary_fragments = 0;
            }
        }
    }
    if (leading && last_break != SIZE_MAX)
    {
        /* True Paragraph-edge formatting remains outside the final break. */
        events[last_break].ordinary_extension = 0;
        events[last_break].ordinary_fragments = 0;
    }
    return LITRYN_OK;
}

static size_t projection_live_bytes(const litryn_authored_profile_projection *projection)
{
    size_t bytes = sizeof(*projection);
    const litryn_vector *vectors[] = {&projection->contexts, &projection->events,
                                      &projection->blocks};
    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); ++i)
    {
        size_t allocation = vectors[i]->capacity * vectors[i]->element_size;
        if (!add_size(bytes, allocation, &bytes))
        {
            return SIZE_MAX;
        }
    }
    return bytes;
}

litryn_result
litryn_authored_profile_project_content(litryn_allocator allocator, litryn_authored_handle content,
                                        const litryn_authored_profile_request *request,
                                        litryn_authored_profile_projection **out_projection)
{
    if (!litryn_allocator_is_valid(allocator) || out_projection == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = validate_state(request);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_profile_projection *projection = NULL;
    status = litryn_allocate(allocator, sizeof(*projection),
                             alignof(litryn_authored_profile_projection), (void **)&projection);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *projection = (litryn_authored_profile_projection){0};
    projection->allocator = allocator;
    projection->result = request->result;
    projection->disposition = LITRYN_AUTHORED_PROFILE_VALID;
    projection->reason = LITRYN_AUTHORED_PROFILE_REASON_NONE;
    const bool window = request->window_start <= request->window_end;
    projection->windowed = request->windowed && window;
    projection->bounded = projection->windowed || (request->bounded && window);
    projection->request = request;
    projection->realized = request->realized;
    projection->window_start = request->window_start;
    projection->window_end = request->window_end;
    projection->measurement.allocation_calls = 1;
    projection->measurement.allocated_bytes = sizeof(*projection);
    if (litryn_vector_init(&projection->blocks, allocator, sizeof(litryn_authored_profile_block),
                           alignof(litryn_authored_profile_block)) != LITRYN_OK ||
        litryn_vector_init(&projection->contexts, allocator,
                           sizeof(litryn_authored_profile_context),
                           alignof(litryn_authored_profile_context)) != LITRYN_OK ||
        litryn_vector_init(&projection->events, allocator, sizeof(litryn_authored_profile_event),
                           alignof(litryn_authored_profile_event)) != LITRYN_OK)
    {
        litryn_authored_profile_projection_destroy(projection);
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_node_info root_info;
    status = node_info(projection, request->root, &root_info);
    if (status != LITRYN_OK)
    {
        litryn_authored_profile_projection_destroy(projection);
        return status;
    }
    litryn_authored_profile_root_kind root_kind;
    profile_shape root_shape = {0};
    if (root_info.kind == LITRYN_AUTHORED_PARAGRAPH)
    {
        root_kind = LITRYN_AUTHORED_PROFILE_ROOT_PARAGRAPH;
    }
    else if (root_info.kind == LITRYN_AUTHORED_CONTENT &&
             litryn_authored_handle_equal(content, request->root))
    {
        root_kind = LITRYN_AUTHORED_PROFILE_ROOT_CONTENT;
    }
    else if (root_info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info construct;
        status = litryn_authored_result_construct(request->result, request->root, &construct);
        ++projection->measurement.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            litryn_authored_profile_projection_destroy(projection);
            return status;
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_STYLE)
        {
            root_kind = LITRYN_AUTHORED_PROFILE_ROOT_STYLE;
        }
        else if (construct.core_form == LITRYN_AUTHORED_CORE_BLANKLINE)
        {
            root_kind = LITRYN_AUTHORED_PROFILE_ROOT_BLANKLINE;
        }

        else
        {
            litryn_authored_origin name_origin = {0};
            bool exact_style = false, qualified_style = false;
            status = name_relation(projection, request, request->root, "format", &exact_style,
                                   &qualified_style, &name_origin);

            if (status != LITRYN_OK)
            {
                litryn_authored_profile_projection_destroy(projection);
                return status;
            }
            (void)exact_style;
            status = refuse(projection, LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE,
                            qualified_style ? LITRYN_AUTHORED_PROFILE_REASON_QUALIFIED_NAME
                                            : LITRYN_AUTHORED_PROFILE_REASON_ROOT_KIND);
            if (status != LITRYN_OK)
            {
                litryn_authored_profile_projection_destroy(projection);
                return status;
            }
            projection->measurement.live_bytes = projection_live_bytes(projection);
            *out_projection = projection;
            return LITRYN_OK;
        }
    }
    else
    {
        status = refuse(projection, LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE,
                        LITRYN_AUTHORED_PROFILE_REASON_ROOT_KIND);
        if (status != LITRYN_OK)
        {
            litryn_authored_profile_projection_destroy(projection);
            return status;
        }
        projection->measurement.live_bytes = projection_live_bytes(projection);
        *out_projection = projection;
        return LITRYN_OK;
    }
    status = verify_root_placement(projection, request, root_kind, content);
    if (status != LITRYN_OK)
    {
        litryn_authored_profile_projection_destroy(projection);
        return status;
    }
    if (projection->disposition != LITRYN_AUTHORED_PROFILE_VALID)
    {
        projection->measurement.live_bytes = projection_live_bytes(projection);
        *out_projection = projection;
        return LITRYN_OK;
    }
    if (root_kind == LITRYN_AUTHORED_PROFILE_ROOT_BLANKLINE)
    {
        bool exact = false, qualified = false;
        litryn_authored_origin name;
        status = name_relation(projection, request, request->root, "blankline", &exact, &qualified,
                               &name);
        if (status != LITRYN_OK)
        {
            litryn_authored_profile_projection_destroy(projection);
            return status;
        }
        if (!exact || node_has_profile_issue(&root_info) || root_info.child_count != 0 ||
            root_info.entry_count != 0)
        {
            status = refuse(projection, LITRYN_AUTHORED_PROFILE_REJECTED,
                            LITRYN_AUTHORED_PROFILE_REASON_SOURCE_ISSUE);
        }
        else
        {
            size_t context;
            status =
                add_context(projection, LITRYN_AUTHORED_PROFILE_CONTEXT_PARAGRAPH, request->root,
                            litryn_authored_handle_null(), LITRYN_AUTHORED_PROFILE_INDEX_NONE,
                            unspecified_mark(), unspecified_mark(), unspecified_mark(), &context);
            if (status == LITRYN_OK)
            {
                const litryn_authored_profile_context *root =
                    &((const litryn_authored_profile_context *)projection->contexts.data)[context];
                litryn_authored_profile_block block =
                    (litryn_authored_profile_block){.kind = root_kind,
                                                    .owner = request->root,
                                                    .paragraph = litryn_authored_handle_null(),
                                                    .content = litryn_authored_handle_null(),
                                                    .root_context = context,
                                                    .has_empty_insertion = true,
                                                    .empty_insertion = root->whole_origin};
                /* A real command-start anchor, never an invented body interior. */
                block.empty_insertion.length = 0;
                block.empty_insertion.role = LITRYN_AUTHORED_ORIGIN_INSERTION_POINT;
                status = append_measured(projection, &projection->blocks, &block);
            }
        }
        if (status != LITRYN_OK)
        {
            litryn_authored_profile_projection_destroy(projection);
            return status;
        }
        projection->measurement.live_bytes = projection_live_bytes(projection);
        *out_projection = projection;
        return LITRYN_OK;
    }
    if (root_kind != LITRYN_AUTHORED_PROFILE_ROOT_PARAGRAPH &&
        root_kind != LITRYN_AUTHORED_PROFILE_ROOT_CONTENT)
    {
        status = read_profile_shape(projection, request, request->root, &root_shape);
        if (status != LITRYN_OK)
        {
            litryn_authored_profile_projection_destroy(projection);
            return status;
        }
        if (projection->disposition != LITRYN_AUTHORED_PROFILE_VALID)
        {
            projection->measurement.live_bytes = projection_live_bytes(projection);
            *out_projection = projection;
            return LITRYN_OK;
        }
    }
    litryn_vector tasks = {0};
    status = litryn_vector_init(&tasks, allocator, sizeof(profile_task), alignof(profile_task));
    if (status != LITRYN_OK)
    {
        litryn_authored_profile_projection_destroy(projection);
        return status;
    }
    size_t root_context;
    if (root_kind == LITRYN_AUTHORED_PROFILE_ROOT_PARAGRAPH ||
        root_kind == LITRYN_AUTHORED_PROFILE_ROOT_CONTENT)
    {
        status =
            add_context(projection, LITRYN_AUTHORED_PROFILE_CONTEXT_PARAGRAPH, request->root,
                        litryn_authored_handle_null(), LITRYN_AUTHORED_PROFILE_INDEX_NONE,
                        unspecified_mark(), unspecified_mark(), unspecified_mark(), &root_context);
        if (status == LITRYN_OK)
        {
            status =
                root_kind == LITRYN_AUTHORED_PROFILE_ROOT_CONTENT
                    ? push_owned_children(projection, &tasks, request->root, root_context, 1)
                    : push_paragraph_children(projection, &tasks, request->root, root_context, 1);
        }
    }
    else
    {
        status = add_context(projection, LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE, request->root,
                             root_shape.body, LITRYN_AUTHORED_PROFILE_INDEX_NONE, root_shape.strong,
                             root_shape.emphasis, unspecified_mark(), &root_context);
        if (status == LITRYN_OK)
        {
            status = add_event(projection, LITRYN_AUTHORED_PROFILE_CONTEXT_BEGIN, root_context,
                               request->root, LITRYN_AUTHORED_PROFILE_INDEX_NONE);
        }
        if (status == LITRYN_OK)
        {
            status = push_task(projection, &tasks,
                               (profile_task){.kind = PROFILE_TASK_END_CONTEXT,
                                              .node = request->root,
                                              .context = root_context,
                                              .depth = 0});
        }
        if (status == LITRYN_OK)
        {
            status = push_owned_children(projection, &tasks, root_shape.body, root_context, 1);
        }
    }
    while (status == LITRYN_OK && projection->disposition == LITRYN_AUTHORED_PROFILE_VALID &&
           tasks.length != 0)
    {
        const profile_task task = ((const profile_task *)tasks.data)[tasks.length - 1];
        --tasks.length;
        status = process_node(projection, request, &tasks, task);
    }
    litryn_vector_destroy(&tasks);
    if (status == LITRYN_OK && projection->disposition == LITRYN_AUTHORED_PROFILE_VALID)
    {
        size_t begin = 0;
        for (size_t i = 0; status == LITRYN_OK && i <= projection->events.length; ++i)
        {
            if (i == projection->events.length ||
                ((const litryn_authored_profile_event *)projection->events.data)[i].kind ==
                    LITRYN_AUTHORED_PROFILE_PARAGRAPH_SEPARATOR)
            {
                status = suppress_paragraph_edges(projection, request, begin, i);
                begin = i + 1;
            }
        }
    }
    if (status != LITRYN_OK)
    {
        litryn_authored_profile_projection_destroy(projection);
        return status;
    }
    if (projection->disposition == LITRYN_AUTHORED_PROFILE_VALID)
    {
        litryn_authored_profile_block block = {
            .kind = root_kind,
            .owner = request->root,
            .paragraph = root_kind == LITRYN_AUTHORED_PROFILE_ROOT_CONTENT
                             ? litryn_authored_handle_null()
                             : request->root,
            .content = root_kind == LITRYN_AUTHORED_PROFILE_ROOT_CONTENT
                           ? request->root
                           : litryn_authored_handle_null(),
            .root_context = root_context};
        bool visible = false;
        for (size_t i = 0; i <= projection->events.length; ++i)
        {
            const litryn_authored_profile_event *event =
                i == projection->events.length
                    ? NULL
                    : &((const litryn_authored_profile_event *)projection->events.data)[i];
            if (event == NULL || event->kind == LITRYN_AUTHORED_PROFILE_PARAGRAPH_SEPARATOR)
            {
                block.event_count = i - block.first_event;
                if (visible)
                {
                    status = append_measured(projection, &projection->blocks, &block);
                    if (status != LITRYN_OK)
                    {
                        litryn_authored_profile_projection_destroy(projection);
                        return status;
                    }
                }
                block.first_event = i + 1;
                visible = false;
            }
            else if (event->kind == LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
            {
                visible |=
                    event->suppressed_prefix + event->suppressed_suffix < event->fragment_length;
            }
            else if (event->kind == LITRYN_AUTHORED_PROFILE_ATOM ||
                     event->kind == LITRYN_AUTHORED_PROFILE_PIECE)
            {
                visible = true;
            }
        }
    }
    projection->measurement.live_bytes = projection_live_bytes(projection);
    if (projection->measurement.live_bytes == SIZE_MAX)
    {
        litryn_authored_profile_projection_destroy(projection);
        return LITRYN_ERROR_OVERFLOW;
    }
    *out_projection = projection;
    return LITRYN_OK;
}

void litryn_authored_profile_projection_destroy(litryn_authored_profile_projection *projection)
{
    if (projection == NULL)
    {
        return;
    }
    const litryn_allocator allocator = projection->allocator;
    litryn_vector_destroy(&projection->blocks);
    litryn_vector_destroy(&projection->contexts);
    litryn_vector_destroy(&projection->events);
    litryn_deallocate(allocator, projection, sizeof(*projection),
                      alignof(litryn_authored_profile_projection));
}

litryn_authored_profile_disposition
litryn_authored_profile_projection_disposition(const litryn_authored_profile_projection *projection)
{
    return projection == NULL ? LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE : projection->disposition;
}

litryn_authored_profile_reason
litryn_authored_profile_projection_reason(const litryn_authored_profile_projection *projection)
{
    return projection == NULL ? LITRYN_AUTHORED_PROFILE_REASON_ROOT_KIND : projection->reason;
}

size_t
litryn_authored_profile_projection_block_count(const litryn_authored_profile_projection *projection)
{
    return projection == NULL ? 0 : projection->blocks.length;
}

size_t litryn_authored_profile_projection_context_count(
    const litryn_authored_profile_projection *projection)
{
    return projection == NULL ? 0 : projection->contexts.length;
}

size_t
litryn_authored_profile_projection_event_count(const litryn_authored_profile_projection *projection)
{
    return projection == NULL ? 0 : projection->events.length;
}

litryn_result
litryn_authored_profile_projection_block(const litryn_authored_profile_projection *projection,
                                         size_t index, litryn_authored_profile_block *out_block)
{
    if (projection == NULL || out_block == NULL || index >= projection->blocks.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_block = ((const litryn_authored_profile_block *)projection->blocks.data)[index];
    return LITRYN_OK;
}

litryn_result
litryn_authored_profile_projection_context(const litryn_authored_profile_projection *projection,
                                           size_t index,
                                           litryn_authored_profile_context *out_context)
{
    if (projection == NULL || out_context == NULL || index >= projection->contexts.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_context = ((const litryn_authored_profile_context *)projection->contexts.data)[index];
    return LITRYN_OK;
}

litryn_result
litryn_authored_profile_projection_event(const litryn_authored_profile_projection *projection,
                                         size_t index, litryn_authored_profile_event *out_event)
{
    if (projection == NULL || out_event == NULL || index >= projection->events.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_event = ((const litryn_authored_profile_event *)projection->events.data)[index];
    return LITRYN_OK;
}

litryn_result
litryn_authored_profile_projection_fragment(const litryn_authored_profile_projection *projection,
                                            size_t event,
                                            litryn_authored_text_fragment *out_fragment)
{
    if (projection == NULL || out_fragment == NULL || event >= projection->events.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_profile_event *record =
        &((const litryn_authored_profile_event *)projection->events.data)[event];
    if (record->kind != LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_authored_result_text_fragment(projection->result, record->owner, record->fragment,
                                                out_fragment);
}

litryn_authored_profile_measurement
litryn_authored_profile_projection_measurement(const litryn_authored_profile_projection *projection)
{
    return projection == NULL ? (litryn_authored_profile_measurement){0} : projection->measurement;
}

/* The literal Text of a \\verb, its one Text; none when it holds no text. */
static litryn_result code_text(const litryn_authored_result *result, litryn_authored_handle node,
                               litryn_authored_profile_piece *piece)
{
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, node, &info);
    for (size_t i = 0; status == LITRYN_OK && i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        litryn_authored_node_info body;
        litryn_authored_handle paragraph, text;
        litryn_authored_text_fragment fragment;
        status = litryn_authored_result_entry(result, node, i, &entry);
        if (status != LITRYN_OK || entry.kind != LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            continue;
        }
        text = entry.target;
        status = litryn_authored_result_node(result, text, &body);
        while (status == LITRYN_OK && body.kind != LITRYN_AUTHORED_TEXT && body.child_count == 1)
        {
            paragraph = text;
            status = litryn_authored_result_child(result, paragraph, 0, &text);
            status =
                status == LITRYN_OK ? litryn_authored_result_node(result, text, &body) : status;
        }
        if (status == LITRYN_OK && body.kind == LITRYN_AUTHORED_TEXT &&
            litryn_authored_result_text_fragment(result, text, 0, &fragment) == LITRYN_OK &&
            fragment.kind == LITRYN_AUTHORED_TEXT_VERBATIM && !fragment.origin.source_entry)
        {
            piece->text_start = fragment.origin.start;
            piece->text_end = fragment.origin.start + fragment.origin.length;
        }
        return status;
    }
    return status;
}

litryn_result
litryn_authored_profile_projection_piece(const litryn_authored_profile_projection *projection,
                                         size_t event, litryn_authored_profile_piece *out)
{
    if (!projection || !out || event >= projection->events.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_profile_event *e =
        &((const litryn_authored_profile_event *)projection->events.data)[event];
    litryn_authored_node_info info;
    litryn_authored_origin whole;
    if (e->kind != LITRYN_AUTHORED_PROFILE_PIECE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_authored_result_node(projection->result, e->owner, &info);
    status = status == LITRYN_OK ? origin_with_role(projection->result, e->owner,
                                                    LITRYN_AUTHORED_ORIGIN_WHOLE, &whole)
                                 : status;
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_profile_piece piece = {.start = whole.start,
                                           .end = whole.start + whole.length,
                                           .kind = LITRYN_AUTHORED_PROFILE_PIECE_TEXT};
    if (node_has_profile_issue(&info) ||
        litryn_authored_realized_problem(projection->realized, e->owner))
    {
        piece.kind = LITRYN_AUTHORED_PROFILE_PIECE_PROBLEM;
    }
    else if (info.kind == LITRYN_AUTHORED_MATH)
    {
        piece.kind = LITRYN_AUTHORED_PROFILE_PIECE_MATHS;
    }
    else
    {
        litryn_authored_construct_info construct;
        status = litryn_authored_result_construct(projection->result, e->owner, &construct);
        const bool named = status == LITRYN_OK && construct.core_form == LITRYN_AUTHORED_CORE_NONE;
        /* A \ref, a field or a note's mark is one cell of its line too, and yet text. */
        if (status == LITRYN_OK &&
            (construct.core_form == LITRYN_AUTHORED_CORE_ANCHORED ||
             construct.core_form == LITRYN_AUTHORED_CORE_FIGURE ||
             (named && litryn_authored_realized_object(projection->realized, e->owner))))
        {
            piece.kind = LITRYN_AUTHORED_PROFILE_PIECE_OBJECT;
        }
        else if (named)
        {
            piece.elsewhere = true;
        }
        else if (status == LITRYN_OK && construct.core_form == LITRYN_AUTHORED_CORE_CODE)
        {
            status = code_text(projection->result, e->owner, &piece);
        }
    }
    if (status == LITRYN_OK)
    {
        *out = piece;
    }
    return status;
}
