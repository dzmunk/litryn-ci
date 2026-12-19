#include "authored_update.h"
#include "authored_internal.h"
#include "syntax_internal.h"
#include <stdalign.h>
#include <string.h>

struct litryn_authored_sidecar
{
    litryn_allocator allocator;
    const litryn_authored_result *result_identity;
    const litryn_syntax_tree *syntax_identity; /* Comparison token; never dereferenced. */
    litryn_authored_source_entry source;
    litryn_u64 publication;
    litryn_u32 contract;

    bool reusable;
    /* The splices of the update that made the result (litryn_authored_update_measurement). */
    litryn_authored_body_span *body_spans;
    size_t body_span_count;
};

void litryn_authored_sidecar_destroy(litryn_authored_sidecar *sidecar)
{
    if (sidecar != NULL)
    {
        litryn_deallocate(sidecar->allocator, sidecar->body_spans,
                          sidecar->body_span_count * sizeof(*sidecar->body_spans),
                          alignof(litryn_authored_body_span));
        litryn_deallocate(sidecar->allocator, sidecar, sizeof(*sidecar),
                          alignof(litryn_authored_sidecar));
    }
}

bool litryn_authored_sidecar_reusable(const litryn_authored_sidecar *sidecar)
{
    return sidecar != NULL && sidecar->reusable;
}

