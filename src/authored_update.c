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
    /* The splices of the update that made the result (litryn_authored_update_measurement):
     * litryn_authored_body_span. */
    litryn_vector body_spans;
};

void litryn_authored_sidecar_destroy(litryn_authored_sidecar *sidecar)
{
    if (sidecar != NULL)
    {
        litryn_vector_destroy(&sidecar->body_spans);
        litryn_deallocate(sidecar->allocator, sidecar, sizeof(*sidecar),
                          alignof(litryn_authored_sidecar));
    }
}

void litryn_authored_sidecar_follow(litryn_authored_sidecar *sidecar,
                                    const litryn_authored_result *result)
{
    if (sidecar != NULL)
    {
        sidecar->result_identity = result;
    }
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

static litryn_result state_splices(const litryn_authored_update_plan *plan, litryn_vector *out);

/* The result and its sidecar, which states the splices of `spliced`, the plan that made it by
 * them (NULL: none did). */
static litryn_result finish_pair(litryn_allocator allocator, const litryn_syntax_tree *syntax,
                                 litryn_authored_result *result,
                                 const litryn_authored_update_plan *spliced,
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
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&sidecar->body_spans, allocator, sizeof(litryn_authored_body_span),
                               alignof(litryn_authored_body_span));
    }
    if (status == LITRYN_OK && spliced != NULL)
    {
        status = state_splices(spliced, &sidecar->body_spans);
    }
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
    if (litryn_authored_reuse_eligible(flat))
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
        status = finish_pair(allocator, syntax, result, NULL, out_result, out_sidecar, m);
    }
    if (status != LITRYN_OK)
    {
        litryn_authored_result_destroy(result);
    }
    return status;
}

/* One run of the owner's children that the edit made, [record_first, record_end) of its syntax,
 * and the children [first, first + count) of the old Content node over the same text: every one
 * that starts in the old bytes [old_start, old_end). */
typedef struct update_span
{
    size_t record_first, record_end;
    size_t old_start, old_end;
    size_t change_first, change_count;
    size_t first, count;
    litryn_authored_result *fragment; /* The lowering of the new ones, */
    size_t made_first, made;          /* and which of its children replace the old. */
    litryn_vector taken; /* litryn_authored_taken: what that takes over from the old result. */
} update_span;

