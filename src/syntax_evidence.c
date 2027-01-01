#include "edit_map.h"
#include "syntax_internal.h"
#include <string.h>

static size_t entry_start(const litryn_syntax_tree *t, size_t e)
{
    size_t prefix[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&t->records, e, prefix);
    return prefix[0];
}

void litryn_syntax_evidence_destroy(litryn_syntax_evidence *evidence)
{
    if (evidence != NULL)
    {
        litryn_vector_destroy(&evidence->runs);
        litryn_deallocate(evidence->allocator, evidence,
                          sizeof(*evidence) +
                              evidence->transition.count * (sizeof(litryn_text_change) +
                                                            sizeof(litryn_syntax_evidence_region)),
                          _Alignof(litryn_syntax_evidence));
    }
}

litryn_result litryn_syntax_tree_update_evidenced(litryn_syntax_tree *tree,
                                                  const litryn_source *source,
                                                  const litryn_token_stream *tokens,
                                                  const litryn_text_transition *transition,
                                                  litryn_syntax_evidence **out_evidence)
{
    litryn_syntax_evidence *evidence = NULL;
    litryn_result status = litryn_text_transition_validate(transition);
    if (status != LITRYN_OK || tree == NULL || out_evidence == NULL)
    {
        return status != LITRYN_OK ? status : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (transition->count >
        (SIZE_MAX - sizeof(*evidence)) /
            (sizeof(litryn_text_change) + sizeof(litryn_syntax_evidence_region)))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    status = litryn_allocate(tree->allocator,
                             sizeof(*evidence) +
                                 transition->count * (sizeof(litryn_text_change) +
                                                      sizeof(litryn_syntax_evidence_region)),
                             _Alignof(litryn_syntax_evidence), (void **)&evidence);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *evidence = (litryn_syntax_evidence){0};
    evidence->allocator = tree->allocator;
    evidence->tree_identity = tree;
    evidence->old_publication = tree->publication;
    evidence->transition = *transition;
    memcpy(evidence->changes, transition->changes, transition->count * sizeof(litryn_text_change));
    evidence->transition.changes = evidence->changes;
    status = litryn_vector_init(&evidence->runs, tree->allocator, sizeof(litryn_syntax_run),
                                _Alignof(litryn_syntax_run));
    if (status == LITRYN_OK)
    {
        status = litryn_syntax_update_staged(tree, source, tokens, transition, evidence);
    }
    if (status == LITRYN_OK)
    {
        evidence->new_publication = tree->publication;
        *out_evidence = evidence;
    }
    else
    {
        litryn_syntax_evidence_destroy(evidence);
    }
    return status;
}

litryn_result litryn_syntax_evidence_validate(const litryn_syntax_evidence *evidence,
                                              const litryn_syntax_tree *tree,
                                              const litryn_text_transition *transition)
{
    if (evidence == NULL || tree == NULL ||
        litryn_text_transition_validate(transition) != LITRYN_OK ||
        evidence->tree_identity != tree || evidence->new_publication != tree->publication ||
        evidence->transition.old_revision != transition->old_revision ||
        evidence->transition.new_revision != transition->new_revision ||
        evidence->transition.old_length != transition->old_length ||
        evidence->transition.new_length != transition->new_length ||
        evidence->transition.count != transition->count ||
        tree->source_revision != transition->new_revision ||
        tree->source_length != transition->new_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < transition->count; ++i)
    {
        if (evidence->changes[i].old_start != transition->changes[i].old_start ||
            evidence->changes[i].old_length != transition->changes[i].old_length ||
            evidence->changes[i].new_length != transition->changes[i].new_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (!evidence->full_fallback)
    {
        const litryn_syntax_evidence_region *regions =
            litryn_syntax_evidence_regions_const(evidence);
        size_t old_end = 0;
        size_t new_end = 0;
        size_t old_record_end = 0;
        size_t new_record_end = 0;
        size_t change_end = 0;
        size_t old_cursor = 0;
        size_t new_cursor = 0;
        if (evidence->region_count == 0 || evidence->region_count > transition->count ||
            evidence->new_owner >= tree->records.count ||
            (litryn_syntax_record_at(tree, evidence->new_owner)->as.node.kind !=
                 LITRYN_SYNTAX_SOURCE &&
             !litryn_syntax_is_body(
                 litryn_syntax_record_at(tree, evidence->new_owner)->as.node.kind)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; i < evidence->region_count; ++i)
        {
            const litryn_syntax_evidence_region r = regions[i];
            size_t removed = 0;
            size_t added = 0;
            size_t first_new_start = 0;
            if (r.old_first > r.old_end || r.new_first > r.new_end ||
                r.new_end > tree->records.count || r.old_first < old_record_end ||
                r.new_first < new_record_end || r.old_start < old_end || r.new_start < new_end ||
                r.old_start > transition->old_length ||
                r.old_length > transition->old_length - r.old_start ||
                r.new_start > transition->new_length ||
                r.new_length > transition->new_length - r.new_start || r.change_count == 0 ||
                r.change_first != change_end ||
                r.change_count > transition->count - r.change_first ||
                (r.new_first != r.new_end &&
                 litryn_syntax_parent_entry(tree, r.new_first) != evidence->new_owner) ||
                entry_start(tree, r.new_first) != r.new_start ||
                entry_start(tree, r.new_end) - r.new_start != r.new_length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            for (size_t j = 0; j < r.change_count; ++j)
            {
                const litryn_text_change change = transition->changes[r.change_first + j];
                const size_t gap = change.old_start - old_cursor;
                size_t mapped;
                if (gap > SIZE_MAX - new_cursor || change.new_length > SIZE_MAX - new_cursor - gap)
                {
                    return LITRYN_ERROR_OVERFLOW;
                }
                mapped = new_cursor + gap;
                if (j == 0)
                {
                    first_new_start = mapped;
                }
                if (change.old_start < r.old_start ||
                    change.old_length > r.old_start + r.old_length - change.old_start ||
                    mapped < r.new_start ||
                    change.new_length > r.new_start + r.new_length - mapped ||
                    removed > SIZE_MAX - change.old_length || added > SIZE_MAX - change.new_length)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                removed += change.old_length;
                added += change.new_length;
                old_cursor = change.old_start + change.old_length;
                new_cursor = mapped + change.new_length;
            }
            {
                const litryn_text_change first = transition->changes[r.change_first];
                if (first.old_start - r.old_start > first_new_start ||
                    r.new_start != first_new_start - (first.old_start - r.old_start) ||
                    removed > r.old_length || r.old_length - removed > SIZE_MAX - added ||
                    r.new_length != r.old_length - removed + added)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            old_end = r.old_start + r.old_length;
            new_end = r.new_start + r.new_length;
            old_record_end = r.old_end;
            new_record_end = r.new_end;
            change_end = r.change_first + r.change_count;
        }
        if (change_end != transition->count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_syntax_evidence_reread(const litryn_syntax_evidence *evidence,
                                            litryn_vector *out)
{
    const litryn_syntax_evidence_region *regions = litryn_syntax_evidence_regions_const(evidence);
    const litryn_edit_range whole = {0, evidence->transition.old_length,
                                     evidence->transition.new_length};
    litryn_vector_clear(out);
    litryn_result r =
        evidence->full_fallback ? litryn_vector_push(out, &whole, sizeof(whole)) : LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < evidence->region_count; ++i)
    {
        const litryn_edit_range one = {regions[i].old_start,
                                       regions[i].old_start + regions[i].old_length,
                                       regions[i].new_length};
        r = litryn_vector_push(out, &one, sizeof(one));
    }
    return r;
}