static litryn_result validate_current(const litryn_source *source, const litryn_syntax_tree *syntax,
                                      litryn_source_id id)
{
    if (source == NULL || syntax == NULL || !litryn_source_id_is_valid(id))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(source) != syntax->source_revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (litryn_source_length(source) != syntax->source_length || syntax->root != 0 ||
        syntax->records.count == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

static litryn_result finish_pair(litryn_allocator allocator, const litryn_syntax_tree *syntax,
                                 litryn_authored_result *result,
                                 litryn_authored_result **out_result,
                                 litryn_authored_sidecar **out_sidecar,
                                 litryn_authored_update_measurement *m)
{
    litryn_authored_sidecar *sidecar = NULL;
    litryn_result status = litryn_allocate(allocator, sizeof(*sidecar),
                                           alignof(litryn_authored_sidecar), (void **)&sidecar);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *sidecar = (litryn_authored_sidecar){0};
    sidecar->allocator = allocator;
    sidecar->result_identity = result;
    sidecar->syntax_identity = syntax;
    sidecar->source = (litryn_authored_source_entry){0};
    status = litryn_authored_result_source(result, 0, &sidecar->source);
    if (status != LITRYN_OK)
    {
        litryn_authored_sidecar_destroy(sidecar);
        return status;
    }
    sidecar->publication = syntax->publication;
    sidecar->contract = LITRYN_AUTHORED_CONTRACT_VERSION;
    sidecar->reusable = result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF;
    ++m->sidecar_entries;
    *out_result = result;
    *out_sidecar = sidecar;
    return LITRYN_OK;
}

static litryn_result rebuild(litryn_allocator allocator, const litryn_source *source,
                             const litryn_syntax_tree *syntax, litryn_source_id id,
                             litryn_authored_result **out_result,
                             litryn_authored_update_measurement *m)
{
    litryn_authored_result *flat = NULL;
    litryn_authored_result *reusable = NULL;
    ++m->full_lower_calls;
    litryn_result status = litryn_authored_lower_full_measured(allocator, source, syntax, id,
                                                               &m->full_lowering, &flat);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (litryn_authored_reuse_eligible(flat, &m->eligibility_records))
    {
        status = litryn_authored_reuse_initialize(flat, &reusable, &m->storage);
        if (status == LITRYN_OK)
        {
            ++m->reusable_initializations;
        }
    }
    if (status == LITRYN_OK)
    {
        *out_result = reusable != NULL ? reusable : flat;
        if (reusable == NULL)
        {
            flat = NULL;
        }
    }
    litryn_authored_result_destroy(flat);
    return status;
}

litryn_result litryn_authored_update_initialize(
    litryn_allocator allocator, const litryn_source *source, const litryn_syntax_tree *syntax,
    litryn_source_id source_id, litryn_authored_result **out_result,
    litryn_authored_sidecar **out_sidecar, litryn_authored_update_measurement *measurement)
{
    litryn_authored_update_measurement local = {0};
    litryn_authored_update_measurement *m = measurement != NULL ? measurement : &local;
    litryn_authored_result *result = NULL;
    litryn_result status = validate_current(source, syntax, source_id);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!litryn_allocator_is_valid(allocator) || out_result == NULL || out_sidecar == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *m = (litryn_authored_update_measurement){0};
    m->reason = LITRYN_AUTHORED_UPDATE_INITIAL;
    status = rebuild(allocator, source, syntax, source_id, &result, m);
    if (status == LITRYN_OK)
    {
        status = finish_pair(allocator, syntax, result, out_result, out_sidecar, m);
    }
    if (status != LITRYN_OK)
    {
        litryn_authored_result_destroy(result);
    }
    return status;
}

typedef struct authored_update_region
{
    litryn_syntax_evidence_region syntax;
    size_t first, count;
    litryn_authored_result *fragment;
} authored_update_region;

/* Body items [first, first + count) replaced, of bytes [region_start, region_end) before the
 * transition, holding changes [change_first, change_first + change_count), the new syntax children
 * [record_first, record_end) of the body's Content over the same paragraphs, and their lowering,
 * of `made` paragraphs. */
typedef struct body_span
{
    size_t first, count, made, change_first, change_count, record_first, record_end;
    size_t region_start, region_end; /* The items' bytes before the transition. */
    litryn_authored_result *fragment;
} body_span;

struct litryn_authored_update_plan
{
    const litryn_authored_result *old_result;
    const litryn_authored_sidecar *old_sidecar;
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    litryn_source_id source_id;
    const litryn_text_transition *transition;
    const litryn_syntax_evidence *evidence;
    size_t region_count, allocation_size;
    litryn_authored_result *rebuilt;
    const litryn_authored_result *published_result;
    const litryn_authored_sidecar *published_sidecar;
    bool lowered, published;
    /* Changes inside one story's body: its root child and the body's syntax record, and per span
     * of body items replaced the children lowered in their place. */
    bool in_body;
    size_t story, body_record;
    litryn_vector spans; /* body_span, in order and apart. */
    litryn_authored_update_measurement measurement;
    authored_update_region regions[];
};

static void add_lower_measurement(litryn_authored_lower_measurement *out,
                                  const litryn_authored_lower_measurement *add)
{
#define ADD(field) out->field += add->field
    ADD(syntax_nodes);
    ADD(syntax_diagnostics);
    ADD(syntax_metadata_records_visited);
    ADD(syntax_relations_visited);
    ADD(source_seeks);
    ADD(source_bytes_inspected);
    ADD(semantic_records_produced);
    ADD(authored_nodes);
    ADD(authored_origins);
    ADD(validation_records_visited);
    ADD(validation_relations_visited);
    ADD(published_blocks);
    ADD(minimum_payload_bytes);
#undef ADD
}

static litryn_result fragment_has_document_form(const litryn_authored_result *fragment,
                                                bool *out_found)
{
    if (fragment == NULL || out_found == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_found = false;
    for (litryn_authored_handle handle = litryn_authored_handle_null();
         litryn_authored_result_next_node(fragment, &handle);)
    {
        litryn_authored_node_info info;
        litryn_result status = litryn_authored_result_node(fragment, handle, &info);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_construct_info construct;
            status = litryn_authored_result_construct(fragment, handle, &construct);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (construct.core_form == LITRYN_AUTHORED_CORE_DOCUMENT)
            {
                *out_found = true;
                return LITRYN_OK;
            }
        }
    }
    return LITRYN_OK;
}

static litryn_result validate_update(const litryn_authored_result *old_result,
                                     const litryn_authored_sidecar *old_sidecar,
                                     const litryn_source *source, const litryn_syntax_tree *syntax,
                                     litryn_source_id source_id,
                                     const litryn_text_transition *transition,
                                     const litryn_syntax_evidence *evidence)
{
    litryn_authored_source_entry old_source;
    litryn_result status = validate_current(source, syntax, source_id);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (old_result == NULL || old_sidecar == NULL || old_sidecar->result_identity != old_result ||
        litryn_text_transition_validate(transition) != LITRYN_OK ||
        litryn_authored_result_source_count(old_result) != 1 ||
        litryn_authored_result_source(old_result, 0, &old_source) != LITRYN_OK ||
        !litryn_source_id_equal(source_id, old_source.id) ||
        !litryn_source_id_equal(source_id, old_sidecar->source.id))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (old_source.revision != transition->old_revision ||
        old_sidecar->source.revision != old_source.revision ||
        syntax->source_revision != transition->new_revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (old_source.length != transition->old_length ||
        old_sidecar->source.length != old_source.length ||
        syntax->source_length != transition->new_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (evidence != NULL &&
        (litryn_syntax_evidence_validate(evidence, syntax, transition) != LITRYN_OK ||
         old_sidecar->syntax_identity != evidence->tree_identity ||
         old_sidecar->publication != evidence->old_publication))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

void litryn_authored_update_plan_destroy(litryn_authored_update_plan *plan)
{
    if (plan != NULL)
    {
        const litryn_allocator allocator = plan->old_result->allocator;
        for (size_t i = 0; i < plan->region_count; ++i)
        {
            litryn_authored_result_destroy(plan->regions[i].fragment);
        }
        litryn_authored_result_destroy(plan->rebuilt);
        for (size_t i = 0; i < plan->spans.length; ++i)
        {
            litryn_authored_result_destroy(((body_span *)plan->spans.data)[i].fragment);
        }
        litryn_vector_destroy(&plan->spans);
        litryn_deallocate(allocator, plan, plan->allocation_size,
                          alignof(litryn_authored_update_plan));
    }
}

litryn_authored_update_measurement
litryn_authored_update_plan_measure(const litryn_authored_update_plan *plan)
{
    return plan == NULL ? (litryn_authored_update_measurement){0} : plan->measurement;
}

/* A parser dependency region may include an unchanged configuration immediately
 * before changed prose. Retain that owner only when the complete leading bytes
 * precede every edit and the new CST proves the same root construct envelope.
 * Changed headers, attachment, placement, or preceding bytes stay canonical. */
static litryn_result retain_leading_configuration(const litryn_authored_result *old,
                                                  const litryn_syntax_tree *syntax,
                                                  const litryn_text_transition *transition,
                                                  litryn_syntax_evidence_region *region,
                                                  size_t *queries)
{
    litryn_authored_configuration_info configuration;
    litryn_result status =
        litryn_authored_result_configuration(old, litryn_authored_result_root(old), &configuration);
    ++*queries;
    if (status != LITRYN_OK || !configuration.structurally_valid)
    {
        return status;
    }
    litryn_authored_reference reference;
    litryn_authored_origin origin;
    status = litryn_authored_result_reference(old, litryn_authored_result_root(old), 1, &reference);
    if (status == LITRYN_OK && reference.kind != LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_origin(old, reference.target, 0, &origin);
    }
    *queries += 2;
    if (status != LITRYN_OK)
    {
        return status;
    }
    const size_t end = origin.start + origin.length;
    if (transition->count == 0 || transition->changes[0].old_start < end ||
        region->old_start != region->new_start || region->old_start > origin.start ||
        region->old_length <= origin.length || region->new_length <= origin.length)
    {
        return LITRYN_OK;
    }
    /* Unchanged leading trivia can precede the configuration in the parser's
     * dependency region. Consume only complete non-semantic records here. */
    litryn_syntax_evidence_region *output = region;
    litryn_syntax_evidence_region retained = *region;
    while (retained.new_start < origin.start)
    {
        const litryn_syntax_record *trivia = litryn_syntax_record_at(syntax, retained.new_first);
        ++*queries;
        if (trivia == NULL)
        {
            return LITRYN_OK;
        }
        size_t entries = 1;
        size_t length = 0;
        if (trivia->type == LITRYN_SYNTAX_RECORD_NODE)
        {
            if (trivia->as.node.kind != LITRYN_SYNTAX_TRIVIA &&
                trivia->as.node.kind != LITRYN_SYNTAX_COMMENT)
            {
                return LITRYN_OK;
            }
            length = trivia->as.node.length;
            entries = trivia->as.node.entries;
        }
        else if (trivia->type != LITRYN_SYNTAX_RECORD_CHECKPOINT)
        {
            return LITRYN_OK;
        }
        if (length > origin.start - retained.new_start || entries == 0 ||
            entries > retained.new_end - retained.new_first ||
            entries > retained.old_end - retained.old_first)
        {
            return LITRYN_OK;
        }
        retained.old_first += entries;
        retained.new_first += entries;
        retained.old_start += length;
        retained.new_start += length;
        retained.old_length -= length;
        retained.new_length -= length;
    }
    region = &retained;
    const litryn_syntax_record *record = litryn_syntax_record_at(syntax, region->new_first);
    ++*queries;
    if (record == NULL || record->type != LITRYN_SYNTAX_RECORD_NODE ||
        record->as.node.kind != LITRYN_SYNTAX_STANDALONE_CONSTRUCT || record->as.node.flags != 0 ||
        record->as.node.length < origin.length || record->as.node.length >= region->old_length ||
        record->as.node.length >= region->new_length ||
        record->as.node.length > transition->changes[0].old_start - origin.start ||
        record->as.node.entries > region->new_end - region->new_first ||
        record->as.node.entries > region->old_end - region->old_first)
    {
        return LITRYN_OK;
    }
    size_t child = region->new_first + 1;
    const litryn_syntax_record *construct = litryn_syntax_record_at(syntax, child);
    ++*queries;
    if (construct != NULL && construct->type == LITRYN_SYNTAX_RECORD_CHECKPOINT)
    {
        construct = litryn_syntax_record_at(syntax, ++child);
        ++*queries;
    }
    if (construct == NULL || construct->type != LITRYN_SYNTAX_RECORD_NODE ||
        construct->as.node.kind != LITRYN_SYNTAX_CONSTRUCT ||
        construct->as.node.length != origin.length || construct->as.node.flags != 0)
    {
        return LITRYN_OK;
    }
    region->old_start += record->as.node.length;
    region->new_start += record->as.node.length;
    region->old_length -= record->as.node.length;
    region->new_length -= record->as.node.length;
    region->old_first += record->as.node.entries;
    region->new_first += record->as.node.entries;
    *output = retained;
    return LITRYN_OK;
}

/* Stories are root declarations, so ordinary typing has a nested Content owner. Authored semantics
 * are spliced at root children: widen the parser's region to the one root declaration holding that
 * owner, and replace exactly that declaration. Every change must lie inside it. The parser reports
 * root_issues only for root-owned regions, so a nested owner reads the root's own metadata. */
static bool widen_to_root_declaration(const litryn_syntax_tree *syntax,
                                      const litryn_text_transition *transition,
                                      const litryn_syntax_evidence *evidence,
                                      litryn_syntax_evidence_region *out)
{
    size_t top = evidence->new_owner;
    for (size_t parent = litryn_syntax_parent_entry(syntax, top); parent != 0;
         parent = litryn_syntax_parent_entry(syntax, top))
    {
        if (parent >= top)
        {
            return false;
        }
        top = parent;
    }
    const litryn_syntax_record *record = litryn_syntax_record_at(syntax, top);
    if (top == 0 || record == NULL || record->type != LITRYN_SYNTAX_RECORD_NODE)
    {
        return false;
    }
    size_t before[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&syntax->records, top, before);
    const size_t start = before[0];
    const size_t new_length = record->as.node.length;
    size_t removed = 0;
    size_t added = 0;
    for (size_t i = 0; i < transition->count; ++i)
    {
        removed += transition->changes[i].old_length;
        added += transition->changes[i].new_length;
    }
    if (added > new_length || new_length - added > SIZE_MAX - removed ||
        transition->changes[0].old_start < start)
    {
        return false;
    }
    const size_t old_length = new_length - added + removed;
    const litryn_text_change last = transition->changes[transition->count - 1];
    if (last.old_start + last.old_length > start + old_length)
    {
        return false;
    }
    *out = (litryn_syntax_evidence_region){
        .new_first = top,
        .new_end = top + record->as.node.entries,
        .old_start = start,
        .old_length = old_length,
        .new_start = start,
        .new_length = new_length,
        .change_first = 0,
        .change_count = transition->count,
    };
    return true;
}

typedef struct body_plan
{
    size_t story, record;
    litryn_vector spans; /* body_span */
} body_plan;

/* Whether root child `index` is a `\story` or a `\paginate`: region lowering in its text equals
 * full lowering (its construct has no core form, so no decision reads past the body), which is
 * not shown for the other bodies held as sequences (a page's). Its name precedes the change, at
 * the same bytes in the new source. */
static bool is_story(const litryn_authored_result *old_result, const litryn_source *source,
                     size_t index)
{
    litryn_authored_handle content;
    litryn_authored_handle child;
    litryn_authored_construct_info construct;
    size_t segments;
    litryn_authored_origin origin;
    char name[8];
    return litryn_authored_result_child(old_result, litryn_authored_result_root(old_result), 0,
                                        &content) == LITRYN_OK &&
           litryn_authored_result_child(old_result, content, index, &child) == LITRYN_OK &&
           litryn_authored_result_construct(old_result, child, &construct) == LITRYN_OK &&
           construct.has_name &&
           litryn_authored_result_name_segment_count(old_result, construct.name, &segments) ==
               LITRYN_OK &&
           segments == 1 &&
           litryn_authored_result_name_segment(old_result, construct.name, 0, &origin) ==
               LITRYN_OK &&
           (origin.length == 5 || origin.length == 8) &&
           litryn_source_copy(source, litryn_source_revision(source), origin.start, origin.length,
                              name) == LITRYN_OK &&
           (origin.length == 5 ? !memcmp(name, "story", 5) : !memcmp(name, "paginate", 8));
}

/* The children of the body's Content `body` over the new bytes [start, end): contiguous, none
 * crossing an end, as [*first, *end_record). False when they do not tile the bytes. */
static bool body_records(const litryn_syntax_tree *syntax, size_t body, size_t start, size_t end,
                         size_t *first_record, size_t *end_record)
{
    const litryn_syntax_record *owner = litryn_syntax_record_at(syntax, body);
    /* The children before the one holding the first byte end before it, so the walk starts at
     * that child: up from the record holding the byte to the body's child. A diagnostic before it
     * refuses as the whole walk would, so the walk then starts at the first child. */
    size_t from = body + 1;
    if (start < syntax->records.total[0])
    {
        size_t child = litryn_blocks_find(&syntax->records, 0, start);
        size_t parent = child > body ? litryn_syntax_parent_entry(syntax, child) : 0;
        while (parent > body && parent < child)
        {
            child = parent;
            parent = litryn_syntax_parent_entry(syntax, child);
        }
        if (parent == body && child > body && child < body + owner->as.node.entries)
        {
            size_t at_first[LITRYN_BLOCK_METRICS];
            size_t at_child[LITRYN_BLOCK_METRICS];
            litryn_blocks_prefix(&syntax->records, body + 1, at_first);
            litryn_blocks_prefix(&syntax->records, child, at_child);
            from = at_child[2] == at_first[2] ? child : from;
        }
    }
    size_t first = 0;
    size_t last = 0;
    for (size_t child = from; child < body + owner->as.node.entries;)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, child);
        if (record == NULL || record->type != LITRYN_SYNTAX_RECORD_NODE ||
            record->as.node.entries == 0)
        {
            return false;
        }
        size_t before[LITRYN_BLOCK_METRICS];
        litryn_blocks_prefix(&syntax->records, child, before);
        const size_t child_start = before[0];
        const size_t stop = child_start + record->as.node.length;
        if (child_start >= end)
        {
            break;
        }
        if (stop > start)
        {
            if (child_start < start || stop > end)
            {
                return false;
            }
            first = first ? first : child;
            last = child + record->as.node.entries;
        }
        child += record->as.node.entries;
    }
    *first_record = first;
    *end_record = last;
    return first != 0;
}

/* Typing changes inside a story's paragraphs: per run of the story's body items holding one or
 * more of them (by their old bytes), those items, and the new syntax children of the body's
 * Content over the same paragraphs; changes in the same items share a span. *admitted false when a
 * change is not inside the one story body's items, or the children do not tile a span's bytes.
 * out->spans is the caller's, initialized on any result. */
static litryn_result plan_body(const litryn_authored_result *old_result,
                               const litryn_source *source, const litryn_syntax_tree *syntax,
                               const litryn_text_transition *transition,
                               const litryn_syntax_evidence *evidence, body_plan *out,
                               bool *admitted)
{
    *admitted = false;
    litryn_result status = litryn_vector_init(&out->spans, old_result->allocator, sizeof(body_span),
                                              alignof(body_span));
    if (status != LITRYN_OK || transition->count == 0 || evidence == NULL ||
        evidence->new_owner == 0)
    {
        return status;
    }
    /* The body: the outermost Content on the owner's path below its root declaration. */
    size_t body = 0;
    for (size_t entry = evidence->new_owner; entry != 0;)
    {
        const size_t parent = litryn_syntax_parent_entry(syntax, entry);
        if (parent >= entry)
        {
            return LITRYN_OK;
        }
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, entry);
        if (parent != 0 && record != NULL && record->type == LITRYN_SYNTAX_RECORD_NODE &&
            record->as.node.kind == LITRYN_SYNTAX_CONTENT)
        {
            body = entry;
        }
        entry = parent;
    }
    if (body == 0 || litryn_syntax_record_at(syntax, body) == NULL)
    {
        return LITRYN_OK;
    }
    /* Each change's items and old bytes; a change in the last span's items joins it. */
    for (size_t i = 0; i < transition->count; ++i)
    {
        const litryn_text_change change = transition->changes[i];
        size_t story = 0;
        size_t first = 0;
        size_t count = 0;
        size_t region_start = 0;
        size_t region_end = 0;
        bool found = false;
        status =
            litryn_authored_reuse_body_span(old_result, change.old_start, change.old_length, &story,
                                            &first, &count, &region_start, &region_end, &found);
        if (status != LITRYN_OK || !found || (i && story != out->story))
        {
            return status;
        }
        out->story = story;
        body_span *last =
            out->spans.length ? (body_span *)out->spans.data + out->spans.length - 1 : NULL;
        if (last && first < last->first + last->count)
        {
            if (first + count > last->first + last->count)
            {
                last->count = first + count - last->first;
                last->region_end = region_end;
            }
            ++last->change_count;
            continue;
        }
        const body_span span = {.first = first,
                                .count = count,
                                .change_first = i,
                                .change_count = 1,
                                .region_start = region_start,
                                .region_end = region_end};
        status = litryn_vector_append(&out->spans, &span, 1);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    if (!is_story(old_result, source, out->story))
    {
        return LITRYN_OK;
    }
    /* Each span's new bytes: moved by the changes before it, and its own. */
    size_t old_before = 0;
    size_t new_before = 0;
    for (size_t k = 0; k < out->spans.length; ++k)
    {
        body_span *span = (body_span *)out->spans.data + k;
        size_t old_in = 0;
        size_t new_in = 0;
        for (size_t i = 0; i < span->change_count; ++i)
        {
            const litryn_text_change change = transition->changes[span->change_first + i];
            old_in += change.old_length;
            new_in += change.new_length;
        }
        if (span->region_end - span->region_start < old_in || span->region_start < old_before ||
            span->region_start - old_before > SIZE_MAX - new_before ||
            span->region_end - old_before - old_in > SIZE_MAX - new_before - new_in)
        {
            return LITRYN_OK;
        }
        const size_t new_start = span->region_start - old_before + new_before;
        const size_t new_end = span->region_end - old_before - old_in + new_before + new_in;
        if (!body_records(syntax, body, new_start, new_end, &span->record_first, &span->record_end))
        {
            return LITRYN_OK;
        }
        old_before += old_in;
        new_before += new_in;
    }
    out->record = body;
    *admitted = true;
    return LITRYN_OK;
}

litryn_result litryn_authored_update_plan_create(
    const litryn_authored_result *old_result, const litryn_authored_sidecar *old_sidecar,
    const litryn_source *source, const litryn_syntax_tree *syntax, litryn_source_id source_id,
    const litryn_text_transition *transition, const litryn_syntax_evidence *evidence,
    litryn_authored_update_plan **out_plan)
{
    litryn_authored_update_plan *plan = NULL;
    litryn_authored_update_measurement measured = {0};
    litryn_authored_update_measurement *m = &measured;
    size_t allocation_size;
    litryn_result status =
        validate_update(old_result, old_sidecar, source, syntax, source_id, transition, evidence);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (out_plan == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    m->sidecar_entries = 1;
    m->reason = old_sidecar->contract != LITRYN_AUTHORED_CONTRACT_VERSION
                    ? LITRYN_AUTHORED_UPDATE_CONTRACT
                : evidence == NULL        ? LITRYN_AUTHORED_UPDATE_NO_EVIDENCE
                : evidence->full_fallback ? LITRYN_AUTHORED_UPDATE_PARSER_FULL
                : !old_sidecar->reusable  ? LITRYN_AUTHORED_UPDATE_NO_REUSABLE_STATE
                : evidence->root_issues   ? LITRYN_AUTHORED_UPDATE_ROOT_ISSUES
                                          : LITRYN_AUTHORED_UPDATE_LOCAL;
    litryn_syntax_evidence_region widened = {0};
    const bool nested = m->reason == LITRYN_AUTHORED_UPDATE_LOCAL && evidence->new_owner != 0;
    body_plan in_body = {0};
    bool body_local = false;
    if (nested)
    {
        if (litryn_syntax_record_at(syntax, 0)->as.node.metadata != 0)
        {
            m->reason = LITRYN_AUTHORED_UPDATE_ROOT_ISSUES;
        }
        else if ((status = plan_body(old_result, source, syntax, transition, evidence, &in_body,
                                     &body_local)) != LITRYN_OK)
        {
            litryn_vector_destroy(&in_body.spans);
            return status;
        }
        else if (!body_local && !widen_to_root_declaration(syntax, transition, evidence, &widened))
        {
            m->reason = LITRYN_AUTHORED_UPDATE_BOUNDARY;
        }
    }

    if (evidence != NULL)
    {
        m->evidence_regions = evidence->region_count;
    }

    if (!body_local)
    {
        litryn_vector_destroy(&in_body.spans);
    }
    if (evidence != NULL &&
        evidence->region_count > (SIZE_MAX - sizeof(*plan)) / sizeof(plan->regions[0]))
    {
        litryn_vector_destroy(&in_body.spans);
        return LITRYN_ERROR_OVERFLOW;
    }
    allocation_size =
        sizeof(*plan) + (evidence == NULL ? 0 : evidence->region_count) * sizeof(plan->regions[0]);
    status = litryn_allocate(old_result->allocator, allocation_size,
                             alignof(litryn_authored_update_plan), (void **)&plan);
    if (status != LITRYN_OK)
    {
        litryn_vector_destroy(&in_body.spans);
        return status;
    }
    memset(plan, 0, allocation_size);
    plan->old_result = old_result;
    plan->old_sidecar = old_sidecar;
    plan->source = source;
    plan->syntax = syntax;
    plan->source_id = source_id;
    plan->transition = transition;
    plan->evidence = evidence;
    plan->allocation_size = allocation_size;
    plan->measurement = measured;
    if (body_local)
    {
        plan->in_body = true;
        plan->story = in_body.story;
        plan->body_record = in_body.record;
        plan->spans = in_body.spans; /* The plan's now. */
    }
    else if (m->reason == LITRYN_AUTHORED_UPDATE_LOCAL)
    {
        const litryn_syntax_evidence_region *regions =
            nested ? &widened : litryn_syntax_evidence_regions_const(evidence);
        const size_t region_count = nested ? 1 : evidence->region_count;
        for (size_t i = 0; status == LITRYN_OK && i < region_count; ++i)
        {
            litryn_syntax_evidence_region current = regions[i];
            status = retain_leading_configuration(old_result, syntax, transition, &current,
                                                  &plan->measurement.owner_queries);
            if (status != LITRYN_OK)
            {
                break;
            }
            bool safe;
            size_t first;
            size_t count;
            status = litryn_authored_reuse_select(old_result, current.old_start, current.old_length,
                                                  &first, &count, &safe,
                                                  &plan->measurement.owner_queries);
            if (status != LITRYN_OK)
            {
                break;
            }
            if (!safe && plan->region_count != 0)
            {
                authored_update_region *previous = &plan->regions[plan->region_count - 1];
                const size_t old_end = current.old_start + current.old_length;
                const size_t combined_length = old_end - previous->syntax.old_start;
                status = litryn_authored_reuse_select(old_result, previous->syntax.old_start,
                                                      combined_length, &first, &count, &safe,
                                                      &plan->measurement.owner_queries);
                if (status == LITRYN_OK && safe)
                {
                    const size_t new_end = current.new_start + current.new_length;
                    previous->first = first;
                    previous->count = count;
                    previous->syntax.old_end = current.old_end;
                    previous->syntax.new_end = current.new_end;
                    previous->syntax.old_length = combined_length;
                    previous->syntax.new_length = new_end - previous->syntax.new_start;
                    previous->syntax.change_count += current.change_count;
                    ++plan->measurement.merged_regions;
                    continue;
                }
            }
            if (!safe)
            {
                plan->measurement.reason = LITRYN_AUTHORED_UPDATE_BOUNDARY;
                break;
            }
            if (plan->region_count != 0)
            {
                size_t previous_end = plan->regions[plan->region_count - 1].first +
                                      plan->regions[plan->region_count - 1].count;
                if (first < previous_end)
                {
                    authored_update_region *previous = &plan->regions[plan->region_count - 1];
                    const size_t selected_end = first + count;
                    const size_t old_end = current.old_start + current.old_length;
                    const size_t new_end = current.new_start + current.new_length;
                    if (selected_end > previous_end)
                    {
                        previous->count = selected_end - previous->first;
                    }
                    previous->syntax.old_end = current.old_end;
                    previous->syntax.new_end = current.new_end;
                    previous->syntax.old_length = old_end - previous->syntax.old_start;
                    previous->syntax.new_length = new_end - previous->syntax.new_start;
                    previous->syntax.change_count += current.change_count;
                    ++plan->measurement.merged_regions;
                    continue;
                }
            }
            plan->regions[plan->region_count].syntax = current;
            plan->regions[plan->region_count].first = first;
            plan->regions[plan->region_count].count = count;
            ++plan->region_count;
        }
    }
    plan->measurement.normalized_regions = plan->in_body ? 1 : plan->region_count;
    if (status != LITRYN_OK)
    {
        litryn_authored_update_plan_destroy(plan);
        return status;
    }
    *out_plan = plan;
    return LITRYN_OK;
}

litryn_result litryn_authored_update_plan_lower(litryn_authored_update_plan *plan)
{
    if (plan == NULL || plan->lowered || plan->published)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status =
        validate_update(plan->old_result, plan->old_sidecar, plan->source, plan->syntax,
                        plan->source_id, plan->transition, plan->evidence);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_update_measurement *m = &plan->measurement;
    if (plan->in_body)
    {
        /* The story's changed paragraphs alone, lowered in their body, span by span. */
        bool admitted = true;
        for (size_t k = 0; status == LITRYN_OK && admitted && k < plan->spans.length; ++k)
        {
            body_span *span = &((body_span *)plan->spans.data)[k];
            litryn_authored_lower_measurement region_measurement = {0};
            const litryn_authored_syntax_region paragraphs = {
                .first = span->record_first,
                .end = span->record_end,
                .owner = plan->body_record,
                .site = LITRYN_AUTHORED_REGION_CONTENT,
            };
            status = litryn_authored_lower_region(plan->old_result->allocator, plan->source,
                                                  plan->syntax, plan->source_id, &paragraphs,
                                                  &region_measurement, &span->fragment);
            add_lower_measurement(&m->lowering, &region_measurement);
            admitted = status == LITRYN_OK &&
                       litryn_authored_reuse_eligible(span->fragment, &m->eligibility_records);
            if (admitted)
            {
                bool contains_document = false;
                admitted =
                    fragment_has_document_form(span->fragment, &contains_document) == LITRYN_OK &&
                    !contains_document;
            }
        }
        if (status == LITRYN_OK && !admitted)
        {
            /* Not spliced: the story is lowered as a whole, as before. */
            for (size_t k = 0; k < plan->spans.length; ++k)
            {
                litryn_authored_result_destroy(((body_span *)plan->spans.data)[k].fragment);
                ((body_span *)plan->spans.data)[k].fragment = NULL;
            }
            plan->in_body = false;
            m->reason = LITRYN_AUTHORED_UPDATE_UNSUPPORTED;
        }
        for (size_t k = 0; status == LITRYN_OK && plan->in_body && k < plan->spans.length; ++k)
        {
            body_span *span = &((body_span *)plan->spans.data)[k];
            litryn_authored_handle content;
            litryn_authored_node_info info;
            status = litryn_authored_result_child(
                span->fragment, litryn_authored_result_root(span->fragment), 0, &content);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_node(span->fragment, content, &info);
            }
            if (status == LITRYN_OK)
            {
                m->old_children += span->count;
                m->new_children += info.child_count;
                span->made = info.child_count;
            }
        }
    }
    else if (m->reason == LITRYN_AUTHORED_UPDATE_LOCAL)
    {
        for (size_t i = 0; status == LITRYN_OK && i < plan->region_count; ++i)
        {
            litryn_authored_lower_measurement region_measurement = {0};
            litryn_authored_handle content;
            litryn_authored_node_info info;

            const litryn_authored_syntax_region roots = {
                .first = plan->regions[i].syntax.new_first,
                .end = plan->regions[i].syntax.new_end,
                .owner = 0,
                .site = LITRYN_AUTHORED_REGION_SOURCE_ROOT,
            };
            status = litryn_authored_lower_region(plan->old_result->allocator, plan->source,
                                                  plan->syntax, plan->source_id, &roots,
                                                  &region_measurement, &plan->regions[i].fragment);
            add_lower_measurement(&m->lowering, &region_measurement);
            if (status == LITRYN_OK)
            {
                bool contains_document = false;
                status = fragment_has_document_form(plan->regions[i].fragment, &contains_document);
                if (status == LITRYN_OK && contains_document)
                {
                    m->reason = LITRYN_AUTHORED_UPDATE_UNSUPPORTED;
                }
            }
            if (status == LITRYN_OK && m->reason == LITRYN_AUTHORED_UPDATE_LOCAL &&
                !litryn_authored_reuse_eligible(plan->regions[i].fragment, &m->eligibility_records))
            {
                m->reason = LITRYN_AUTHORED_UPDATE_UNSUPPORTED;
            }
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_child(
                    plan->regions[i].fragment,
                    litryn_authored_result_root(plan->regions[i].fragment), 0, &content);
            }
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_node(plan->regions[i].fragment, content, &info);
            }
            if (status == LITRYN_OK)
            {
                m->old_children += plan->regions[i].count;
                m->new_children += info.child_count;
            }
        }
    }
    if (status == LITRYN_OK && !plan->in_body && m->reason != LITRYN_AUTHORED_UPDATE_LOCAL)
    {
        status = rebuild(plan->old_result->allocator, plan->source, plan->syntax, plan->source_id,
                         &plan->rebuilt, m);
    }
    if (status == LITRYN_OK)
    {
        plan->lowered = true;
    }
    else
    {
        for (size_t i = 0; i < plan->region_count; ++i)
        {
            litryn_authored_result_destroy(plan->regions[i].fragment);
            plan->regions[i].fragment = NULL;
        }
        litryn_authored_result_destroy(plan->rebuilt);
        plan->rebuilt = NULL;
        for (size_t k = 0; k < plan->spans.length; ++k)
        {
            litryn_authored_result_destroy(((body_span *)plan->spans.data)[k].fragment);
            ((body_span *)plan->spans.data)[k].fragment = NULL;
        }
    }
    return status;
}

litryn_result litryn_authored_update_plan_publish(litryn_authored_update_plan *plan,
                                                  litryn_authored_result **out_result,
                                                  litryn_authored_sidecar **out_sidecar)
{
    if (plan == NULL || !plan->lowered || plan->published || out_result == NULL ||
        out_sidecar == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status =
        validate_update(plan->old_result, plan->old_sidecar, plan->source, plan->syntax,
                        plan->source_id, plan->transition, plan->evidence);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_result *result = plan->rebuilt;
    /* The splices stated, the sidecar's once it is made. */
    const litryn_allocator allocator = plan->old_result->allocator;
    const size_t span_count = plan->spans.length;
    litryn_authored_body_span *stated = NULL;
    bool spliced = false;
    if (plan->in_body)
    {
        const litryn_authored_reuse_edit edit = {
            .transition = plan->transition,
            .source_id = plan->source_id,
            .new_source = plan->source,
            .old_child_index = plan->story,
            .old_child_count = 1,
        };
        const body_span *planned = plan->spans.data;
        litryn_authored_reuse_span *spans = NULL;
        status = span_count > SIZE_MAX / sizeof(*spans) || span_count > SIZE_MAX / sizeof(*stated)
                     ? LITRYN_ERROR_OVERFLOW
                     : litryn_allocate(allocator, span_count * sizeof(*spans),
                                       alignof(litryn_authored_reuse_span), (void **)&spans);
        if (status == LITRYN_OK)
        {
            status = litryn_allocate(allocator, span_count * sizeof(*stated),
                                     alignof(litryn_authored_body_span), (void **)&stated);
        }
        for (size_t k = 0; status == LITRYN_OK && k < span_count; ++k)
        {
            spans[k] = (litryn_authored_reuse_span){.first = planned[k].first,
                                                    .count = planned[k].count,
                                                    .replacement = planned[k].fragment,
                                                    .change_first = planned[k].change_first,
                                                    .change_count = planned[k].change_count};
            stated[k] = (litryn_authored_body_span){.first = planned[k].first,
                                                    .count = planned[k].count,
                                                    .made = planned[k].made,
                                                    .change_first = planned[k].change_first,
                                                    .change_count = planned[k].change_count};
        }
        if (status == LITRYN_OK)
        {
            status = litryn_authored_reuse_replace_body(plan->old_result, &edit, spans, span_count,
                                                        &result, &plan->measurement.storage);
        }
        litryn_deallocate(allocator, spans, span_count * sizeof(*spans),
                          alignof(litryn_authored_reuse_span));
        if (status == LITRYN_ERROR_LIMIT)
        {
            /* Not admitted by the store (issues, no paragraph, no key left): lowered whole. */
            plan->measurement.reason = LITRYN_AUTHORED_UPDATE_UNSUPPORTED;
            status = rebuild(plan->old_result->allocator, plan->source, plan->syntax,
                             plan->source_id, &plan->rebuilt, &plan->measurement);
            result = plan->rebuilt;
        }
        else if (status == LITRYN_OK)
        {
            spliced = !plan->measurement.storage.renumbered;
        }
    }
    else if (plan->measurement.reason == LITRYN_AUTHORED_UPDATE_LOCAL)
    {
        litryn_vector edits = {0};
        status = litryn_vector_init(&edits, plan->old_result->allocator,
                                    sizeof(litryn_authored_reuse_region_edit),
                                    alignof(litryn_authored_reuse_region_edit));
        for (size_t i = 0; status == LITRYN_OK && i < plan->region_count; ++i)
        {
            const litryn_syntax_evidence_region *syntax = &plan->regions[i].syntax;
            const litryn_authored_reuse_region_edit edit = {
                .old_child_index = plan->regions[i].first,
                .old_child_count = plan->regions[i].count,
                .replacement = plan->regions[i].fragment,
                .region = {.old_start = syntax->old_start,
                           .old_length = syntax->old_length,
                           .new_start = syntax->new_start,
                           .new_length = syntax->new_length},
                .change_first = syntax->change_first,
                .change_count = syntax->change_count,
            };
            status = litryn_vector_append(&edits, &edit, 1);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_authored_reuse_replace_regions(
                plan->old_result, plan->transition, plan->source_id, plan->source, edits.data,
                edits.length, &result, &plan->measurement.storage);
        }
        litryn_vector_destroy(&edits);
    }
    if (status == LITRYN_OK)
    {
        status = finish_pair(plan->old_result->allocator, plan->syntax, result, out_result,
                             out_sidecar, &plan->measurement);
    }
    if (status == LITRYN_OK && spliced)
    {
        litryn_authored_update_measurement *m = &plan->measurement;
        (*out_sidecar)->body_spans = stated;
        (*out_sidecar)->body_span_count = span_count;
        stated = NULL;
        m->body_spliced = true;
        m->body_story = plan->story;
        m->body_spans = (*out_sidecar)->body_spans;
        m->body_span_count = span_count;
        m->body_paired = m->storage.body_paired;
    }
    litryn_deallocate(allocator, stated, span_count * sizeof(*stated),
                      alignof(litryn_authored_body_span));
    if (status == LITRYN_OK)
    {
        plan->rebuilt = NULL;
        plan->published = true; /* Single publication; retry failure is allowed. */
        plan->published_result = *out_result;
        plan->published_sidecar = *out_sidecar;
    }
    else if (result != plan->rebuilt)
    {
        litryn_authored_result_destroy(result);
    }
    return status;
}

litryn_result litryn_authored_update(
    const litryn_authored_result *old_result, const litryn_authored_sidecar *old_sidecar,
    const litryn_source *source, const litryn_syntax_tree *syntax, litryn_source_id source_id,
    const litryn_text_transition *transition, const litryn_syntax_evidence *evidence,
    litryn_authored_result **out_result, litryn_authored_sidecar **out_sidecar,
    litryn_authored_update_measurement *measurement)
{
    litryn_authored_update_plan *plan = NULL;
    if (out_result == NULL || out_sidecar == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_authored_update_plan_create(
        old_result, old_sidecar, source, syntax, source_id, transition, evidence, &plan);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_update_plan_lower(plan);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_authored_update_plan_publish(plan, out_result, out_sidecar);
    }
    if (measurement != NULL)
    {
        *measurement = litryn_authored_update_plan_measure(plan);
    }
    litryn_authored_update_plan_destroy(plan);
    return status;
}