struct litryn_authored_update_plan
{
    const litryn_authored_result *old_result;
    const litryn_authored_sidecar *old_sidecar;
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    litryn_source_id source_id;
    const litryn_text_transition *transition;
    const litryn_syntax_evidence *evidence;
    litryn_authored_result *rebuilt;
    const litryn_authored_result *published_result;
    const litryn_authored_sidecar *published_sidecar;
    bool lowered, published;
    /* The Content node whose children the edit changed, and its record in the new syntax (the
     * source's, 0, for the document's own): the edit lies between its delimiters. */
    litryn_authored_handle content;
    size_t children, owner;
    litryn_vector spans; /* update_span, in order and apart. */
    /* Where it is `text`, that of the story at root child `story`, or stands in its item
     * `text_item`. */
    bool in_text, is_text;
    size_t story, text_item;
    litryn_authored_handle text;
    litryn_authored_update_measurement measurement;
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

static void destroy_fragments(litryn_authored_update_plan *plan)
{
    for (size_t k = 0; k < plan->spans.length; ++k)
    {
        update_span *span = (update_span *)plan->spans.data + k;
        litryn_authored_result_destroy(span->fragment);
        litryn_vector_destroy(&span->taken);
        span->fragment = NULL;
        span->taken = (litryn_vector){0};
    }
}

void litryn_authored_update_plan_destroy(litryn_authored_update_plan *plan)
{
    if (plan != NULL)
    {
        const litryn_allocator allocator = plan->old_result->allocator;
        destroy_fragments(plan);
        litryn_authored_result_destroy(plan->rebuilt);
        litryn_vector_destroy(&plan->spans);
        litryn_deallocate(allocator, plan, sizeof(*plan), alignof(litryn_authored_update_plan));
    }
}

litryn_authored_update_measurement
litryn_authored_update_plan_measure(const litryn_authored_update_plan *plan)
{
    return plan == NULL ? (litryn_authored_update_measurement){0} : plan->measurement;
}

/* Whether the document's child `index` is a `\story` or a `\paginate` whose text is `text`. Its
 * name precedes the edit, at the same bytes in the new source. */
static bool is_story(const litryn_authored_result *old_result, const litryn_source *source,
                     litryn_authored_handle document_content, size_t index,
                     litryn_authored_handle text)
{
    litryn_authored_handle child;
    litryn_authored_node_info info;
    litryn_authored_construct_info construct;
    size_t segments;
    litryn_authored_origin origin;
    char name[8];
    if (litryn_authored_result_child(old_result, document_content, index, &child) != LITRYN_OK ||
        litryn_authored_result_node(old_result, child, &info) != LITRYN_OK ||
        info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
        litryn_authored_result_construct(old_result, child, &construct) != LITRYN_OK ||
        !construct.has_name ||
        litryn_authored_result_name_segment_count(old_result, construct.name, &segments) !=
            LITRYN_OK ||
        segments != 1 ||
        litryn_authored_result_name_segment(old_result, construct.name, 0, &origin) != LITRYN_OK ||
        (origin.length != 5 && origin.length != 8) ||
        litryn_source_copy(source, litryn_source_revision(source), origin.start, origin.length,
                           name) != LITRYN_OK ||
        (origin.length == 5 ? memcmp(name, "story", 5) : memcmp(name, "paginate", 8)) != 0)
    {
        return false;
    }
    bool found = false;
    for (size_t i = 0; !found && i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        found = litryn_authored_result_entry(old_result, child, i, &entry) == LITRYN_OK &&
                entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT &&
                litryn_authored_handle_equal(entry.target, text);
    }
    return found;
}

/* The child of the plan's owner before `entry`, one of them or the owner's end; 0 for none. */
static size_t child_before(const litryn_authored_update_plan *plan, size_t entry)
{
    const size_t depth = litryn_syntax_record_at(plan->syntax, plan->owner)->as.node.depth;
    const size_t before =
        litryn_blocks_find_previous_minimum(&plan->syntax->records, entry, depth + 2);
    return before == plan->owner ? 0 : before;
}

static size_t owner_end(const litryn_authored_update_plan *plan)
{
    return plan->owner + litryn_syntax_record_at(plan->syntax, plan->owner)->as.node.entries;
}

/* Whether a span may begin, or for `end` end, at `entry`: beside a child on lines of its own
 * (litryn_authored_region_edge), with a child of its own that is lowered apart from what stands
 * beside it in a paragraph (litryn_authored_run_edge), or where the owner's children do. */
static bool cut_stands(const litryn_authored_update_plan *plan, size_t entry, bool end)
{
    const size_t before = child_before(plan, entry);
    return before == 0 || entry == owner_end(plan) ||
           litryn_authored_region_edge(
               litryn_syntax_record_at(plan->syntax, before)->as.node.kind) ||
           litryn_authored_region_edge(
               litryn_syntax_record_at(plan->syntax, entry)->as.node.kind) ||
           litryn_authored_run_edge(plan->source, plan->syntax, end ? before : entry, true);
}

/* Span *k widened by the owner's child on one side, whose bytes the edit left as they were; a span
 * that stands there is joined with it, and is then *k. False where nothing stands there. */
static bool widen(litryn_authored_update_plan *plan, size_t *k, bool left)
{
    update_span *spans = plan->spans.data;
    update_span *span = &spans[*k];
    const size_t first = left ? *k - 1 : *k;
    if (left ? *k != 0 && spans[*k - 1].record_end == span->record_first
             : *k + 1 < plan->spans.length && spans[*k + 1].record_first == span->record_end)
    {
        spans[first].record_end = spans[first + 1].record_end;
        spans[first].old_end = spans[first + 1].old_end;
        spans[first].change_count += spans[first + 1].change_count;
        --plan->spans.length;
        memmove(&spans[first + 1], &spans[first + 2],
                (plan->spans.length - first - 1) * sizeof(*spans));
        ++plan->measurement.merged_regions;
        *k = first;
        return true;
    }
    const size_t child = left ? child_before(plan, span->record_first)
                         : span->record_end < owner_end(plan) ? span->record_end
                                                              : 0;
    if (child == 0)
    {
        return false;
    }
    const litryn_syntax_record *record = litryn_syntax_record_at(plan->syntax, child);
    span->record_first = left ? child : span->record_first;
    span->old_start -= left ? record->as.node.length : 0;
    span->record_end += left ? 0 : record->as.node.entries;
    span->old_end += left ? 0 : record->as.node.length;
    return true;
}

/* Span *k over whole children of the old Content node and cut where a region may be lowered: wider
 * than the parser's while an old child reaches past an end of it, one with issues touches it
 * (what it lacks may be what the edit made), or a cut does not stand. *admitted false where the
 * owner has no child to widen to. */
static litryn_result settle(litryn_authored_update_plan *plan, size_t *k, bool *admitted)
{
    const litryn_authored_result *old = plan->old_result;
    *admitted = true;
    for (;;)
    {
        update_span *span = (update_span *)plan->spans.data + *k;
        size_t low = span->old_start;
        size_t high = span->old_end;
        size_t first = 0;
        size_t end = 0;
        litryn_authored_child_span child;
        bool left = !cut_stands(plan, span->record_first, false);
        bool right = !cut_stands(plan, span->record_end, true);
        litryn_result status =
            litryn_authored_reuse_children_before(old, plan->content, span->old_start, &first);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_reuse_children_before(old, plan->content, span->old_end, &end);
            end = end < first ? first : end;
            plan->measurement.owner_queries += 2;
        }
        if (status == LITRYN_OK && first != 0)
        {
            status = litryn_authored_reuse_child_span(old, plan->content, first - 1, &child);
            if (status == LITRYN_OK &&
                (child.end > span->old_start || (child.end == span->old_start && child.issues)))
            {
                left = true;
                low = child.start;
            }
        }
        if (status == LITRYN_OK && end != first)
        {
            status = litryn_authored_reuse_child_span(old, plan->content, end - 1, &child);
            if (status == LITRYN_OK && child.end > span->old_end)
            {
                right = true;
                high = child.end;
            }
        }
        if (status == LITRYN_OK && end < plan->children)
        {
            status = litryn_authored_reuse_child_span(old, plan->content, end, &child);
            if (status == LITRYN_OK && child.start == span->old_end && child.issues)
            {
                right = true;
                high = child.end;
            }
        }
        if (status != LITRYN_OK || (!left && !right))
        {
            span->first = first;
            span->count = end - first;
            return status;
        }
        while (*admitted && left)
        {
            *admitted = widen(plan, k, true);
            left = ((const update_span *)plan->spans.data)[*k].old_start > low;
        }
        while (*admitted && right)
        {
            *admitted = widen(plan, k, false);
            right = ((const update_span *)plan->spans.data)[*k].old_end < high;
        }
        if (!*admitted)
        {
            return LITRYN_OK;
        }
    }
}

/* Span *k cut between its changes wherever the old children and the new have an edge at one place,
 * so that children apart are spans of their own though the parser read them in one go; *k is then
 * the last of them. Together they replace what the one span did. */
