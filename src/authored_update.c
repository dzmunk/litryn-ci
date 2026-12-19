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
};

void litryn_authored_sidecar_destroy(litryn_authored_sidecar *sidecar)
{
    if (sidecar != NULL)
    {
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
    /* A change inside one story's body: its root child, the body items replaced, and the
     * body's syntax record with the children lowered in their place. */
    bool in_body;
    size_t story, body_first, body_count, body_record, record_first, record_end;
    litryn_authored_result *body_fragment;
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
        litryn_authored_result_destroy(plan->body_fragment);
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
    size_t story, first, count, record, record_first, record_end;
} body_plan;

/* A typing change inside a story's paragraphs: the story body items around it (by their old
 * bytes) and the new syntax children of the body's Content over the same paragraphs. False when
 * the change is not inside one story body's items, or the children do not tile the bytes. */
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

static bool plan_body(const litryn_authored_result *old_result, const litryn_source *source,
                      const litryn_syntax_tree *syntax, const litryn_text_transition *transition,
                      const litryn_syntax_evidence *evidence, body_plan *out)
{
    if (transition->count != 1 || evidence == NULL || evidence->new_owner == 0)
    {
        return false;
    }
    const litryn_text_change change = transition->changes[0];
    size_t region_start;
    size_t region_end;
    bool found = false;
    if (litryn_authored_reuse_body_span(old_result, change.old_start, change.old_length,
                                        &out->story, &out->first, &out->count, &region_start,
                                        &region_end, &found) != LITRYN_OK ||
        !found || region_end - change.old_length > SIZE_MAX - change.new_length ||
        !is_story(old_result, source, out->story))
    {
        return false;
    }
    const size_t new_end = region_end - change.old_length + change.new_length;
    /* The body: the outermost Content on the owner's path below its root declaration. */
    size_t body = 0;
    for (size_t entry = evidence->new_owner; entry != 0;)
    {
        const size_t parent = litryn_syntax_parent_entry(syntax, entry);
        if (parent >= entry)
        {
            return false;
        }
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, entry);
        if (parent != 0 && record != NULL && record->type == LITRYN_SYNTAX_RECORD_NODE &&
            record->as.node.kind == LITRYN_SYNTAX_CONTENT)
        {
            body = entry;
        }
        entry = parent;
    }
    const litryn_syntax_record *owner = body ? litryn_syntax_record_at(syntax, body) : NULL;
    if (owner == NULL)
    {
        return false;
    }
    /* Its children over [region_start, new_end): contiguous, none crossing an end. The children
     * before the one holding the region's first byte end before the region, so the walk starts
     * at that child: up from the record holding the byte to the body's child. A diagnostic
     * before it refuses as the whole walk would, so the walk then starts at the first child. */
    size_t from = body + 1;
    if (region_start < syntax->records.total[0])
    {
        size_t child = litryn_blocks_find(&syntax->records, 0, region_start);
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
    size_t end = 0;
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
        const size_t start = before[0];
        const size_t stop = start + record->as.node.length;
        if (start >= new_end)
        {
            break;
        }
        if (stop > region_start)
        {
            if (start < region_start || stop > new_end)
            {
                return false;
            }
            first = first ? first : child;
            end = child + record->as.node.entries;
        }
        child += record->as.node.entries;
    }
    if (!first)
    {
        return false;
    }
    out->record = body;
    out->record_first = first;
    out->record_end = end;
    return true;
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
        else if (plan_body(old_result, source, syntax, transition, evidence, &in_body))
        {
            body_local = true;
        }
        else if (!widen_to_root_declaration(syntax, transition, evidence, &widened))
        {
            m->reason = LITRYN_AUTHORED_UPDATE_BOUNDARY;
        }
    }

    if (evidence != NULL)
    {
        m->evidence_regions = evidence->region_count;
    }

    if (evidence != NULL &&
        evidence->region_count > (SIZE_MAX - sizeof(*plan)) / sizeof(plan->regions[0]))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    allocation_size =
        sizeof(*plan) + (evidence == NULL ? 0 : evidence->region_count) * sizeof(plan->regions[0]);
    status = litryn_allocate(old_result->allocator, allocation_size,
                             alignof(litryn_authored_update_plan), (void **)&plan);
    if (status != LITRYN_OK)
    {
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
        plan->body_first = in_body.first;
        plan->body_count = in_body.count;
        plan->body_record = in_body.record;
        plan->record_first = in_body.record_first;
        plan->record_end = in_body.record_end;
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
        /* The story's changed paragraphs alone, lowered in their body. */
        litryn_authored_lower_measurement region_measurement = {0};
        const litryn_authored_syntax_region paragraphs = {
            .first = plan->record_first,
            .end = plan->record_end,
            .owner = plan->body_record,
            .site = LITRYN_AUTHORED_REGION_CONTENT,
        };
        status = litryn_authored_lower_region(plan->old_result->allocator, plan->source,
                                              plan->syntax, plan->source_id, &paragraphs,
                                              &region_measurement, &plan->body_fragment);
        add_lower_measurement(&m->lowering, &region_measurement);
        bool admitted = status == LITRYN_OK && litryn_authored_reuse_eligible(
                                                   plan->body_fragment, &m->eligibility_records);
        if (admitted)
        {
            bool contains_document = false;
            admitted =
                fragment_has_document_form(plan->body_fragment, &contains_document) == LITRYN_OK &&
                !contains_document;
        }
        if (status == LITRYN_OK && !admitted)
        {
            /* Not spliced: the story is lowered as a whole, as before. */
            litryn_authored_result_destroy(plan->body_fragment);
            plan->body_fragment = NULL;
            plan->in_body = false;
            m->reason = LITRYN_AUTHORED_UPDATE_UNSUPPORTED;
        }
        else if (status == LITRYN_OK)
        {
            litryn_authored_handle content;
            litryn_authored_node_info info;
            status = litryn_authored_result_child(
                plan->body_fragment, litryn_authored_result_root(plan->body_fragment), 0, &content);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_node(plan->body_fragment, content, &info);
            }
            if (status == LITRYN_OK)
            {
                m->old_children += plan->body_count;
                m->new_children += info.child_count;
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
        litryn_authored_result_destroy(plan->body_fragment);
        plan->body_fragment = NULL;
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
    if (plan->in_body)
    {
        const litryn_authored_reuse_edit edit = {
            .transition = plan->transition,
            .source_id = plan->source_id,
            .new_source = plan->source,
            .old_child_index = plan->story,
            .old_child_count = 1,
            .replacement = plan->body_fragment,
        };
        status = litryn_authored_reuse_replace_body(plan->old_result, &edit, plan->body_first,
                                                    plan->body_count, &result,
                                                    &plan->measurement.storage);
        if (status == LITRYN_ERROR_LIMIT)
        {
            /* Not admitted by the store (issues, no paragraph, no key left): lowered whole. */
            plan->measurement.reason = LITRYN_AUTHORED_UPDATE_UNSUPPORTED;
            status = rebuild(plan->old_result->allocator, plan->source, plan->syntax,
                             plan->source_id, &plan->rebuilt, &plan->measurement);
            result = plan->rebuilt;
        }
        else if (status == LITRYN_OK && !plan->measurement.storage.renumbered)
        {
            litryn_authored_update_measurement *m = &plan->measurement;
            m->body_spliced = true;
            m->body_story = plan->story;
            m->body_first = plan->body_first;
            m->body_count = plan->body_count;
            m->body_made = m->new_children;
            m->body_paired = m->storage.body_paired;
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
