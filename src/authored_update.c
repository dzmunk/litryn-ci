#include "authored_update.h"
#include "authored_internal.h"
#include "authored_presentation.h"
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
    ADD(publication_records_copied);
    ADD(publication_bytes_copied);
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
    for (size_t i = 0; i < litryn_authored_result_node_count(fragment); ++i)
    {
        const litryn_authored_handle handle = {(litryn_u32)i};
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
    /* Its children over [region_start, new_end): contiguous, none crossing an end. */
    size_t first = 0;
    size_t end = 0;
    for (size_t child = body + 1; child < body + owner->as.node.entries;)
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
            m->old_children += plan->body_count;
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

struct litryn_authored_presentation_certificate
{
    litryn_allocator allocator;
    const litryn_authored_result *old_result, *new_result;
    litryn_authored_presentation_facts facts;
};

static litryn_result
presentation_owner(const litryn_authored_result *result, litryn_authored_handle body, size_t index,
                   litryn_authored_handle *out_owner, litryn_authored_origin *out_envelope,
                   litryn_authored_kind *out_kind, litryn_authored_presentation_measurement *m)
{
    litryn_authored_node_info info;
    ++m->owner_queries;
    litryn_result status = litryn_authored_result_child(result, body, index, out_owner);
    if (status == LITRYN_OK)
    {
        ++m->owner_queries;
        status = litryn_authored_result_node(result, *out_owner, &info);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }

    *out_kind = info.kind;
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        ++m->owner_queries;
        litryn_authored_origin origin;
        status = litryn_authored_result_origin(result, *out_owner, i, &origin);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE && origin.source_entry == 0)
        {
            *out_envelope = origin;
            return LITRYN_OK;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result presentation_boundary(const litryn_authored_update_plan *plan,
                                           litryn_authored_handle old_body,
                                           litryn_authored_handle new_body, size_t old_index,
                                           size_t new_index, litryn_authored_origin *old_origin,
                                           litryn_authored_origin *new_origin,
                                           litryn_authored_presentation_measurement *m)
{
    litryn_authored_handle old_owner;
    litryn_authored_handle new_owner;
    litryn_authored_handle rebound;
    litryn_authored_kind ignored;
    litryn_result status = presentation_owner(plan->old_result, old_body, old_index, &old_owner,
                                              old_origin, &ignored, m);
    if (status == LITRYN_OK)
    {
        status = presentation_owner(plan->published_result, new_body, new_index, &new_owner,
                                    new_origin, &ignored, m);
    }
    litryn_authored_locator locator;
    if (status == LITRYN_OK)
    {
        ++m->locator_queries;
        status = litryn_authored_locator_from_handle(plan->old_result, old_owner, &locator);
    }
    if (status == LITRYN_OK)
    {
        ++m->locator_queries;
        status = litryn_authored_locator_to_handle(plan->published_result, locator, &rebound);
        if (status == LITRYN_OK && !litryn_authored_handle_equal(rebound, new_owner))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return status;
}

/* Sign-independent width relation. The caller has already validated the exact
 * transition; this also bounds every local subtraction before performing it. */
static bool presentation_extent(size_t old_extent, size_t new_extent, litryn_text_change change)
{
    return change.old_length <= old_extent &&
           change.new_length <= SIZE_MAX - (old_extent - change.old_length) &&
           old_extent - change.old_length + change.new_length == new_extent;
}

static litryn_result presentation_body(const litryn_authored_result *result,
                                       litryn_authored_handle *body, litryn_authored_origin *whole,
                                       litryn_authored_presentation_measurement *m)
{
    const litryn_authored_handle root = litryn_authored_result_root(result);
    litryn_authored_reference reference;
    litryn_authored_node_info info;
    ++m->body_queries;
    litryn_result status = litryn_authored_result_reference(result, root, 0, &reference);
    if (status != LITRYN_OK || reference.kind != LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *body = reference.target;
    ++m->body_queries;
    status = litryn_authored_result_node(result, *body, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        ++m->body_queries;
        status = litryn_authored_result_origin(result, *body, i, whole);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (whole->role == LITRYN_AUTHORED_ORIGIN_WHOLE && whole->source_entry == 0)
        {
            return LITRYN_OK;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result presentation_unchanged(const litryn_text_transition *transition,
                                            litryn_authored_origin old,
                                            litryn_authored_origin current, bool *out_safe)
{
    if (old.start > transition->old_length || old.length > transition->old_length - old.start ||
        current.start > transition->new_length ||
        current.length > transition->new_length - current.start || old.length != current.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (old.length == 0)
    {
        *out_safe = false; /* No invented affinity for a zero-width neighbor. */
        return LITRYN_OK;
    }
    size_t mapped;
    const litryn_result status =
        litryn_text_transition_map_old(transition, old.start, old.length, &mapped);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (mapped != current.start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_safe = true;
    return LITRYN_OK;
}

/* Re-read exact bounded slots and their immediate complement from both immutable
 * results. No source-offset search and no assumption about invisible owners. */
bool litryn_authored_presentation_region_valid(const litryn_authored_result *old_result,
                                               const litryn_authored_result *new_result,
                                               const litryn_authored_presentation_facts *f,
                                               size_t *out_queries)
{
    if (f == NULL ||
        !((f->old_count == 1 && (f->new_count == 1 || f->new_count == 2)) ||
          (f->old_count == 2 && f->new_count == 1)) ||
        f->owner_index >= f->owner_count || f->old_count > f->owner_count - f->owner_index ||
        f->owner_count - f->old_count > SIZE_MAX - f->new_count ||
        f->has_suffix != (f->owner_index + f->old_count < f->owner_count) ||
        f->route != LITRYN_AUTHORED_PARAGRAPH_BREAK_NONE)
    {
        return false;
    }
    if (out_queries != NULL)
    {
        *out_queries = 0;
    }
    const litryn_authored_result *results[] = {old_result, new_result};
    const litryn_authored_handle bodies[] = {f->old_body_owner, f->new_body_owner};
    const litryn_authored_origin origins[] = {f->old_body, f->new_body};
    const size_t counts[] = {f->old_count, f->new_count};
    const size_t totals[] = {f->owner_count, f->owner_count - f->old_count + f->new_count};
    const litryn_authored_presentation_owner old_owners[] = {{.owner = f->old_owner,
                                                              .locator = f->old_locator,
                                                              .envelope = f->old_envelope,
                                                              .gap = f->old_gap},
                                                             f->second_old};
    const litryn_authored_presentation_owner *owners[] = {old_owners, f->replacement};
    litryn_authored_presentation_measurement work = {0};
    size_t ends[2] = {0};
    for (size_t side = 0; side < 2; ++side)
    {
        litryn_authored_handle body;
        litryn_authored_origin origin;
        litryn_authored_node_info info;
        ++work.owner_queries;
        if (presentation_body(results[side], &body, &origin, &work) != LITRYN_OK ||
            !litryn_authored_handle_equal(body, bodies[side]) ||
            origin.start != origins[side].start || origin.length != origins[side].length ||
            litryn_authored_result_node(results[side], body, &info) != LITRYN_OK ||
            info.child_count != totals[side])
        {
            return false;
        }
        size_t previous_end = origin.start;
        if (f->owner_index != 0)
        {
            litryn_authored_handle previous;
            litryn_authored_kind kind;
            if (presentation_owner(results[side], body, f->owner_index - 1, &previous, &origin,
                                   &kind, &work) != LITRYN_OK)
            {
                return false;
            }
            previous_end = origin.start + origin.length;
        }
        for (size_t i = 0; i < counts[side]; ++i)
        {
            const litryn_authored_presentation_owner expected = owners[side][i];
            litryn_authored_handle owner;
            litryn_authored_handle rebound;
            litryn_authored_kind kind;
            litryn_authored_locator locator;
            work.locator_queries += side == 0 ? 2u : 1u;
            if (presentation_owner(results[side], body, f->owner_index + i, &owner, &origin, &kind,
                                   &work) != LITRYN_OK ||
                kind != LITRYN_AUTHORED_PARAGRAPH ||
                !litryn_authored_handle_equal(owner, expected.owner) ||
                origin.source_entry != expected.envelope.source_entry ||
                origin.start != expected.envelope.start ||
                origin.length != expected.envelope.length || origin.start < previous_end ||
                origin.start - previous_end != expected.gap ||
                litryn_authored_locator_from_handle(results[side], owner, &locator) != LITRYN_OK ||
                locator.domain != expected.locator.domain ||
                locator.token != expected.locator.token ||
                (side == 0 &&
                 litryn_authored_locator_to_handle(new_result, locator, &rebound) == LITRYN_OK))
            {
                return false;
            }
            previous_end = origin.start + origin.length;
        }
        ends[side] = previous_end;
        if (!f->has_suffix)
        {
            const size_t trailing = side ? f->new_trailing_gap : f->old_trailing_gap;
            if (origins[side].start + origins[side].length < previous_end ||
                origins[side].start + origins[side].length - previous_end != trailing)
            {
                return false;
            }
        }
    }
    for (size_t edge = 0; edge < 2; ++edge)
    {
        if (edge == 0 ? f->owner_index == 0 : !f->has_suffix)
        {
            continue;
        }
        litryn_authored_origin origin[2];
        litryn_authored_handle owner[2];
        litryn_authored_handle rebound;
        litryn_authored_kind kind;
        litryn_authored_locator locator;
        for (size_t side = 0; side < 2; ++side)
        {
            if (presentation_owner(results[side], bodies[side],
                                   edge ? f->owner_index + counts[side] : f->owner_index - 1,
                                   &owner[side], &origin[side], &kind, &work) != LITRYN_OK)
            {
                return false;
            }
        }
        work.locator_queries += 2;
        if (litryn_authored_locator_from_handle(old_result, owner[0], &locator) != LITRYN_OK ||
            litryn_authored_locator_to_handle(new_result, locator, &rebound) != LITRYN_OK ||
            !litryn_authored_handle_equal(rebound, owner[1]) ||
            origin[0].length != origin[1].length ||
            (edge ? !presentation_extent(origin[0].start, origin[1].start, f->change)
                  : origin[0].start != origin[1].start))
        {
            return false;
        }
        if (edge && (origin[0].start < ends[0] || origin[1].start < ends[1] ||
                     origin[0].start - ends[0] != f->old_suffix_gap ||
                     origin[1].start - ends[1] != f->new_suffix_gap))
        {
            return false;
        }
    }
    if (out_queries != NULL)
    {
        *out_queries = work.owner_queries + work.body_queries + work.locator_queries;
    }
    return f->replacement[0].envelope.start == f->old_envelope.start &&
           f->replacement[0].gap == f->old_gap && f->change.old_start >= f->old_envelope.start &&
           f->change.old_start <= ends[0] &&
           f->change.old_length <= ends[0] - f->change.old_start &&
           presentation_extent(ends[0], ends[1], f->change) &&
           (f->has_suffix ? f->old_suffix_gap == f->new_suffix_gap
                          : f->old_trailing_gap == f->new_trailing_gap);
}

litryn_result litryn_authored_update_plan_certify_presentation(
    const litryn_authored_update_plan *plan, const litryn_authored_text_edit_plan *edit_plan,
    litryn_authored_presentation_certificate **out_certificate,
    litryn_authored_presentation_measurement *out_measurement)
{
    if (plan == NULL || !plan->published || out_certificate == NULL || out_measurement == NULL ||
        plan->published_result == NULL || plan->published_sidecar == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_sidecar *new_sidecar = plan->published_sidecar;
    if (new_sidecar->result_identity != plan->published_result ||
        new_sidecar->publication != plan->syntax->publication ||
        new_sidecar->source.revision != litryn_source_revision(plan->source) ||
        new_sidecar->source.length != litryn_source_length(plan->source))
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_authored_presentation_measurement m = {.disposition =
                                                      LITRYN_AUTHORED_PRESENTATION_NOT_CERTIFIED,
                                                  .reason = LITRYN_AUTHORED_PRESENTATION_COMMAND};
    bool wrapper = false;
    litryn_authored_wrapper_proof wrapper_proof = {0};
    litryn_result wrapper_status = litryn_authored_text_edit_plan_wrapper_proof(
        edit_plan, plan->old_result, plan->source, plan->transition, &wrapper, &wrapper_proof,
        &m.payload_bytes_inspected, &m.payload_spans_visited);
    if (wrapper_status != LITRYN_OK)
    {
        return wrapper_status;
    }
    if (wrapper && (wrapper_proof.syntax_identity != plan->old_sidecar->syntax_identity ||
                    wrapper_proof.publication != plan->old_sidecar->publication))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool replacement = false;
    litryn_authored_replacement_proof replacement_proof = {0};
    size_t replacement_bytes = 0;
    size_t replacement_spans = 0;
    litryn_result replacement_status = litryn_authored_text_edit_plan_replacement_proof(
        edit_plan, plan->old_result, plan->source, plan->transition, &replacement,
        &replacement_proof, &replacement_bytes, &replacement_spans);
    if (replacement_status != LITRYN_OK)
    {
        return replacement_status;
    }
    if (replacement)
    {
        if (replacement_proof.syntax_identity != plan->old_sidecar->syntax_identity ||
            replacement_proof.publication != plan->old_sidecar->publication)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        m.payload_bytes_inspected = replacement_bytes;
        m.payload_spans_visited = replacement_spans;
    }
    bool regional = false;
    litryn_authored_paragraph_region region = {0};
    size_t region_bytes = 0;
    size_t region_spans = 0;
    litryn_result region_status = litryn_authored_text_edit_plan_region_proof(
        edit_plan, plan->old_result, plan->source, plan->transition, &regional, &region,
        &region_bytes, &region_spans);
    if (region_status != LITRYN_OK)
    {
        return region_status;
    }
    if (regional && (region.syntax_identity != plan->old_sidecar->syntax_identity ||
                     region.publication != plan->old_sidecar->publication))
    {
        *out_measurement = m;
        return LITRYN_OK;
    }
    if (regional)
    {
        m.payload_bytes_inspected = region_bytes;
        m.payload_spans_visited = region_spans;
    }
    bool literal, deletion = false;
    litryn_result status = litryn_authored_text_edit_plan_literal_proof(
        edit_plan, plan->old_result, plan->source, plan->transition, &literal);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_paragraph_break_route route = LITRYN_AUTHORED_PARAGRAPH_BREAK_NONE;
    litryn_authored_handle selected_paragraph = litryn_authored_handle_null();
    if (!literal && !wrapper && !replacement && !regional)
    {
        status = litryn_authored_text_edit_plan_paragraph_break_proof(
            edit_plan, plan->old_result, plan->source, plan->transition, &route,
            &selected_paragraph, &m.payload_bytes_inspected, &m.payload_spans_visited);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (route == LITRYN_AUTHORED_PARAGRAPH_BREAK_NONE)
        {
            status = litryn_authored_text_edit_plan_deletion_proof(
                edit_plan, plan->old_result, plan->source, plan->transition, &deletion,
                &selected_paragraph, &m.payload_bytes_inspected, &m.payload_spans_visited);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!deletion)
            {
                *out_measurement = m;
                return LITRYN_OK;
            }
        }
    }
    if (route != LITRYN_AUTHORED_PARAGRAPH_BREAK_NONE)
    {
        litryn_authored_node_info selected;
        ++m.owner_queries;
        status = litryn_authored_result_node(plan->old_result, selected_paragraph, &selected);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (route != LITRYN_AUTHORED_PARAGRAPH_BREAK_MIDDLE ||
            selected.kind != LITRYN_AUTHORED_PARAGRAPH)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const bool single = literal || deletion || wrapper || replacement;
    const size_t old_count = regional ? region.old_count : 1u;
    const size_t new_count = regional ? region.new_count : (single ? 1u : 2u);
    m.reason = LITRYN_AUTHORED_PRESENTATION_AUTHORED_FALLBACK;
    if (plan->measurement.reason != LITRYN_AUTHORED_UPDATE_LOCAL)
    {
        *out_measurement = m;
        return LITRYN_OK;
    }
    m.reason = LITRYN_AUTHORED_PRESENTATION_BODY;
    if (!litryn_authored_result_has_locators(plan->old_result) ||
        !litryn_authored_result_has_locators(plan->published_result))
    {
        *out_measurement = m;
        return LITRYN_OK;
    }
    m.reason = LITRYN_AUTHORED_PRESENTATION_REGION;
    if (plan->region_count != 1 || plan->regions[0].count != old_count ||
        plan->measurement.new_children != new_count)
    {
        *out_measurement = m;
        return LITRYN_OK;
    }
    m.reason = LITRYN_AUTHORED_PRESENTATION_TRANSITION;
    if (!wrapper && !replacement && !regional &&
        (plan->transition->count != 1 || (deletion ? plan->transition->changes[0].old_length == 0
                                                   : plan->transition->changes[0].new_length <=
                                                         plan->transition->changes[0].old_length)))
    {
        *out_measurement = m;
        return LITRYN_OK;
    }
    litryn_authored_presentation_facts facts = {
        .old_source = plan->old_sidecar->source,
        .new_source = new_sidecar->source,
        .contract = new_sidecar->contract,
        .old_publication = plan->old_sidecar->publication,
        .new_publication = new_sidecar->publication,
        .change = regional ? region.envelope
                           : (wrapper ? wrapper_proof.envelope : plan->transition->changes[0]),
        .wrapper = wrapper_proof,
        .replacement_proof = replacement_proof,
        .source_identity = (wrapper || replacement || deletion || regional) ? plan->source : NULL,
        .owner_index = plan->regions[0].first,
        .old_count = old_count,
        .new_count = new_count,
        .operation = regional      ? LITRYN_AUTHORED_PRESENTATION_PARAGRAPH_REGION
                     : replacement ? LITRYN_AUTHORED_PRESENTATION_REPLACE_LITERAL
                     : wrapper     ? LITRYN_AUTHORED_PRESENTATION_SET_WRAPPER
                     : literal     ? LITRYN_AUTHORED_PRESENTATION_INSERT_LITERAL
                                   : (deletion ? LITRYN_AUTHORED_PRESENTATION_DELETE
                                               : LITRYN_AUTHORED_PRESENTATION_PARAGRAPH_BREAK),
        .route = route};
    litryn_authored_handle old_body;
    litryn_authored_handle new_body;
    litryn_authored_node_info old_info;
    litryn_authored_node_info new_info;
    m.owner_queries += 2;
    status = presentation_body(plan->old_result, &old_body, &facts.old_body, &m);
    if (status == LITRYN_OK)
    {
        status = presentation_body(plan->published_result, &new_body, &facts.new_body, &m);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(plan->old_result, old_body, &old_info);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(plan->published_result, new_body, &new_info);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* LOCAL publication checks root ownership and preserves configuration owners.
     * Independently bound the operation to the source-backed root Content; there
     * is no wrapper delimiter or separately selected editable interior. */
    const size_t old_body_end = plan->old_sidecar->source.length;
    const size_t new_body_end = new_sidecar->source.length;
    if (facts.old_body.start > facts.old_source.length ||
        facts.old_body.length > facts.old_source.length - facts.old_body.start ||
        facts.new_body.start > facts.new_source.length ||
        facts.new_body.length > facts.new_source.length - facts.new_body.start ||
        facts.old_body.start != facts.new_body.start ||
        !presentation_extent(facts.old_body.length, facts.new_body.length, facts.change) ||
        facts.change.old_start > old_body_end ||
        facts.change.old_length > old_body_end - facts.change.old_start ||
        !presentation_extent(old_body_end, new_body_end, facts.change))
    {
        m.reason = LITRYN_AUTHORED_PRESENTATION_BODY;
        *out_measurement = m;
        return LITRYN_OK;
    }
    if (facts.old_body.start != 0 || facts.new_body.start != 0 ||
        facts.old_body.length != old_body_end || facts.new_body.length != new_body_end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (old_info.kind != LITRYN_AUTHORED_CONTENT || new_info.kind != LITRYN_AUTHORED_CONTENT ||
        facts.owner_index >= old_info.child_count ||
        old_count > old_info.child_count - facts.owner_index ||
        old_info.child_count - old_count > SIZE_MAX - new_count ||
        old_info.child_count - old_count + new_count != new_info.child_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    facts.owner_count = old_info.child_count;
    facts.old_body_owner = old_body;
    facts.new_body_owner = new_body;
    litryn_authored_kind old_kind = LITRYN_AUTHORED_DOCUMENT;
    litryn_authored_kind new_kind = LITRYN_AUTHORED_DOCUMENT;
    status = presentation_owner(plan->old_result, old_body, facts.owner_index, &facts.old_owner,
                                &facts.old_envelope, &old_kind, &m);
    if (status != LITRYN_OK)
    {
        return status;
    }
    m.reason = LITRYN_AUTHORED_PRESENTATION_REGION;
    if (old_kind != LITRYN_AUTHORED_PARAGRAPH)
    {
        *out_measurement = m;
        return LITRYN_OK;
    }
    if (wrapper && (facts.old_envelope.source_entry != wrapper_proof.paragraph.source_entry ||
                    facts.old_envelope.start != wrapper_proof.paragraph.start ||
                    facts.old_envelope.length != wrapper_proof.paragraph.length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (replacement)
    {
        if (!litryn_authored_handle_equal(replacement_proof.body, old_body) ||
            replacement_proof.body_origin.start != facts.old_body.start ||
            replacement_proof.body_origin.length != facts.old_body.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (replacement_proof.paragraph.start != facts.old_envelope.start ||
            replacement_proof.paragraph.length != facts.old_envelope.length)
        {
            *out_measurement = m;
            return LITRYN_OK;
        }
        /* Bound ownership verification to the affected Paragraph. Never search
         * the document for a matching owner or relabel canonical regions. */
        litryn_authored_node_info owner;
        ++m.owner_queries;
        status = litryn_authored_result_node(plan->old_result, facts.old_owner, &owner);
        if (status != LITRYN_OK)
        {
            return status;
        }
        bool direct = false;
        for (size_t i = 0; i < owner.child_count; ++i)
        {
            litryn_authored_handle child;
            ++m.owner_queries;
            status = litryn_authored_result_child(plan->old_result, facts.old_owner, i, &child);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (litryn_authored_handle_equal(child, replacement_proof.text))
            {
                direct = true;
                break;
            }
        }
        if (!direct)
        {
            *out_measurement = m;
            return LITRYN_OK;
        }
    }
    if (!literal && !wrapper && !replacement && !regional &&
        !litryn_authored_handle_equal(selected_paragraph, facts.old_owner))
    {
        *out_measurement = m;
        return LITRYN_OK;
    }
    if (facts.old_envelope.start > old_body_end ||
        facts.old_envelope.length > old_body_end - facts.old_envelope.start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t old_end = facts.old_envelope.start + facts.old_envelope.length;
    if (regional)
    {
        if (!litryn_authored_handle_equal(region.owners[0], facts.old_owner))
        {
            *out_measurement = m;
            return LITRYN_OK;
        }
        if (old_count == 2)
        {
            litryn_authored_presentation_owner *second = &facts.second_old;
            status = presentation_owner(plan->old_result, old_body, facts.owner_index + 1,
                                        &second->owner, &second->envelope, &old_kind, &m);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (old_kind != LITRYN_AUTHORED_PARAGRAPH ||
                !litryn_authored_handle_equal(region.owners[1], second->owner) ||
                second->envelope.start < old_end || second->envelope.start > old_body_end ||
                second->envelope.length > old_body_end - second->envelope.start)
            {
                *out_measurement = m;
                return LITRYN_OK;
            }
            second->gap = second->envelope.start - old_end;
            old_end = second->envelope.start + second->envelope.length;
            ++m.locator_queries;
            status = litryn_authored_locator_from_handle(plan->old_result, second->owner,
                                                         &second->locator);
            if (status != LITRYN_OK)
            {
                return status;
            }
            litryn_authored_handle retired;
            ++m.locator_queries;
            if (litryn_authored_locator_to_handle(plan->published_result, second->locator,
                                                  &retired) == LITRYN_OK)
            {
                *out_measurement = m;
                return LITRYN_OK;
            }
        }
    }
    for (size_t i = 0; i < new_count; ++i)
    {
        litryn_authored_presentation_owner *owner = &facts.replacement[i];
        status = presentation_owner(plan->published_result, new_body, facts.owner_index + i,
                                    &owner->owner, &owner->envelope, &new_kind, &m);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if ((single || regional) && new_kind != LITRYN_AUTHORED_PARAGRAPH)
        {
            *out_measurement = m;
            return LITRYN_OK;
        }
        if (owner->envelope.start > new_body_end ||
            owner->envelope.length > new_body_end - owner->envelope.start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const litryn_authored_origin first_envelope = facts.replacement[0].envelope;
    m.reason = LITRYN_AUTHORED_PRESENTATION_PLACEMENT;
    if (single &&
        (first_envelope.start != facts.old_envelope.start ||
         !presentation_extent(facts.old_envelope.length, first_envelope.length, facts.change) ||
         !presentation_extent(facts.old_source.length, facts.new_source.length, facts.change) ||
         facts.change.old_start < facts.old_envelope.start ||
         facts.change.old_start - facts.old_envelope.start > facts.old_envelope.length ||
         facts.change.old_length >
             facts.old_envelope.length - (facts.change.old_start - facts.old_envelope.start) ||
         facts.change.old_start < first_envelope.start ||
         facts.change.old_start - first_envelope.start > first_envelope.length ||
         facts.change.new_length >
             first_envelope.length - (facts.change.old_start - first_envelope.start)))
    {
        *out_measurement = m;
        return LITRYN_OK;
    }
    size_t old_previous_end = facts.old_body.start;
    size_t new_previous_end = facts.new_body.start;
    litryn_authored_origin old_boundary;
    litryn_authored_origin new_boundary;
    if (facts.owner_index != 0)
    {
        status = presentation_boundary(plan, old_body, new_body, facts.owner_index - 1,
                                       facts.owner_index - 1, &old_boundary, &new_boundary, &m);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (deletion || wrapper || regional)
        {
            bool safe;
            status = presentation_unchanged(plan->transition, old_boundary, new_boundary, &safe);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!safe)
            {
                *out_measurement = m;
                return LITRYN_OK;
            }
        }
        if (old_boundary.start != new_boundary.start ||
            old_boundary.length != new_boundary.length ||
            old_boundary.start > facts.old_envelope.start ||
            old_boundary.length > facts.old_envelope.start - old_boundary.start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        old_previous_end = old_boundary.start + old_boundary.length;
        new_previous_end = new_boundary.start + new_boundary.length;
    }
    facts.old_gap = facts.old_envelope.start - old_previous_end;
    size_t new_end = new_previous_end;
    for (size_t i = 0; i < new_count; ++i)
    {
        litryn_authored_presentation_owner *owner = &facts.replacement[i];
        if (owner->envelope.start < new_end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        owner->gap = owner->envelope.start - new_end;
        new_end = owner->envelope.start + owner->envelope.length;
    }
    facts.has_suffix = facts.owner_index + old_count < facts.owner_count;
    size_t old_region_end = old_body_end;
    size_t new_region_end = new_body_end;
    if (facts.has_suffix)
    {
        status =
            presentation_boundary(plan, old_body, new_body, facts.owner_index + old_count,
                                  facts.owner_index + new_count, &old_boundary, &new_boundary, &m);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (deletion || wrapper || regional)
        {
            bool safe;
            status = presentation_unchanged(plan->transition, old_boundary, new_boundary, &safe);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!safe)
            {
                *out_measurement = m;
                return LITRYN_OK;
            }
        }
        if (old_boundary.start < old_end || new_boundary.start < new_end ||
            !presentation_extent(old_boundary.start, new_boundary.start, facts.change) ||
            old_boundary.length != new_boundary.length ||
            old_boundary.start > facts.old_source.length ||
            old_boundary.length > facts.old_source.length - old_boundary.start ||
            new_boundary.start > facts.new_source.length ||
            new_boundary.length > facts.new_source.length - new_boundary.start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        facts.old_suffix_gap = old_boundary.start - old_end;
        facts.new_suffix_gap = new_boundary.start - new_end;
        old_region_end = old_boundary.start;
        new_region_end = new_boundary.start;
    }
    else
    {
        facts.old_trailing_gap = facts.old_body.start + facts.old_body.length - old_end;
        facts.new_trailing_gap = facts.new_body.start + facts.new_body.length - new_end;
    }
    /* Regional spelling must stay wholly in the consumed Paragraph envelope(s),
     * including only their internal separator. Exterior gaps remain exact. */
    if (regional &&
        (facts.change.old_start < facts.old_envelope.start || facts.change.old_start > old_end ||
         facts.change.old_length > old_end - facts.change.old_start ||
         first_envelope.start != facts.old_envelope.start ||
         !presentation_extent(old_end, new_end, facts.change) ||
         facts.replacement[0].gap != facts.old_gap ||
         (facts.has_suffix ? facts.old_suffix_gap != facts.new_suffix_gap
                           : facts.old_trailing_gap != facts.new_trailing_gap)))
    {
        *out_measurement = m;
        return LITRYN_OK;
    }
    /* The command may replace a boundary separator outside the old owner's
     * envelope. Certify its entire footprint between unchanged boundary owners;
     * do not recognize separator/wrapper spelling or infer route from bytes. */
    if (facts.change.old_start < old_previous_end || facts.change.old_start > old_region_end ||
        facts.change.old_length > old_region_end - facts.change.old_start ||
        !presentation_extent(old_region_end, new_region_end, facts.change))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    ++m.locator_queries;
    status =
        litryn_authored_locator_from_handle(plan->old_result, facts.old_owner, &facts.old_locator);
    for (size_t i = 0; status == LITRYN_OK && i < new_count; ++i)
    {
        ++m.locator_queries;
        status = litryn_authored_locator_from_handle(
            plan->published_result, facts.replacement[i].owner, &facts.replacement[i].locator);
        if (status == LITRYN_OK && facts.old_locator.domain != facts.replacement[i].locator.domain)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (single || regional)
    {
        litryn_authored_handle retired;
        ++m.locator_queries;
        if (litryn_authored_locator_to_handle(plan->published_result, facts.old_locator,
                                              &retired) == LITRYN_OK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    litryn_authored_presentation_certificate *certificate = NULL;
    status =
        litryn_allocate(plan->old_result->allocator, sizeof(*certificate),
                        alignof(litryn_authored_presentation_certificate), (void **)&certificate);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *certificate =
        (litryn_authored_presentation_certificate){.allocator = plan->old_result->allocator,
                                                   .old_result = plan->old_result,
                                                   .new_result = plan->published_result,
                                                   .facts = facts};
    m.disposition = LITRYN_AUTHORED_PRESENTATION_CERTIFIED;
    m.reason = LITRYN_AUTHORED_PRESENTATION_NONE;
    m.allocation_calls = 1;
    m.allocated_bytes = sizeof(*certificate);
    *out_certificate = certificate;
    *out_measurement = m;
    return LITRYN_OK;
}

void litryn_authored_presentation_certificate_destroy(
    litryn_authored_presentation_certificate *certificate)
{
    if (certificate != NULL)
    {
        litryn_deallocate(certificate->allocator, certificate, sizeof(*certificate),
                          alignof(litryn_authored_presentation_certificate));
    }
}

litryn_result litryn_authored_presentation_certificate_read(
    const litryn_authored_presentation_certificate *certificate,
    const litryn_authored_result *old_result, const litryn_authored_result *new_result,
    litryn_source_id source_id, litryn_authored_presentation_facts *out_facts)
{
    if (certificate == NULL || out_facts == NULL || certificate->old_result != old_result ||
        certificate->new_result != new_result ||
        !litryn_source_id_equal(source_id, certificate->facts.old_source.id) ||
        !litryn_source_id_equal(source_id, certificate->facts.new_source.id))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_source_entry old_source;
    litryn_authored_source_entry new_source;
    litryn_result status = litryn_authored_result_source(old_result, 0, &old_source);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_source(new_result, 0, &new_source);
    }
    if (status == LITRYN_OK && (!litryn_source_id_equal(old_source.id, source_id) ||
                                !litryn_source_id_equal(new_source.id, source_id) ||
                                old_source.revision != certificate->facts.old_source.revision ||
                                new_source.revision != certificate->facts.new_source.revision ||
                                old_source.length != certificate->facts.old_source.length ||
                                new_source.length != certificate->facts.new_source.length ||
                                certificate->facts.contract != LITRYN_AUTHORED_CONTRACT_VERSION))
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        litryn_authored_handle body;
        litryn_authored_origin origin;
        litryn_authored_presentation_measurement checked = {0};
        const litryn_authored_result *results[] = {old_result, new_result};
        const litryn_authored_origin expected[] = {certificate->facts.old_body,
                                                   certificate->facts.new_body};
        for (size_t i = 0; i < 2; ++i)
        {
            status = presentation_body(results[i], &body, &origin, &checked);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (origin.start != expected[i].start || origin.length != expected[i].length ||
                origin.source_entry != expected[i].source_entry)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        *out_facts = certificate->facts;
    }
    return status;
}

litryn_result
litryn_authored_presentation_test_region(litryn_authored_presentation_certificate *certificate,
                                         size_t field)
{
    if (certificate == NULL ||
        certificate->facts.operation != LITRYN_AUTHORED_PRESENTATION_PARAGRAPH_REGION)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_presentation_facts *f = &certificate->facts;
    switch (field)
    {
        case 0:
            f->old_owner.index ^= UINT32_MAX;
            break;
        case 1:
            f->old_count ^= 4u;
            break;
        case 2:
            f->owner_index ^= 1u;
            break;
        case 3:
        {
            litryn_authored_handle actual;
            litryn_authored_handle skipped;
            if (f->old_count != 2 ||
                litryn_authored_result_child(certificate->old_result, f->old_body_owner,
                                             f->owner_index + 1, &actual) != LITRYN_OK ||
                litryn_authored_result_child(certificate->old_result, f->old_body_owner,
                                             f->owner_index + 2, &skipped) != LITRYN_OK)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            f->second_old.owner =
                litryn_authored_handle_equal(f->second_old.owner, actual) ? skipped : actual;
            break;
        }
        case 4:
            f->change.old_length ^= 1u;
            break;
        case 5:
            f->new_body_owner.index ^= UINT32_MAX;
            break;
        case 6:
            f->replacement[0].owner.index ^= UINT32_MAX;
            break;
        case 7:
            f->new_count ^= 4u;
            break;
        case 8:
            f->replacement[0].locator.token ^= 1u;
            break;
        case 9:
        {
            const litryn_authored_presentation_owner first = f->replacement[0];
            f->replacement[0] = f->replacement[1];
            f->replacement[1] = first;
            break;
        }
        case 10:
        {
            litryn_authored_handle actual;
            litryn_authored_handle marker;
            if (litryn_authored_result_child(certificate->new_result, f->new_body_owner,
                                             f->owner_index, &actual) != LITRYN_OK ||
                litryn_authored_result_child(certificate->new_result, f->new_body_owner,
                                             f->owner_index + f->new_count + 1,
                                             &marker) != LITRYN_OK)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            f->replacement[0].owner =
                litryn_authored_handle_equal(f->replacement[0].owner, actual) ? marker : actual;
            break;
        }
        default:
            return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

litryn_result
litryn_authored_presentation_test_body(litryn_authored_presentation_certificate *certificate,
                                       bool restore)
{
    if (certificate == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t *start = &certificate->facts.new_body.start;
    if (restore ? *start == 0 : *start == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (restore)
    {
        --*start;
    }
    else
    {
        ++*start;
    }
    return LITRYN_OK;
}

litryn_result
litryn_authored_presentation_test_gap(litryn_authored_presentation_certificate *certificate,
                                      bool restore)
{
    if (certificate == NULL || certificate->facts.new_count > 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t *gap = certificate->facts.new_count == 0
                      ? &certificate->facts.old_gap
                      : &certificate->facts.replacement[certificate->facts.new_count - 1].gap;
    if (restore ? *gap == 0 : *gap == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (restore)
    {
        --*gap;
    }
    else
    {
        ++*gap;
    }
    return LITRYN_OK;
}

litryn_result
litryn_authored_presentation_test_deletion(litryn_authored_presentation_certificate *certificate,
                                           size_t field)
{
    if (certificate == NULL || certificate->facts.operation != LITRYN_AUTHORED_PRESENTATION_DELETE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_presentation_facts *f = &certificate->facts;
    switch (field)
    {
        case 0:
            f->old_count ^= 1u;
            break;
        case 1:
            f->new_count ^= 1u;
            break;
        case 2:
            f->owner_count ^= 1u;
            break;
        case 3:
            f->old_locator.token ^= 1u;
            break;
        case 4:
            f->replacement[0].locator.token ^= 1u;
            break;
        case 5:
            f->replacement[0].envelope.length ^= 1u;
            break;
        default:
            return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

litryn_result
litryn_authored_presentation_test_replacement(litryn_authored_presentation_certificate *certificate,
                                              size_t field)
{
    if (certificate == NULL ||
        certificate->facts.operation != LITRYN_AUTHORED_PRESENTATION_REPLACE_LITERAL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_presentation_facts *f = &certificate->facts;
    litryn_authored_replacement_proof *p = &f->replacement_proof;
    switch (field)
    {
        case 0:
            p->selection.start ^= 1u;
            break;
        case 1:
            p->selection.length ^= 1u;
            break;
        case 2:
            p->change.old_start ^= 1u;
            break;
        case 3:
            p->change.old_length ^= 1u;
            break;
        case 4:
            p->change.new_length ^= 1u;
            break;
        case 5:
            p->post.start ^= 1u;
            break;
        case 6:
            p->post.length ^= 1u;
            break;
        case 7:
            p->post.revision ^= 1u;
            break;
        case 8:
            p->publication ^= 1u;
            break;
        case 9:
            p->text.index ^= 1u;
            break;
        case 10:
            p->body.index ^= 1u;
            break;
        case 11:
            p->paragraph.start ^= 1u;
            break;
        case 12:
            p->body_origin.length ^= 1u;
            break;
        case 13:
            f->old_count ^= 1u;
            break;
        case 14:
            f->new_count ^= 1u;
            break;
        case 15:
            f->old_owner.index ^= 1u;
            break;
        case 16:
            f->new_source.length ^= 1u;
            break;
        case 17:
            p->literal.start ^= 1u;
            break;
        default:
            return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

litryn_result
litryn_authored_presentation_test_wrapper(litryn_authored_presentation_certificate *certificate,
                                          size_t field)
{
    if (certificate == NULL ||
        certificate->facts.operation != LITRYN_AUTHORED_PRESENTATION_SET_WRAPPER)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_presentation_facts *f = &certificate->facts;
    switch (field)
    {
        case 0:
            f->wrapper.changes[1].old_start ^= 1u;
            break;
        case 1:
            f->wrapper.changes[0].new_length ^= 1u;
            break;
        case 2:
            f->wrapper.payload_length ^= 1u;
            break;
        case 3:
            f->wrapper.post.start ^= 1u;
            break;
        case 4:
            f->wrapper.post.length ^= 1u;
            break;
        case 5:
            f->wrapper.paragraph.start ^= 1u;
            break;
        case 6:
            f->wrapper.text.index ^= 1u;
            break;
        case 7:
            f->old_count ^= 1u;
            break;
        case 8:
            f->new_count ^= 1u;
            break;
        case 9:
            f->wrapper.envelope.old_length ^= 1u;
            break;
        case 10:
            f->wrapper.publication ^= 1u;
            break;
        case 11:
            f->wrapper.payload[0] ^= 1u;
            break;
        case 12: /* Equal-width Strong/Strike substitution, or invalid Emphasis kind. */
            f->wrapper.kind = (litryn_authored_wrapper_kind)((unsigned)f->wrapper.kind ^ 2u);
            break;
        case 13:
            f->wrapper.opening[0] ^= 1u;
            break;
        case 14:
            f->wrapper.kind = (litryn_authored_wrapper_kind)((unsigned)f->wrapper.kind ^ 4u);
            break;
        default:
            return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_update_with_presentation(
    const litryn_authored_result *old_result, const litryn_authored_sidecar *old_sidecar,
    const litryn_source *source, const litryn_syntax_tree *syntax, litryn_source_id source_id,
    const litryn_text_transition *transition, const litryn_syntax_evidence *evidence,
    const litryn_authored_text_edit_plan *edit_plan, litryn_authored_result **out_result,
    litryn_authored_sidecar **out_sidecar,
    litryn_authored_presentation_certificate **out_certificate,
    litryn_authored_update_measurement *out_update,
    litryn_authored_presentation_measurement *out_presentation)
{
    if (out_result == NULL || out_sidecar == NULL || out_certificate == NULL ||
        out_update == NULL || out_presentation == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_update_plan *plan = NULL;
    litryn_authored_result *result = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_authored_presentation_certificate *certificate = NULL;
    litryn_authored_presentation_measurement presentation;
    litryn_result status = litryn_authored_update_plan_create(
        old_result, old_sidecar, source, syntax, source_id, transition, evidence, &plan);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_update_plan_lower(plan);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_authored_update_plan_publish(plan, &result, &sidecar);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_authored_update_plan_certify_presentation(plan, edit_plan, &certificate,
                                                                  &presentation);
    }
    if (status == LITRYN_OK)
    {
        *out_update = litryn_authored_update_plan_measure(plan);
        *out_presentation = presentation;
        *out_result = result;
        *out_sidecar = sidecar;
        *out_certificate = certificate;
    }
    else
    {
        litryn_authored_presentation_certificate_destroy(certificate);
        litryn_authored_sidecar_destroy(sidecar);
        litryn_authored_result_destroy(result);
    }
    litryn_authored_update_plan_destroy(plan);
    return status;
}