static litryn_result part(litryn_authored_update_plan *plan, size_t *k)
{
    const litryn_text_change *changes = plan->transition->changes;
    update_span *span = (update_span *)plan->spans.data + *k;
    size_t change = span->change_first;
    size_t growth = 0; /* Of the changes before `at`, modular. */
    for (size_t i = 0; i < change; ++i)
    {
        growth += changes[i].new_length - changes[i].old_length;
    }
    size_t at = span->old_start + growth; /* The new byte where the child `entry` starts. */
    litryn_result status = LITRYN_OK;
    for (size_t entry = span->record_first; status == LITRYN_OK && entry < span->record_end;)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(plan->syntax, entry);
        const size_t past = span->change_first + span->change_count;
        at += record->as.node.length;
        entry += record->as.node.entries;
        while (change < past &&
               changes[change].old_start + growth + changes[change].new_length <= at)
        {
            growth += changes[change].new_length - changes[change].old_length;
            ++change;
        }
        if (change == span->change_first || change == past || entry == span->record_end ||
            changes[change].old_start + growth < at || !cut_stands(plan, entry, false) ||
            !cut_stands(plan, entry, true))
        {
            continue;
        }
        const size_t cut = at - growth;
        size_t first = 0;
        litryn_authored_child_span before = {0};
        ++plan->measurement.owner_queries;
        status =
            litryn_authored_reuse_children_before(plan->old_result, plan->content, cut, &first);
        if (status == LITRYN_OK && first != 0)
        {
            status = litryn_authored_reuse_child_span(plan->old_result, plan->content, first - 1,
                                                      &before);
        }
        if (status != LITRYN_OK || first <= span->first || first >= span->first + span->count ||
            before.end > cut)
        {
            continue;
        }
        const update_span rest = {.record_first = entry,
                                  .record_end = span->record_end,
                                  .old_start = cut,
                                  .old_end = span->old_end,
                                  .change_first = change,
                                  .change_count = past - change,
                                  .first = first,
                                  .count = span->first + span->count - first};
        span->record_end = entry;
        span->old_end = cut;
        span->change_count = change - span->change_first;
        span->count = first - span->first;
        status = litryn_vector_append(&plan->spans, &rest, 1);
        if (status == LITRYN_OK)
        {
            span = (update_span *)plan->spans.data + ++*k;
            memmove(span + 1, span, (plan->spans.length - 1 - *k) * sizeof(*span));
            *span = rest;
        }
    }
    return status;
}

/* Whether the lines of the listing at `entry` end as far before its closer as those of the old
 * Content node `content` did: both ends move by what the edit adds. A line ending and spaces before
 * the closer are its own where nothing else stands on that line. */
static litryn_result ends_alike(const litryn_authored_update_plan *plan, size_t entry,
                                litryn_authored_handle content, bool *alike)
{
    const litryn_syntax_tree *syntax = plan->syntax;
    const litryn_syntax_record *literal = litryn_syntax_record_at(syntax, entry);
    const size_t depth = literal->as.node.depth + 2;
    const size_t closer = litryn_blocks_find_previous_minimum(
        &syntax->records, entry + literal->as.node.entries, depth);
    size_t last = litryn_blocks_find_previous_minimum(&syntax->records, closer, depth);
    size_t apart = 0;
    if (litryn_syntax_record_at(syntax, last)->as.node.kind == LITRYN_SYNTAX_TRIVIA)
    {
        apart = litryn_syntax_record_at(syntax, last)->as.node.length;
        last = litryn_blocks_find_previous_minimum(&syntax->records, last, depth);
    }
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(plan->old_result, content, &info);
    size_t end = 0;
    size_t shut = 0;
    for (size_t i = 0; status == LITRYN_OK && i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        status = litryn_authored_result_origin(plan->old_result, content, i, &origin);
        if (status == LITRYN_OK && origin.role == LITRYN_AUTHORED_ORIGIN_BODY)
        {
            end = origin.start + origin.length;
        }
        else if (status == LITRYN_OK && origin.role == LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER)
        {
            shut = origin.start;
        }
    }
    *alike = status == LITRYN_OK && shut == end + apart &&
             litryn_syntax_record_at(syntax, last)->as.node.kind == LITRYN_SYNTAX_LITERAL_PAYLOAD;
    return status;
}

/* The Content node the edit lies in and its record: the parser's owner of what it parsed again, or
 * the nearest record around that one which is an old Content node's of `path` (those around every
 * change, litryn_authored_reuse_content_path), from the same byte and longer by the edit's growth.
 * *inner: the child of that record on the way to the parser's owner; 0 for the owner itself. */
static litryn_result find_owner(litryn_authored_update_plan *plan, const litryn_vector *path,
                                size_t *depth, size_t *inner)
{
    const litryn_authored_body *bodies = path->data;
    size_t growth = 0; /* Modular. */
    for (size_t i = 0; i < plan->transition->count; ++i)
    {
        growth += plan->transition->changes[i].new_length - plan->transition->changes[i].old_length;
    }
    size_t entry = plan->evidence->new_owner;
    litryn_result status = LITRYN_OK;
    *inner = 0;
    *depth = 0;
    while (status == LITRYN_OK && entry != 0 && *depth == 0)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(plan->syntax, entry);
        size_t before[LITRYN_BLOCK_METRICS];
        litryn_blocks_prefix(&plan->syntax->records, entry, before);
        for (size_t i = path->length; *depth == 0 && --i != 0;)
        {
            *depth = litryn_syntax_is_body(record->as.node.kind) && bodies[i].start == before[0] &&
                             bodies[i].end + growth == before[0] + record->as.node.length
                         ? i
                         : 0;
        }
        if (*depth != 0 && record->as.node.kind == LITRYN_SYNTAX_LITERAL)
        {
            bool alike = litryn_syntax_listing(plan->syntax, entry);
            status = alike ? ends_alike(plan, entry, bodies[*depth].content, &alike) : LITRYN_OK;
            *depth = alike ? *depth : 0;
        }
        if (*depth == 0)
        {
            *inner = entry;
            entry = litryn_syntax_parent_entry(plan->syntax, entry);
        }
    }
    litryn_authored_node_info info;
    plan->owner = entry;
    plan->content = bodies[*depth].content;
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(plan->old_result, plan->content, &info);
    }
    plan->children = status == LITRYN_OK ? info.child_count : 0;
    return status;
}

/* The spans as the parser states them: its own regions of its owner, or, where the owner is one
 * around it, the one child on the way to it, which holds every change. */
static litryn_result first_spans(litryn_authored_update_plan *plan, size_t inner, bool *admitted)
{
    const litryn_text_transition *t = plan->transition;
    const litryn_text_change *last = &t->changes[t->count - 1];
    litryn_syntax_evidence_region whole = {0};
    *admitted = true;
    if (inner != 0)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(plan->syntax, inner);
        size_t before[LITRYN_BLOCK_METRICS];
        litryn_blocks_prefix(&plan->syntax->records, inner, before);
        whole = (litryn_syntax_evidence_region){.new_first = inner,
                                                .new_end = inner + record->as.node.entries,
                                                .old_start = before[0],
                                                .old_length = record->as.node.length,
                                                .new_start = before[0],
                                                .new_length = record->as.node.length,
                                                .change_count = t->count};
        for (size_t i = 0; i < t->count; ++i)
        {
            whole.old_length += t->changes[i].old_length - t->changes[i].new_length;
        }
        *admitted = t->changes[0].old_start >= whole.old_start &&
                    last->old_start + last->old_length <= whole.old_start + whole.old_length;
    }
    const litryn_syntax_evidence_region *regions =
        inner != 0 ? &whole : litryn_syntax_evidence_regions_const(plan->evidence);
    const size_t count = inner != 0 ? 1 : plan->evidence->region_count;
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; status == LITRYN_OK && *admitted && i < count; ++i)
    {
        const litryn_syntax_evidence_region region = regions[i];
        const update_span span = {.record_first = region.new_first,
                                  .record_end = region.new_end,
                                  .old_start = region.old_start,
                                  .old_end = region.old_start + region.old_length,
                                  .change_first = region.change_first,
                                  .change_count = region.change_count};
        status = litryn_vector_append(&plan->spans, &span, 1);
    }
    return status;
}

/* Which children of which Content node are replaced, and what they are lowered from. *admitted
 * false where that cannot be told: the document is lowered whole. */
static litryn_result plan_spans(litryn_authored_update_plan *plan, bool *admitted)
{
    const litryn_text_transition *t = plan->transition;
    litryn_vector path;
    size_t depth = 0;
    size_t inner = 0;
    *admitted = t->count != 0;
    if (!*admitted)
    {
        return LITRYN_OK;
    }
    const size_t start = t->changes[0].old_start;
    const litryn_text_change *last = &t->changes[t->count - 1];
    litryn_result status =
        litryn_vector_init(&path, plan->old_result->allocator, sizeof(litryn_authored_body),
                           alignof(litryn_authored_body));
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_authored_reuse_content_path(plan->old_result, start,
                                                last->old_start + last->old_length - start, &path);
    if (status == LITRYN_OK)
    {
        status = find_owner(plan, &path, &depth, &inner);
    }
    if (status == LITRYN_OK)
    {
        status = first_spans(plan, inner, admitted);
    }
    for (size_t k = 0; status == LITRYN_OK && *admitted && k < plan->spans.length; ++k)
    {
        status = settle(plan, &k, admitted);
    }
    for (size_t k = 0; status == LITRYN_OK && *admitted && k < plan->spans.length; ++k)
    {
        status = part(plan, &k);
    }
    *admitted = *admitted && plan->spans.length != 0;
    /* A story's text and the item of it the edit lies in, for what reads the text by its items. */
    const litryn_authored_body *bodies = path.data;
    if (status == LITRYN_OK && *admitted && depth != 0)
    {
        status = litryn_authored_reuse_children_before(plan->old_result, bodies[0].content,
                                                       bodies[1].start, &plan->story);
    }
    if (status == LITRYN_OK && *admitted && depth != 0 && plan->story != 0 &&
        is_story(plan->old_result, plan->source, bodies[0].content, --plan->story,
                 bodies[1].content))
    {
        plan->in_text = true;
        plan->is_text = depth == 1;
        plan->text = ((const litryn_authored_body *)path.data)[1].content;
    }
    if (status == LITRYN_OK && plan->in_text && !plan->is_text)
    {
        status = litryn_authored_reuse_children_before(plan->old_result, bodies[1].content,
                                                       bodies[2].start, &plan->text_item);
        plan->in_text = plan->text_item != 0;
        --plan->text_item;
    }
    litryn_vector_destroy(&path);
    return status;
}

litryn_result litryn_authored_update_plan_create(
    const litryn_authored_result *old_result, const litryn_authored_sidecar *old_sidecar,
    const litryn_source *source, const litryn_syntax_tree *syntax, litryn_source_id source_id,
    const litryn_text_transition *transition, const litryn_syntax_evidence *evidence,
    litryn_authored_update_plan **out_plan)
{
    litryn_authored_update_plan *plan = NULL;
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
    status = litryn_allocate(old_result->allocator, sizeof(*plan),
                             alignof(litryn_authored_update_plan), (void **)&plan);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *plan = (litryn_authored_update_plan){.old_result = old_result,
                                          .old_sidecar = old_sidecar,
                                          .source = source,
                                          .syntax = syntax,
                                          .source_id = source_id,
                                          .transition = transition,
                                          .evidence = evidence};
    litryn_authored_update_measurement *m = &plan->measurement;
    m->sidecar_entries = 1;
    m->evidence_regions = evidence == NULL ? 0 : evidence->region_count;
    m->reason = old_sidecar->contract != LITRYN_AUTHORED_CONTRACT_VERSION
                    ? LITRYN_AUTHORED_UPDATE_CONTRACT
                : evidence == NULL        ? LITRYN_AUTHORED_UPDATE_NO_EVIDENCE
                : evidence->full_fallback ? LITRYN_AUTHORED_UPDATE_PARSER_FULL
                : !old_sidecar->reusable  ? LITRYN_AUTHORED_UPDATE_NO_REUSABLE_STATE
                                          : LITRYN_AUTHORED_UPDATE_LOCAL;
    status = litryn_vector_init(&plan->spans, old_result->allocator, sizeof(update_span),
                                alignof(update_span));
    if (status == LITRYN_OK && m->reason == LITRYN_AUTHORED_UPDATE_LOCAL)
    {
        bool admitted = false;
        status = plan_spans(plan, &admitted);
        m->reason = admitted ? m->reason : LITRYN_AUTHORED_UPDATE_BOUNDARY;
        m->normalized_regions = admitted ? plan->spans.length : 0;
    }
    if (status != LITRYN_OK)
    {
        litryn_authored_update_plan_destroy(plan);
        return status;
    }
    *out_plan = plan;
    return LITRYN_OK;
}

/* A span without the children at its ends that were made as they stood: apart from its changes, in
 * the bytes before the first of them or after the last. The parser reads on from where it can
 * begin to where it finds itself as it was, often over a neighbour the edit left alone. One child
 * made for one is left where every one stands as it stood: the gaps beside it changed. */
static litryn_result trim(const litryn_authored_update_plan *plan, update_span *span,
                          litryn_authored_handle content)
{
    const litryn_text_change *first = &plan->transition->changes[span->change_first];
    const litryn_text_change *last = first + span->change_count - 1;
    litryn_result status = LITRYN_OK;
    size_t growth = 0; /* What the transition's changes before the span, and in it, add; modular. */
    for (const litryn_text_change *c = plan->transition->changes; c < first; ++c)
    {
        growth += c->new_length - c->old_length;
    }
    for (int side = 0; side < 2; ++side)
    {
        bool equal = true;
        while (status == LITRYN_OK && equal && span->count != 0 && span->made != 0 &&
               (span->count > 1 || span->made > 1))
        {
            const size_t skip = side == 0 ? 0 : span->count - 1;
            const size_t made = side == 0 ? 0 : span->made - 1;
            litryn_authored_child_span child;
            litryn_authored_handle now;
            status = litryn_authored_reuse_child_span(plan->old_result, plan->content,
                                                      span->first + skip, &child);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_child(span->fragment, content,
                                                      span->made_first + made, &now);
            }
            equal = status == LITRYN_OK &&
                    (side == 0 ? child.end <= first->old_start
                               : child.start >= last->old_start + last->old_length);
            if (equal)
            {
                status = litryn_authored_subtree_equal(plan->old_result, child.child,
                                                       span->fragment, now, span->taken.data,
                                                       span->taken.length, growth, &equal);
            }
            if (status == LITRYN_OK && equal)
            {
                span->first += side == 0;
                span->made_first += side == 0;
                --span->count;
                --span->made;
            }
        }
        for (const litryn_text_change *c = first; side == 0 && c <= last; ++c)
        {
            growth += c->new_length - c->old_length;
        }
    }
    return status;
}

/* Children of an old Content or Paragraph node that a lowering leaves out, over old bytes [start,
 * start + length), and whether the edit took away names of calls round them (litryn_syntax_run). */
typedef struct held_run
{
    litryn_authored_taken taken;
    size_t start, length;
    bool unnamed;
} held_run;

/* Children [first, end) of `holder`, a body, a paragraph or a mark in the new syntax, that stand as
 * they stood, `moved` bytes (modular) further on than where what held them began at byte `body`. */
typedef struct kept_children
{
    size_t holder, first, end, moved, body;
    bool unnamed; /* As held_run's. */
} kept_children;

/* Children that the old result holds, and what of the new syntax a lowering leaves out for them. */
typedef struct held_region
{
    litryn_authored_left_out left;
    held_run run;
} held_region;

/* The last sibling of the child at entry `first` that begins before entry `end`. */
static size_t last_sibling(const litryn_syntax_tree *syntax, size_t first, size_t end)
{
    const size_t depth = litryn_syntax_record_at(syntax, first)->as.node.depth;
    return litryn_blocks_find_previous_minimum(&syntax->records, end, depth + 1);
}

/* Whether kept children are what a paragraph holds, or a mark, not a body's. */
static bool in_paragraph(const litryn_syntax_tree *syntax, const kept_children *k)
{
    return !litryn_syntax_is_body(litryn_syntax_record_at(syntax, k->holder)->as.node.kind);
}

/* What of kept children can be lowered apart from what stands beside it: from the first edge to the
 * last (litryn_authored_run_edge), but never the last child of all, which no delimiter follows in a
 * paragraph. False for none. */
static bool children_apart(const litryn_authored_update_plan *plan, const kept_children *k,
                           litryn_authored_left_out *out)
{
    const litryn_syntax_tree *syntax = plan->syntax;
    const bool paragraph = in_paragraph(syntax, k);
    const size_t past = k->holder + litryn_syntax_record_at(syntax, k->holder)->as.node.entries;
    size_t first = k->first;
    while (first < k->end && !litryn_authored_run_edge(plan->source, syntax, first, paragraph))
    {
        first += litryn_syntax_record_at(syntax, first)->as.node.entries;
    }
    size_t end = k->end;
    while (first < end)
    {
        const size_t last = last_sibling(syntax, k->first, end);
        if (end != past && litryn_authored_run_edge(plan->source, syntax, last, paragraph))
        {
            break;
        }
        end = last;
    }
    *out = (litryn_authored_left_out){.first = first, .end = end};
    return first < end;
}

/* Which children of the old node that `k` stood in those over its bytes out->start on are, where
 * that holds them as a sequence: out->taken.count 0 for none. */
static litryn_result children_held(const litryn_authored_update_plan *plan, const kept_children *k,
                                   litryn_vector *path, held_run *out)
{
    const litryn_authored_result *old = plan->old_result;
    litryn_authored_taken *taken = &out->taken;
    size_t past = 0;
    litryn_vector_clear(path);
    litryn_result status = litryn_authored_reuse_content_path(old, out->start, out->length, path);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_authored_body body = ((const litryn_authored_body *)path->data)[path->length - 1];
    litryn_authored_child_span holder = {.child = body.content, .start = body.start};
    if (in_paragraph(plan->syntax, k))
    {
        status =
            litryn_authored_reuse_text_holder(old, body.content, out->start, out->length, &holder);
    }
    if (status != LITRYN_OK || holder.start != k->body ||
        !litryn_authored_reuse_sequence(old, holder.child))
    {
        return status;
    }
    taken->was = holder.child;
    status = litryn_authored_reuse_children_before(old, holder.child, out->start, &taken->first);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_reuse_children_before(old, holder.child, out->start + out->length,
                                                       &past);
    }
    taken->count = status == LITRYN_OK ? past - taken->first : 0;
    return status;
}

/* What of kept children the old result holds, as the next region of `ahead`. */
static litryn_result hold_children(const litryn_authored_update_plan *plan, const kept_children *k,
                                   litryn_vector *path, litryn_vector *ahead)
{
    held_region region = {.run = {.taken.moved = k->moved, .unnamed = k->unnamed}};
    size_t before[LITRYN_BLOCK_METRICS];
    size_t after[LITRYN_BLOCK_METRICS];
    if (!litryn_authored_run_holder(plan->syntax, k->holder) ||
        !children_apart(plan, k, &region.left))
    {
        return LITRYN_OK;
    }
    litryn_blocks_prefix(&plan->syntax->records, region.left.first, before);
    litryn_blocks_prefix(&plan->syntax->records, region.left.end, after);
    region.run.start = before[0] - k->moved;
    region.run.length = after[0] - before[0];
    const litryn_result status = children_held(plan, k, path, &region.run);
    return status == LITRYN_OK && region.run.taken.count != 0
               ? litryn_vector_append(ahead, &region, 1)
               : status;
}

/* The children of `holder`, a paragraph's, a mark's or those between a body's delimiters, all kept
 * with it as `round` are. */
static kept_children held_children(const litryn_syntax_tree *syntax, size_t holder,
                                   const kept_children *round)
{
    size_t before[LITRYN_BLOCK_METRICS];
    const litryn_syntax_record *record = litryn_syntax_record_at(syntax, holder);
    litryn_blocks_prefix(&syntax->records, holder, before);
    kept_children k = {.holder = holder,
                       .first = holder + 1 + record->as.node.metadata,
                       .end = holder + record->as.node.entries,
                       .moved = round->moved,
                       .body = before[0] - round->moved,
                       .unnamed = round->unnamed};
    if (k.first < k.end && litryn_syntax_is_body(record->as.node.kind))
    {
        const litryn_syntax_record *open = litryn_syntax_record_at(syntax, k.first);
        const size_t last = last_sibling(syntax, k.first, k.end);
        const bool closed =
            litryn_syntax_record_at(syntax, last)->as.node.kind == LITRYN_SYNTAX_TOKEN;
        k.first += open->as.node.kind == LITRYN_SYNTAX_TOKEN ? open->as.node.entries : 0;
        k.end = closed ? last : k.end;
    }
    return k;
}

/* What of kept children `k` the old result holds, in order, as a lowering leaves it out
 * (`left_out`) and as the old result has it (`held`, but for where it stands in the lowering): some
 * of them, and of what is lowered again the children of the bodies, paragraphs and marks in it. */
static litryn_result find_held(const litryn_authored_update_plan *plan, const kept_children *k,
                               litryn_vector *path, litryn_vector *ahead, litryn_vector *left_out,
                               litryn_vector *held)
{
    litryn_result status = hold_children(plan, k, path, ahead);
    for (size_t at = k->first; status == LITRYN_OK && at < k->end;)
    {
        const held_region *const waiting = ahead->data;
        const held_region *const next =
            waiting != NULL && ahead->length != 0 ? waiting + ahead->length - 1 : NULL;
        if (next != NULL && next->left.first == at)
        {
            at = next->left.end;
            status = litryn_vector_append(left_out, &next->left, 1);
            status = status == LITRYN_OK ? litryn_vector_append(held, &next->run, 1) : status;
            --ahead->length;
            continue;
        }
        const litryn_syntax_record *record = litryn_syntax_record_at(plan->syntax, at);
        const bool node = record->type == LITRYN_SYNTAX_RECORD_NODE;
        if (node && record->as.node.entries <= LITRYN_REUSE_ITEM_NODES)
        {
            at += record->as.node.entries; /* Too little for a body held so. */
            continue;
        }
        if (node && litryn_authored_run_holder(plan->syntax, at))
        {
            const kept_children inside = held_children(plan->syntax, at, k);
            status = hold_children(plan, &inside, path, ahead);
        }
        ++at;
    }
    return status;
}

/* The runs of a span's new syntax that the old result holds lowered: which the lowering leaves
 * out, and what of the old result each is. */
static litryn_result find_runs(const litryn_authored_update_plan *plan, const update_span *span,
                               litryn_vector *left_out, litryn_vector *held)
{
    const litryn_syntax_run *runs = plan->evidence->runs.data;
    const litryn_allocator allocator = plan->old_result->allocator;
    litryn_vector path;
    litryn_vector ahead = {0};
    litryn_result status = litryn_vector_init(&path, allocator, sizeof(litryn_authored_body),
                                              alignof(litryn_authored_body));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&ahead, allocator, sizeof(held_region), alignof(held_region));
    }
    for (size_t k = 0; status == LITRYN_OK && k < plan->evidence->runs.length; ++k)
    {
        const kept_children run = {.holder =
                                       litryn_syntax_parent_entry(plan->syntax, runs[k].new_first),
                                   .first = runs[k].new_first,
                                   .end = runs[k].new_first + (runs[k].old_end - runs[k].old_first),
                                   .moved = runs[k].new_start - runs[k].old_start,
                                   .body = runs[k].body_start,
                                   .unnamed = runs[k].unnamed};
        if (run.first >= span->record_first && run.first < span->record_end)
        {
            status = find_held(plan, &run, &path, &ahead, left_out, held);
        }
    }
    litryn_vector_destroy(&ahead);
    litryn_vector_destroy(&path);
    return status;
}

/* Whether two calls are of one command: of one form, which its name alone gives it. An object in
 * text or in a figure has the form of every other there, and a call that stands as its bytes does
 * not tell which it is. */
static litryn_result same_call(const litryn_authored_result *left, litryn_authored_handle a,
                               const litryn_authored_result *right, litryn_authored_handle b,
                               bool *same)
{
    litryn_authored_node_info info[2];
    litryn_authored_construct_info call[2];
    litryn_result status = litryn_authored_result_node(left, a, &info[0]);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(right, b, &info[1]);
    }
    *same = status == LITRYN_OK && info[0].kind == info[1].kind &&
            info[0].kind != LITRYN_AUTHORED_INVALID_CONTENT;
    if (!*same || info[0].kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return status;
    }
    status = litryn_authored_result_construct(left, a, &call[0]);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_construct(right, b, &call[1]);
    }
    *same = status == LITRYN_OK && call[0].core_form == call[1].core_form &&
            call[0].core_form != LITRYN_AUTHORED_CORE_NONE &&
            call[0].core_form != LITRYN_AUTHORED_CORE_ANCHORED &&
            call[0].core_form != LITRYN_AUTHORED_CORE_FIGURE_VISUAL;
    return status;
}

/* Whether node `holder` of `result` is the innermost Content node `body` round the bytes [start,
 * start + length), or holds them in a paragraph or a mark there. */
static litryn_result holds_bytes(const litryn_authored_result *result,
                                 litryn_authored_handle holder, litryn_authored_handle body,
                                 size_t start, size_t length, bool *holds)
{
    litryn_authored_child_span inner = {.child = body};
    litryn_result status = LITRYN_OK;
    if (!litryn_authored_handle_equal(holder, body))
    {
        status = litryn_authored_reuse_text_holder(result, body, start, length, &inner);
    }
    *holds = status == LITRYN_OK && litryn_authored_handle_equal(holder, inner.child);
    return status;
}

/* Whether the calls round children that a lowering takes over are those that were round them, up to
 * the body the edit lies in. */
static litryn_result same_calls(const litryn_authored_update_plan *plan,
                                const litryn_authored_result *fragment, const held_run *run,
                                bool *same)
{
    const litryn_allocator allocator = plan->old_result->allocator;
    litryn_vector was = {0};
    litryn_vector now = {0};
    litryn_result status = litryn_vector_init(&was, allocator, sizeof(litryn_authored_body),
                                              alignof(litryn_authored_body));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&now, allocator, sizeof(litryn_authored_body),
                                    alignof(litryn_authored_body));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_authored_reuse_content_path(plan->old_result, run->start, run->length, &was);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_authored_reuse_content_path(fragment, run->start + run->taken.moved,
                                                    run->length, &now);
    }
    const litryn_authored_body *a = was.data;
    const litryn_authored_body *b = now.data;
    size_t from = 0;
    while (status == LITRYN_OK && from < was.length &&
           !litryn_authored_handle_equal(a[from].content, plan->content))
    {
        ++from;
    }
    *same = status == LITRYN_OK && was.length - from == now.length;
    if (*same)
    {
        status = holds_bytes(fragment, run->taken.holds, b[now.length - 1].content,
                             run->start + run->taken.moved, run->length, same);
    }
    for (size_t i = 1; status == LITRYN_OK && *same && i < now.length; ++i)
    {
        status = same_call(plan->old_result, a[from + i].holder, fragment, b[i].holder, same);
    }
    litryn_vector_destroy(&now);
    litryn_vector_destroy(&was);
    return status;
}

/* A span's new syntax lowered but for the runs of it that the old result holds (`whole`: with
 * them). *stand false where one of them does not stand in the calls it stood in. */
static litryn_result lower_region(litryn_authored_update_plan *plan, update_span *span, bool whole,
                                  bool *stand)
{
    const litryn_allocator allocator = plan->old_result->allocator;
    litryn_authored_lower_measurement measured = {0};
    litryn_vector left_out = {0};
    litryn_vector places = {0};
    litryn_vector held = {0};
    litryn_result status = litryn_vector_init(
        &left_out, allocator, sizeof(litryn_authored_left_out), alignof(litryn_authored_left_out));
#define INIT_RUNS(vector, type) \
    if (status == LITRYN_OK) \
    status = litryn_vector_init(vector, allocator, sizeof(type), alignof(type))
    INIT_RUNS(&places, litryn_authored_left_place);
    INIT_RUNS(&held, held_run);
    INIT_RUNS(&span->taken, litryn_authored_taken);
#undef INIT_RUNS
    if (status == LITRYN_OK && !whole)
    {
        status = find_runs(plan, span, &left_out, &held);
    }
    if (status == LITRYN_OK)
    {
        const litryn_authored_syntax_region region = {.first = span->record_first,
                                                      .end = span->record_end,
                                                      .owner = plan->owner,
                                                      .left_out = left_out.data,
                                                      .left_out_count = left_out.length,
                                                      .places = &places};
        status = litryn_authored_lower_region(allocator, plan->source, plan->syntax,
                                              plan->source_id, &region, &measured, &span->fragment);
        add_lower_measurement(&plan->measurement.lowering, &measured);
    }
    *stand = true;
    for (size_t i = 0; status == LITRYN_OK && *stand && i < places.length; ++i)
    {
        const litryn_authored_left_place *place =
            (const litryn_authored_left_place *)places.data + i;
        held_run *run = (held_run *)held.data + place->run;
        run->taken.holds = place->holds;
        run->taken.at = place->at;
        if (run->unnamed)
        {
            status = same_calls(plan, span->fragment, run, stand);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_append(&span->taken, &run->taken, 1);
        }
    }
    litryn_vector_destroy(&held);
    litryn_vector_destroy(&places);
    litryn_vector_destroy(&left_out);
    return status;
}

/* A span's new syntax lowered. *admitted false for a record the store does not hold. */
static litryn_result lower_span(litryn_authored_update_plan *plan, update_span *span,
                                bool *admitted)
{
    litryn_authored_update_measurement *m = &plan->measurement;
    litryn_authored_handle content;
    litryn_authored_node_info info;
    bool stand = false;
    litryn_result status = lower_region(plan, span, false, &stand);
    if (status == LITRYN_OK && !stand)
    {
        litryn_authored_result_destroy(span->fragment);
        litryn_vector_destroy(&span->taken);
        span->fragment = NULL;
        status = lower_region(plan, span, true, &stand);
    }
    *admitted = status == LITRYN_OK && litryn_authored_reuse_eligible(span->fragment);
    if (*admitted)
    {
        status = litryn_authored_result_root_content(span->fragment, &content);
    }
    if (status == LITRYN_OK && *admitted)
    {
        status = litryn_authored_result_node(span->fragment, content, &info);
    }
    if (status == LITRYN_OK && *admitted)
    {
        span->made = info.child_count;
        status = trim(plan, span, content);
        m->old_children += span->count;
        m->new_children += span->made;
    }
    return status;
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
    const litryn_authored_update_reason planned = m->reason;
    for (size_t k = 0;
         status == LITRYN_OK && m->reason == LITRYN_AUTHORED_UPDATE_LOCAL && k < plan->spans.length;
         ++k)
    {
        bool admitted = false;
        status = lower_span(plan, (update_span *)plan->spans.data + k, &admitted);
        m->reason =
            admitted || status != LITRYN_OK ? m->reason : LITRYN_AUTHORED_UPDATE_UNSUPPORTED;
    }
    if (status == LITRYN_OK && m->reason != LITRYN_AUTHORED_UPDATE_LOCAL)
    {
        status = rebuild(plan->old_result->allocator, plan->source, plan->syntax, plan->source_id,
                         &plan->rebuilt, m);
    }
    plan->lowered = status == LITRYN_OK;
    if (status != LITRYN_OK)
    {
        destroy_fragments(plan); /* The call may be made again. */
        m->reason = planned;
    }
    return status;
}

/* What the splices did to the text of a story, for the sidecar: each span of the text's own items,
 * or the one item they lie in, made again. One that replaced no item, or made none, is stated with
 * the item beside it, the one after it if there is one: what reads the text by its items finds
 * something replaced and something made at every edit. None for a text left or found with no
 * item. */
static litryn_result state_splices(const litryn_authored_update_plan *plan, litryn_vector *out)
{
    if (!plan->in_text)
    {
        return LITRYN_OK;
    }
    if (!plan->is_text)
    {
        const litryn_authored_body_span item = {.first = plan->text_item,
                                                .count = 1,
                                                .made = 1,
                                                .change_count = plan->transition->count};
        return litryn_vector_append(out, &item, 1);
    }
    const update_span *spans = plan->spans.data;
    litryn_result status = litryn_vector_reserve_exact(out, plan->spans.length);
    for (size_t k = 0; status == LITRYN_OK && k < plan->spans.length; ++k)
    {
        litryn_authored_body_span span = {.first = spans[k].first,
                                          .count = spans[k].count,
                                          .made = spans[k].made,
                                          .change_first = spans[k].change_first,
                                          .change_count = spans[k].change_count};
        while ((span.count == 0 || span.made == 0) && k + 1 < plan->spans.length &&
               spans[k + 1].first == span.first + span.count)
        {
            ++k;
            span.count += spans[k].count;
            span.made += spans[k].made;
            span.change_count += spans[k].change_count;
        }
        litryn_authored_body_span *last = out->data;
        last = last != NULL && out->length != 0 ? last + out->length - 1 : NULL;
        const bool one_sided = span.count == 0 || span.made == 0;
        if (!one_sided || span.first + span.count < plan->children)
        {
            span.count += one_sided;
            span.made += one_sided;
            status = litryn_vector_append(out, &span, 1);
        }
        else if (last != NULL && last->first + last->count == span.first)
        {
            last->count += span.count;
            last->made += span.made;
            last->change_count += span.change_count;
        }
        else if (span.first != 0)
        {
            --span.first;
            ++span.count;
            ++span.made;
            status = litryn_vector_append(out, &span, 1);
        }
    }
    return status;
}

static litryn_result splice(litryn_authored_update_plan *plan, litryn_authored_result **out)
{
    const litryn_allocator allocator = plan->old_result->allocator;
    litryn_vector spans;
    litryn_result status = litryn_vector_init(&spans, allocator, sizeof(litryn_authored_reuse_span),
                                              alignof(litryn_authored_reuse_span));
    for (size_t k = 0; status == LITRYN_OK && k < plan->spans.length; ++k)
    {
        const update_span *planned = (const update_span *)plan->spans.data + k;
        const litryn_authored_reuse_span span = {.first = planned->first,
                                                 .count = planned->count,
                                                 .replacement = planned->fragment,
                                                 .made_first = planned->made_first,
                                                 .made = planned->made,
                                                 .taken = planned->taken.data,
                                                 .taken_count = planned->taken.length,
                                                 .change_first = planned->change_first,
                                                 .change_count = planned->change_count};
        status = litryn_vector_append(&spans, &span, 1);
    }
    if (status == LITRYN_OK)
    {
        const litryn_authored_reuse_edit edit = {.transition = plan->transition,
                                                 .source_id = plan->source_id,
                                                 .new_source = plan->source,
                                                 .content = plan->content,
                                                 .spans = spans.data,
                                                 .span_count = spans.length};
        status =
            litryn_authored_reuse_splice(plan->old_result, &edit, out, &plan->measurement.storage);
    }
    litryn_vector_destroy(&spans);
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
    litryn_authored_update_measurement *m = &plan->measurement;
    litryn_authored_result *result = plan->rebuilt;
    if (m->reason == LITRYN_AUTHORED_UPDATE_LOCAL)
    {
        status = splice(plan, &result);
    }
    if (status == LITRYN_OK)
    {
        const bool spliced = m->reason == LITRYN_AUTHORED_UPDATE_LOCAL && !m->storage.renumbered;
        status = finish_pair(plan->old_result->allocator, plan->syntax, result,
                             spliced ? plan : NULL, out_result, out_sidecar, m);
    }
    if (status == LITRYN_OK && (*out_sidecar)->body_spans.length != 0)
    {
        m->body_spliced = true;
        m->body_story = plan->story;
        m->body_spans = (*out_sidecar)->body_spans.data;
        m->body_span_count = (*out_sidecar)->body_spans.length;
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
