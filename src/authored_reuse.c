#include "authored_reuse_import.h"
#include "authored_reuse_query.h"
#include "authored_reuse_sequence.h"
#include "authored_reuse_store.h"

#include <stdalign.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Replacement coordinator. Each entry validates its actual source/transition/
 * donor association, owns one staging result, and publishes exactly once.
 * Helpers may partially mutate staging on failure; the common cleanup consumes
 * it. Original snapshots and the independent flat oracle remain untouched. */

static void capture_measurement(reuse_domain *domain,
                                litryn_authored_reuse_measurement *measurement,
                                size_t allocation_start, size_t live_start, size_t peak_start,
                                size_t reclaimed_start, size_t retain_start, size_t release_start)
{
    if (measurement == NULL)
    {
        domain->operation_active = false;
        return;
    }
    measurement->allocations = domain->allocation_calls - allocation_start;
    measurement->allocated_bytes = domain->live_bytes;
    measurement->peak_temporary_bytes =
        domain->operation_peak_live > live_start ? domain->operation_peak_live - live_start : 0;
    measurement->pages_reclaimed = domain->pages_reclaimed - reclaimed_start;
    measurement->retains = domain->retain_calls - retain_start;
    measurement->releases = domain->ownership_release_calls - release_start;
    domain->operation_active = false;
    (void)peak_start;
}

litryn_result litryn_authored_reuse_initialize(const litryn_authored_result *flat,
                                               litryn_authored_result **out_result,
                                               litryn_authored_reuse_measurement *measurement)
{
    reuse_domain *domain = NULL;
    reuse_import import;
    reuse_root_shape shape;
    reuse_ref *source_mapping = NULL;
    litryn_authored_handle source_document;
    litryn_authored_handle source_content;
    litryn_authored_source_entry source_entry;
    reuse_page *header = NULL;
    reuse_ref content_ref;
    reuse_ref document_ref;
    reuse_page **all_pages = NULL;
    reuse_ref *forward = NULL;
    litryn_u64 *name_values = NULL;
    litryn_u64 *locator_values = NULL;
    litryn_u64 *parent_values = NULL;
    litryn_authored_result *result = NULL;
    litryn_authored_reuse_result *reuse = NULL;
    size_t forward_bytes = 0;
    size_t name_bytes = 0;
    size_t locator_bytes = 0;
    size_t page_bytes = 0;
    size_t allocation_start = 0;
    size_t live_start = 0;
    size_t peak_start = 0;
    size_t reclaimed_start = 0;
    size_t retain_start = 0;
    size_t release_start = 0;
    litryn_result status;
    if (flat == NULL || out_result == NULL || flat->backend != LITRYN_AUTHORED_BACKEND_FLAT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Validate the canonical input before starting owned staging. */
    status = litryn_authored_result_check(flat);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (measurement != NULL)
    {
        *measurement = (litryn_authored_reuse_measurement){0};
    }
    status = litryn_reuse_store_domain_create(flat->allocator, &domain);
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_import_init(&import, flat->allocator);
    }
    if (status != LITRYN_OK)
    {
        litryn_reuse_store_domain_release(domain);
        return status;
    }
    allocation_start = domain->allocation_calls;
    live_start = domain->live_bytes;
    peak_start = domain->peak_bytes;
    reclaimed_start = domain->pages_reclaimed;
    retain_start = domain->retain_calls;
    release_start = domain->ownership_release_calls;
    domain->operation_active = true;
    domain->operation_peak_live = domain->live_bytes;
    status = litryn_reuse_import_root_shape(flat, &shape);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_source(flat, 0, &source_entry);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_import_children(domain, flat, &import, 0, source_entry.length, true,
                                              &shape, &source_mapping, &source_document,
                                              &source_content, measurement);
    }
    if (status == LITRYN_OK)
    {
        bool descendants_have_issues = false;
        for (size_t i = 0; i < import.items.length; ++i)
        {
            descendants_have_issues =
                descendants_have_issues || ((reuse_rope_item *)import.items.data)[i].subtree_issues;
        }
        status = litryn_reuse_import_create_header_page(
            domain, source_entry.length, import.items.length, descendants_have_issues,
            litryn_authored_handle_is_valid(shape.configuration)
                ? source_mapping[shape.configuration.index]
                : REUSE_REF_NONE,
            &header, &content_ref, &document_ref, measurement);
    }
    if (status == LITRYN_OK &&
        (!multiply_size(litryn_authored_result_node_count(flat), sizeof(*forward),
                        &forward_bytes) ||
         !multiply_size(import.names.length, sizeof(*name_values), &name_bytes) ||
         !multiply_size(domain->next_group_id, sizeof(*locator_values), &locator_bytes) ||
         !multiply_size(import.pages.length + (1u), sizeof(*all_pages), &page_bytes)))
    {
        status = LITRYN_ERROR_OVERFLOW;
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_allocate(flat->allocator, forward_bytes, alignof(reuse_ref), (void **)&forward);
    }
    if (status == LITRYN_OK && name_bytes != 0)
    {
        status = litryn_allocate(flat->allocator, name_bytes, alignof(litryn_u64),
                                 (void **)&name_values);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(flat->allocator, locator_bytes, alignof(litryn_u64),
                                 (void **)&locator_values);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(flat->allocator, locator_bytes, alignof(litryn_u64),
                                 (void **)&parent_values);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(flat->allocator, page_bytes, alignof(reuse_page *),
                                 (void **)&all_pages);
    }
    if (status == LITRYN_OK)
    {
        const size_t node_count = litryn_authored_result_node_count(flat);
        memcpy(forward, source_mapping, forward_bytes);

        forward[source_content.index] = content_ref;
        forward[source_document.index] = document_ref;

        for (size_t i = 0; i < node_count; ++i)
        {
            if (forward[i] == REUSE_REF_NONE)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
        }
        if (name_bytes != 0)
        {
            memcpy(name_values, import.names.data, name_bytes);
        }
        memset(locator_values, 0, locator_bytes);
        memset(parent_values, 0, locator_bytes);
        for (size_t i = 0; i < import.items.length; ++i)
        {
            const reuse_rope_item item = ((reuse_rope_item *)import.items.data)[i];
            for (litryn_u32 group_offset = 0; group_offset < item.group_count; ++group_offset)
            {
                locator_values[item.group + group_offset] = item.order_key;
            }
            reuse_rope_cursor cursor;
            reuse_rope_item nested;
            if (item.body && litryn_reuse_sequence_cursor_init(item.body, &cursor) == LITRYN_OK)
            {
                while (litryn_reuse_sequence_cursor_next(&cursor, &nested) == LITRYN_OK)
                {
                    for (litryn_u32 g = 0; g < nested.group_count; ++g)
                    {
                        locator_values[nested.group + g] = nested.order_key;
                        parent_values[nested.group + g] = item.order_key;
                    }
                }
            }
        }
        if (import.pages.length != 0)
        {
            memcpy(all_pages, import.pages.data, import.pages.length * sizeof(*all_pages));
        }

        all_pages[import.pages.length] = header;
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_result_allocate(domain, &result, &reuse);
    }
    /* Assemble retained catalog/maps/sequence, then check before publication. */
    if (status == LITRYN_OK)
    {
        reuse->source = source_entry;
        reuse->node_count = litryn_authored_result_node_count(flat);
        reuse->name_count = import.names.length;
        reuse->root = source_document;
        reuse->content = source_content;

        reuse->root_ref = document_ref;
        reuse->content_ref = content_ref;
        reuse->configuration_ref = litryn_authored_handle_is_valid(shape.configuration)
                                       ? forward[shape.configuration.index]
                                       : REUSE_REF_NONE;
        reuse->live_pages = import.pages.length + (1u);
        for (size_t i = 0; i < import.pages.length; ++i)
        {
            reuse_page *page = ((reuse_page **)import.pages.data)[i];
            reuse->catalog_node_capacity += page->node_count;
            reuse->catalog_name_capacity += page->name_count;
        }
        if (header != NULL)
        {
            reuse->catalog_node_capacity += header->node_count;
            reuse->catalog_name_capacity += header->name_count;
        }
        status = litryn_reuse_store_pv_build(domain, forward, reuse->node_count, REUSE_PV_VALUES,
                                             &reuse->forward_nodes);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_pv_build(domain, name_values, reuse->name_count,
                                             REUSE_PV_VALUES, &reuse->forward_names);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_build_catalog(domain, all_pages, reuse->live_pages, forward,
                                                  reuse->node_count, (reuse_ref *)name_values,
                                                  reuse->name_count, &reuse->catalog, measurement);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_pv_build(domain, locator_values, domain->next_group_id,
                                             REUSE_PV_VALUES, &reuse->locators);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_pv_build(domain, parent_values, domain->next_group_id,
                                             REUSE_PV_VALUES, &reuse->parents);
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_reuse_sequence_build(domain, (reuse_rope_item *)import.items.data,
                                        import.items.length, &reuse->root_children, measurement);
        reuse->tail_gap = import.tail_gap;
    }
    if (status == LITRYN_OK)
    {
        result->root = reuse->root;
        status = litryn_authored_reuse_result_check(result);
        if (status == LITRYN_OK)
        {
            if (measurement != NULL)
            {
                measurement->source_bytes = source_entry.length;
                measurement->live_nodes = reuse->node_count - reuse->node_holes;
                measurement->live_names = reuse->name_count;
                measurement->semantic_pages_live = reuse->live_pages;
                measurement->semantic_page_slots_live = reuse->node_count - reuse->node_holes;
                measurement->semantic_page_slots_unused =
                    reuse->catalog_node_capacity - (reuse->node_count - reuse->node_holes);
            }
            *out_result = result;
            result = NULL;
        }
    }
    litryn_authored_result_destroy(result);
    litryn_deallocate(flat->allocator, all_pages, page_bytes, alignof(reuse_page *));
    litryn_deallocate(flat->allocator, locator_values, locator_bytes, alignof(litryn_u64));
    litryn_deallocate(flat->allocator, parent_values, locator_bytes, alignof(litryn_u64));
    litryn_deallocate(flat->allocator, name_values, name_bytes, alignof(litryn_u64));
    litryn_deallocate(flat->allocator, forward, forward_bytes, alignof(reuse_ref));
    litryn_deallocate(flat->allocator, source_mapping,
                      litryn_authored_result_node_count(flat) * sizeof(*source_mapping),
                      alignof(reuse_ref));
    litryn_reuse_store_page_release(header);
    litryn_reuse_import_destroy(&import);
    if (domain != NULL)
    {
        capture_measurement(domain, measurement, allocation_start, live_start, peak_start,
                            reclaimed_start, retain_start, release_start);
    }
    litryn_reuse_store_domain_release(domain);
    return status;
}

static litryn_result replace_region(const litryn_authored_result *old_result,
                                    const litryn_authored_reuse_edit *edit,
                                    const litryn_authored_replacement_region *region,
                                    litryn_authored_result **out_result,
                                    litryn_authored_reuse_measurement *measurement)
{
    const litryn_authored_reuse_result *old;
    const litryn_text_transition *transition;
    const litryn_text_change *change;
    litryn_text_change envelope;
    size_t donor_base;
    size_t donor_end;
    litryn_authored_result *result = NULL;
    litryn_authored_reuse_result *reuse = NULL;
    reuse_import imported;
    reuse_ref *donor_mapping = NULL;
    litryn_authored_handle donor_document;
    litryn_authored_handle donor_content;
    litryn_authored_source_entry donor_source = {
        .id = {0},
        .revision = 0,
        .length = 0,
    };
    litryn_vector removed_nodes = {0};
    litryn_vector removed_names = {0};
    litryn_vector replacement_items = {0};
    reuse_rope *new_rope = NULL;
    reuse_page *header = NULL;
    reuse_ref new_content_ref = REUSE_REF_NONE;
    reuse_ref new_document_ref = REUSE_REF_NONE;
    size_t donor_mapping_bytes = 0;
    size_t old_child_total;
    size_t next_index;
    size_t previous_end = 0;
    size_t old_next_base = 0;
    size_t new_next_base = 0;
    size_t last_new_end = 0;
    size_t new_tail;
    size_t allocation_start;
    size_t live_start;
    size_t peak_start;
    size_t reclaimed_start;
    size_t retain_start;
    size_t release_start;
    litryn_result status;
    bool import_ready = false;
    /* Association and donor validation precede any staged ownership. */
    if (old_result == NULL || old_result->backend != LITRYN_AUTHORED_BACKEND_REUSE_PROOF ||
        old_result->reuse == NULL || edit == NULL || out_result == NULL ||
        edit->transition == NULL || edit->new_source == NULL ||
        !litryn_source_id_is_valid(edit->source_id) ||
        !litryn_source_id_equal(edit->source_id, old_result->reuse->source.id))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    old = old_result->reuse;
    transition = edit->transition;
    if (litryn_text_transition_validate(transition) != LITRYN_OK || transition->count != 1 ||
        transition->old_revision != old->source.revision ||
        transition->old_length != old->source.length ||
        litryn_source_revision(edit->new_source) != transition->new_revision ||
        litryn_source_length(edit->new_source) != transition->new_length)
    {
        return transition->old_revision != old->source.revision ? LITRYN_ERROR_REVISION_MISMATCH
                                                                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    change = &transition->changes[0];
    donor_base = 0;
    donor_end = change->new_length;
    if (region != NULL)
    {
        if (region->old_start > transition->old_length ||
            region->old_length > transition->old_length - region->old_start ||
            region->new_start != region->old_start || region->new_start > transition->new_length ||
            region->new_length > transition->new_length - region->new_start ||
            change->old_start < region->old_start ||
            change->old_start - region->old_start > region->old_length ||
            change->old_length > region->old_length - (change->old_start - region->old_start) ||
            region->old_length - change->old_length > SIZE_MAX - change->new_length ||
            region->new_length != region->old_length - change->old_length + change->new_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        envelope = (litryn_text_change){
            .old_start = region->old_start,
            .old_length = region->old_length,
            .new_length = region->new_length,
        };
        change = &envelope; /* Semantic envelope only; transition remains the actual transaction. */
        donor_base = region->new_start;
        donor_end = region->new_start + region->new_length;
    }
    old_child_total = old->root_children == NULL ? 0 : old->root_children->item_count;
    if (edit->old_child_index > old_child_total ||
        edit->old_child_count > old_child_total - edit->old_child_index)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (edit->replacement != NULL)
    {
        status = litryn_authored_result_check(edit->replacement);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    if (measurement != NULL)
    {
        *measurement = (litryn_authored_reuse_measurement){0};
    }
    allocation_start = old->domain->allocation_calls;
    live_start = old->domain->live_bytes;
    peak_start = old->domain->peak_bytes;
    reclaimed_start = old->domain->pages_reclaimed;
    retain_start = old->domain->retain_calls;
    release_start = old->domain->ownership_release_calls;
    old->domain->operation_active = true;
    old->domain->operation_peak_live = old->domain->live_bytes;
    status = litryn_reuse_sequence_local_summary_valid(old->root_children)
                 ? LITRYN_OK
                 : LITRYN_ERROR_INVALID_ARGUMENT;
    if (status == LITRYN_OK && measurement != NULL)
    {
        ++measurement->validation_summaries_visited;
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_import_init(&imported, old->domain->allocator);
    }
    if (status == LITRYN_OK)
    {
        import_ready = true;
        status = litryn_vector_init(&removed_nodes, old->domain->allocator, sizeof(reuse_ref),
                                    alignof(reuse_ref));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&removed_names, old->domain->allocator, sizeof(reuse_ref),
                                    alignof(reuse_ref));
    }
    /* Import once, retaining its mapping/pages until all replacement phases finish. */
    if (status == LITRYN_OK && edit->replacement != NULL)
    {
        if (edit->replacement->backend != LITRYN_AUTHORED_BACKEND_FLAT ||
            litryn_authored_result_source(edit->replacement, 0, &donor_source) != LITRYN_OK ||
            !litryn_source_id_equal(donor_source.id, edit->source_id) ||
            (region == NULL ? donor_source.length != change->new_length
                            : donor_source.length != transition->new_length ||
                                  donor_source.revision != transition->new_revision))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            status = litryn_reuse_import_children(old->domain, edit->replacement, &imported,
                                                  donor_base, donor_end, true, NULL, &donor_mapping,
                                                  &donor_document, &donor_content, measurement);
            if (status == LITRYN_OK &&
                multiply_size(litryn_authored_result_node_count(edit->replacement),
                              sizeof(*donor_mapping), &donor_mapping_bytes))
            {
                (void)donor_document;
                (void)donor_content;
            }
            else if (status == LITRYN_OK)
            {
                status = LITRYN_ERROR_OVERFLOW;
            }
        }
    }
    else if (status == LITRYN_OK && change->new_length != 0)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Prove neighboring source bounds against the actual transition. */
    if (status == LITRYN_OK && edit->old_child_index != 0)
    {
        reuse_rope_item previous;
        size_t prefix;
        status = litryn_reuse_sequence_get(old->root_children, edit->old_child_index - 1, &previous,
                                           &prefix);
        if (status == LITRYN_OK && (!add_size(prefix, previous.gap_before, &previous_end) ||
                                    !add_size(previous_end, previous.extent, &previous_end)))
        {
            status = LITRYN_ERROR_OVERFLOW;
        }
    }
    next_index = edit->old_child_index + edit->old_child_count;
    if (status == LITRYN_OK && edit->old_child_count != 0)
    {
        reuse_rope_item first;
        reuse_rope_item last;
        size_t first_prefix;
        size_t last_prefix;
        size_t first_base;
        size_t last_end;
        status = litryn_reuse_sequence_get(old->root_children, edit->old_child_index, &first,
                                           &first_prefix);
        if (status == LITRYN_OK)
        {
            status =
                litryn_reuse_sequence_get(old->root_children, next_index - 1, &last, &last_prefix);
        }
        if (status == LITRYN_OK &&
            (!add_size(first_prefix, first.gap_before, &first_base) ||
             !add_size(last_prefix, last.gap_before, &last_end) ||
             !add_size(last_end, last.extent, &last_end) ||
             (region == NULL ? first_base != change->old_start : first_base < change->old_start) ||
             change->old_length < last_end - change->old_start))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    else if (status == LITRYN_OK && change->old_start < previous_end)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK && next_index < old_child_total)
    {
        reuse_rope_item next;
        size_t prefix;
        status = litryn_reuse_sequence_get(old->root_children, next_index, &next, &prefix);
        if (status == LITRYN_OK &&
            (!add_size(prefix, next.gap_before, &old_next_base) ||
             change->old_start > old_next_base ||
             change->old_length > old_next_base - change->old_start ||
             litryn_text_transition_map_old(transition, old_next_base, next.extent,
                                            &new_next_base) != LITRYN_OK))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    else if (status == LITRYN_OK && (change->old_start > old->source.length ||
                                     change->old_length > old->source.length - change->old_start))
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Retain one unpublished snapshot; edit its catalog, placements and sequence. */
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_clone(old_result, &result, &reuse);
    }
    if (status == LITRYN_OK)
    {
        for (size_t i = 0; i < imported.pages.length; ++i)
        {
            status = litryn_reuse_store_catalog_add_page(
                reuse, ((reuse_page **)imported.pages.data)[i], measurement);
            if (status != LITRYN_OK)
            {
                break;
            }
        }
    }
    for (size_t i = 0; status == LITRYN_OK && i < edit->old_child_count; ++i)
    {
        reuse_rope_item item;
        status =
            litryn_reuse_sequence_get(old->root_children, edit->old_child_index + i, &item, NULL);
        if (status == LITRYN_OK && item.child == old->configuration_ref)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (status == LITRYN_OK)
        {
            status =
                litryn_reuse_query_collect_subtree(old, item.child, &removed_nodes, &removed_names);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_store_item_locators(reuse, &item, false, measurement);
        }
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&replacement_items, old->domain->allocator,
                                    sizeof(reuse_rope_item), alignof(reuse_rope_item));
    }
    if (status == LITRYN_OK && imported.items.length != 0)
    {
        status =
            litryn_vector_append(&replacement_items, imported.items.data, imported.items.length);
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_store_assign_order_keys(
                reuse, edit->old_child_index, edit->old_child_count,
                (reuse_rope_item *)replacement_items.data, replacement_items.length, measurement);
        }
        for (size_t i = 0; status == LITRYN_OK && i < replacement_items.length; ++i)
        {
            reuse_rope_item *item = &((reuse_rope_item *)replacement_items.data)[i];
            if (i == 0)
            {
                if (change->old_start < previous_end ||
                    !add_size(change->old_start - previous_end, item->gap_before,
                              &item->gap_before))
                {
                    status = LITRYN_ERROR_OVERFLOW;
                    break;
                }
            }
            if (status == LITRYN_OK)
            {
                status = litryn_reuse_store_item_locators(reuse, item, true, measurement);
            }
        }
    }
    if (status == LITRYN_OK)
    {
        if (replacement_items.length != 0)
        {
            size_t prefix_width = change->old_start;
            if (!add_size(prefix_width, change->new_length - imported.tail_gap, &last_new_end))
            {
                status = LITRYN_ERROR_OVERFLOW;
            }
        }
        else
        {
            last_new_end = previous_end;
        }
    }
    if (status == LITRYN_OK && next_index < old_child_total)
    {
        reuse_rope_item next;
        status = litryn_reuse_sequence_get(reuse->root_children, next_index, &next, NULL);
        if (status == LITRYN_OK && new_next_base >= last_new_end)
        {
            next.gap_before = new_next_base - last_new_end;
            status = litryn_vector_append(&replacement_items, &next, 1);
        }
        else if (status == LITRYN_OK)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        new_tail = old->tail_gap;
    }
    else if (status == LITRYN_OK)
    {
        if (transition->new_length >= last_new_end)
        {
            new_tail = transition->new_length - last_new_end;
        }
        else
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (status == LITRYN_OK)
    {
        const size_t remove_from_rope =
            edit->old_child_count + (next_index < old_child_total ? 1u : 0u);
        status = reuse->root_children == NULL
                     ? litryn_reuse_sequence_build(reuse->domain,
                                                   (reuse_rope_item *)replacement_items.data,
                                                   replacement_items.length, &new_rope, measurement)
                     : litryn_reuse_sequence_replace(
                           reuse->root_children, edit->old_child_index, remove_from_rope,
                           (reuse_rope_item *)replacement_items.data, replacement_items.length,
                           &new_rope, measurement);
    }
    /* Transfer the new root into staging and rebuild only the enclosing shell. */
    if (status == LITRYN_OK)
    {
        litryn_reuse_sequence_release(reuse->root_children);
        reuse->root_children = new_rope;
        new_rope = NULL;
        reuse->tail_gap = new_tail;
        reuse->source.revision = transition->new_revision;
        reuse->source.length = transition->new_length;
        status = litryn_reuse_import_create_header_page(
            reuse->domain, reuse->source.length,
            reuse->root_children == NULL ? 0 : reuse->root_children->item_count,
            reuse->root_children != NULL && reuse->root_children->has_issues,
            reuse->configuration_ref, &header, &new_content_ref, &new_document_ref, measurement);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_catalog_add_page(reuse, header, measurement);
    }
    /* Repair dense handles once across imported records and the new shell. */
    if (status == LITRYN_OK)
    {
        const reuse_ref old_header[2] = {old->content_ref, old->root_ref};
        status = litryn_vector_append(&removed_nodes, old_header, 2);
        if (status == LITRYN_OK)
        {
            /* Header refs are added after imported refs; handle values are
             * deliberately result-local and need not retain allocation order. */
            status = litryn_reuse_store_remap_names(
                reuse, (reuse_ref *)removed_names.data, removed_names.length,
                (reuse_ref *)imported.names.data, imported.names.length, measurement);
        }
        if (status == LITRYN_OK)
        {
            size_t added_count;
            size_t bytes;
            reuse_ref *added = NULL;
            if (!add_size(imported.nodes.length, 2, &added_count) ||
                !multiply_size(added_count, sizeof(*added), &bytes))
            {
                status = LITRYN_ERROR_OVERFLOW;
            }
            else
            {
                status = litryn_allocate(reuse->domain->allocator, bytes, alignof(reuse_ref),
                                         (void **)&added);
                if (status == LITRYN_OK)
                {
                    if (imported.nodes.length != 0)
                    {
                        memcpy(added, imported.nodes.data, imported.nodes.length * sizeof(*added));
                    }
                    added[imported.nodes.length] = new_content_ref;
                    added[imported.nodes.length + 1] = new_document_ref;
                    const reuse_handle_pair shell[2] = {
                        {.made = new_content_ref, .handle = old->content.index},
                        {.made = new_document_ref, .handle = old->root.index}};
                    status = litryn_reuse_store_remap_nodes(reuse, (reuse_ref *)removed_nodes.data,
                                                            removed_nodes.length, added,
                                                            added_count, shell, 2, measurement);
                }
                litryn_deallocate(reuse->domain->allocator, added, bytes, alignof(reuse_ref));
            }
        }
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_query_ref_to_public(reuse, new_content_ref, &reuse->content);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_query_ref_to_public(reuse, new_document_ref, &reuse->root);
    }
    if (status == LITRYN_OK)
    {
        reuse->content_ref = new_content_ref;
        reuse->root_ref = new_document_ref;
    }
    /* Check composed width, publish once, then release operation-local ownership. */
    if (status == LITRYN_OK)
    {
        size_t width = reuse->root_children == NULL ? 0 : reuse->root_children->source_width;
        if (!add_size(width, reuse->tail_gap, &width) || width != reuse->source.length)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            if (measurement != NULL)
            {
                measurement->source_bytes = reuse->source.length;
                measurement->live_nodes = reuse->node_count - reuse->node_holes;
                measurement->live_names = reuse->name_count;
                measurement->semantic_pages_live = reuse->live_pages;
                measurement->semantic_pages_shared =
                    old->live_pages >= measurement->catalog_entries_removed
                        ? old->live_pages - measurement->catalog_entries_removed
                        : 0;
                measurement->semantic_page_slots_live = reuse->node_count - reuse->node_holes;
                measurement->semantic_page_slots_unused =
                    reuse->catalog_node_capacity - (reuse->node_count - reuse->node_holes);
                measurement->validation_records_visited =
                    removed_nodes.length + imported.nodes.length + 2;
                measurement->validation_relations_visited = replacement_items.length + 2;
                measurement->validation_summaries_visited =
                    measurement->sequence_nodes_created + measurement->mapping_path_nodes_created;
                measurement->validation_boundaries_visited = 2;
            }
            result->root = reuse->root;
            *out_result = result;
            result = NULL;
        }
    }
    litryn_authored_result_destroy(result);
    litryn_reuse_store_page_release(header);
    litryn_reuse_sequence_release(new_rope);
    litryn_vector_destroy(&replacement_items);
    litryn_vector_destroy(&removed_names);
    litryn_vector_destroy(&removed_nodes);
    litryn_deallocate(old->domain->allocator, donor_mapping, donor_mapping_bytes,
                      alignof(reuse_ref));
    if (import_ready)
    {
        litryn_reuse_import_destroy(&imported);
    }
    capture_measurement(old->domain, measurement, allocation_start, live_start, peak_start,
                        reclaimed_start, retain_start, release_start);
    return status;
}

/* A ref's name record (a construct's, a binding's or a named node's), REUSE_REF_NONE none. */
static reuse_ref node_name(const litryn_authored_reuse_result *reuse, reuse_ref ref)
{
    reuse_view *view;
    reuse_node *node;
    if (litryn_reuse_query_lookup_node_ref(reuse, ref, &view, &node) != LITRYN_OK)
    {
        return REUSE_REF_NONE;
    }
    litryn_u32 local = LITRYN_AUTHORED_INDEX_NONE;
    if (node->payload_family == LITRYN_AUTHORED_PAYLOAD_CONSTRUCT)
    {
        local = node->payload.construct.name;
    }
    else if (node->payload_family == LITRYN_AUTHORED_PAYLOAD_BINDING ||
             node->payload_family == LITRYN_AUTHORED_PAYLOAD_NAMED)
    {
        local = node->payload.named.name;
    }
    return local == LITRYN_AUTHORED_INDEX_NONE ? REUSE_REF_NONE : make_ref(view->page->id, local);
}

/* Sets `handle`'s ref among `targets` (reuse_handle_ref), adding it when it has none. */
static litryn_result target_set(litryn_vector *targets, litryn_u32 handle, reuse_ref ref)
{
    reuse_handle_ref *pairs = targets->data;
    for (size_t i = 0; i < targets->length; ++i)
    {
        if (pairs[i].handle == handle)
        {
            pairs[i].ref = ref;
            return LITRYN_OK;
        }
    }
    const reuse_handle_ref pair = {.handle = handle, .ref = ref};
    return litryn_vector_append(targets, &pair, 1);
}

/* Current refs of the targets a node's entries, references and (with `children`) children name,
 * for copying it, added to `targets` where they have none. */
static litryn_result map_targets(const litryn_authored_result *result, litryn_authored_handle node,
                                 bool children, litryn_vector *targets)
{
    const litryn_authored_reuse_result *reuse = result->reuse;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, node, &info);
    for (size_t kind = 0; status == LITRYN_OK && kind < (children ? 3u : 2u); ++kind)
    {
        const size_t count = kind == 0   ? info.entry_count
                             : kind == 1 ? info.reference_count
                                         : info.child_count;
        for (size_t i = 0; status == LITRYN_OK && i < count; ++i)
        {
            litryn_authored_handle target;
            if (kind == 0)
            {
                litryn_authored_entry entry;
                status = litryn_authored_result_entry(result, node, i, &entry);
                target = entry.target;
            }
            else if (kind == 1)
            {
                litryn_authored_reference reference;
                status = litryn_authored_result_reference(result, node, i, &reference);
                target = reference.target;
            }
            else
            {
                status = litryn_authored_result_child(result, node, i, &target);
            }
            reuse_ref ref;
            reuse_view *view;
            reuse_node *ignored;
            if (status == LITRYN_OK && litryn_reuse_query_public_to_node_ref(
                                           reuse, target, &ref, &view, &ignored) != LITRYN_OK)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const reuse_handle_ref *pairs = targets->data;
            bool known = false;
            for (size_t k = 0; status == LITRYN_OK && !known && k < targets->length; ++k)
            {
                known = pairs[k].handle == target.index;
            }
            status =
                status == LITRYN_OK && !known ? target_set(targets, target.index, ref) : status;
        }
    }
    return status;
}

/* A made node, in its page though not yet given a handle; NULL when none. */
static reuse_node *made_node(const litryn_authored_reuse_result *reuse, reuse_ref ref,
                             reuse_view **out_view)
{
    reuse_view *view = catalog_get(reuse, ref_page(ref));
    *out_view = view;
    return view && ref_slot(ref) < view->page->node_count ? &page_nodes(view->page)[ref_slot(ref)]
                                                          : NULL;
}

static bool holds_lua_body(const reuse_view *view, const reuse_node *node)
{
    const reuse_origin *origins = page_origins(view->page) + node->origins.start;
    for (size_t i = 0; i < node->origins.count; ++i)
    {
        if (origins[i].role == LITRYN_AUTHORED_ORIGIN_LUA_BODY)
        {
            return true;
        }
    }
    return false;
}

/* The made subtree at `made` standing for the removed one at `was`, node for node in order, each
 * pair of one kind with as many children: each made node paired with its removed one's handle in
 * `pairs`. A subtree whose shapes differ anywhere pairs none. */
static litryn_result pair_subtree(const litryn_authored_reuse_result *old,
                                  const litryn_authored_reuse_result *reuse, reuse_ref made,
                                  reuse_ref was, litryn_vector *pairs, litryn_vector *stack)
{
    const size_t mark = pairs->length;
    stack->length = 0;
    const reuse_ref first[2] = {made, was};
    litryn_result status = litryn_vector_append(stack, first, 2);
    while (status == LITRYN_OK && stack->length != 0)
    {
        const reuse_ref *top = (const reuse_ref *)stack->data + stack->length - 2;
        const reuse_ref now = top[0];
        const reuse_ref then = top[1];
        stack->length -= 2;
        reuse_view *made_view;
        reuse_view *old_view;
        reuse_node *a;
        reuse_node *b;
        litryn_authored_handle handle;
        a = made_node(reuse, now, &made_view);
        status = a ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_query_lookup_node_ref(old, then, &old_view, &b);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_query_ref_to_public(old, then, &handle);
        }
        /* A story's body (its children in a sequence) is never an item's. */
        if (status != LITRYN_OK || a->kind != b->kind || a->children.count != b->children.count ||
            a->entries.count != b->entries.count || a->children.start == REUSE_BODY_CHILDREN ||
            b->children.start == REUSE_BODY_CHILDREN)
        {
            pairs->length = mark;
            return status == LITRYN_OK || status == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK
                                                                                  : status;
        }
        const reuse_handle_pair pair = {.made = now, .handle = handle.index};
        status = litryn_vector_append(pairs, &pair, 1);
        for (size_t i = 0; status == LITRYN_OK && i < a->children.count; ++i)
        {
            const reuse_ref next[2] = {page_children(made_view->page)[a->children.start + i],
                                       page_children(old_view->page)[b->children.start + i]};
            status = litryn_vector_append(stack, next, 2);
        }
        /* A call's values (a note's body among them), entry by entry. */
        for (size_t i = 0; status == LITRYN_OK && i < a->entries.count; ++i)
        {
            const reuse_entry *x = &page_entries(made_view->page)[a->entries.start + i];
            const reuse_entry *y = &page_entries(old_view->page)[b->entries.start + i];
            if (x->kind != y->kind ||
                (x->target == REUSE_REF_NONE) != (y->target == REUSE_REF_NONE))
            {
                pairs->length = mark;
                return LITRYN_OK;
            }
            const reuse_ref next[2] = {x->target, y->target};
            status = x->target == REUSE_REF_NONE ? LITRYN_OK : litryn_vector_append(stack, next, 2);
        }
    }
    return status;
}

/* The made nodes standing for removed ones, each with that one's handle, appended to `pairs`: the
 * four made again above the body (`fixed`), then each made item's subtree where it has the shape
 * of the item it replaces (pair_subtree), so that a paragraph made again in the shape it had keeps
 * its handles, which what was derived from it names (PUBLISHING "The paragraph-local edit").
 * *paired when every removed node has a made one standing for it and every made one a removed
 * one. */
/* A span of a body edit as it is replaced: its items and replacement, where its bytes stand
 * before the transition and after it, and the paragraphs imported from its replacement. */
typedef struct body_span
{
    size_t first, count;
    const litryn_authored_result *replacement;
    reuse_rope_item head;
    size_t region_start, region_end, new_start, new_end;
    reuse_import import;
    bool import_ready;
} body_span;

/* Every made node that stands for a removed one keeps its handle: the fixed ones, and in each
 * span whose made items are as many as it replaced, each item's subtree for the one it replaced.
 * *paired: every made node is so paired. */
static litryn_result pair_handles(const litryn_authored_reuse_result *old,
                                  const litryn_authored_reuse_result *reuse, size_t removed_count,
                                  size_t made_count, const reuse_handle_pair *fixed,
                                  size_t fixed_count, const reuse_rope *body,
                                  const body_span *spans, size_t span_count, litryn_vector *pairs,
                                  bool *paired)
{
    litryn_vector stack;
    *paired = false;
    litryn_result status =
        litryn_vector_init(&stack, old->domain->allocator, sizeof(reuse_ref), alignof(reuse_ref));
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_vector_append(pairs, fixed, fixed_count);
    bool each = true;
    for (size_t s = 0; status == LITRYN_OK && s < span_count; ++s)
    {
        const body_span *span = &spans[s];
        const reuse_rope_item *made_items = span->import.items.data;
        const bool same = span->import.items.length == span->count;
        each = each && same;
        for (size_t k = 0; status == LITRYN_OK && same && k < span->count; ++k)
        {
            reuse_rope_item item;
            status = litryn_reuse_sequence_get(body, span->first + k, &item, NULL);
            if (status == LITRYN_OK)
            {
                status = pair_subtree(old, reuse, made_items[k].child, item.child, pairs, &stack);
            }
        }
    }
    *paired =
        status == LITRYN_OK && each && made_count == removed_count && pairs->length == made_count;
    litryn_vector_destroy(&stack);
    return status;
}

/* Each span's place in the story's body and its bytes before and after the transition, its changes
 * its own: every change in one span, in order. */
static litryn_result body_spans_place(const litryn_text_transition *transition,
                                      const reuse_rope_item *story, size_t story_start,
                                      const litryn_authored_reuse_span *spans, size_t span_count,
                                      body_span *out, size_t *old_total, size_t *new_total)
{
    const size_t body_base = story_start + story->body_start;
    size_t next_change = 0;
    size_t old_before = 0; /* The bytes the changes before the span removed, and inserted. */
    size_t new_before = 0;
    for (size_t k = 0; k < span_count; ++k)
    {
        const litryn_authored_reuse_span *s = &spans[k];
        if (s->replacement == NULL || s->count == 0 || s->first > story->body->item_count ||
            s->count > story->body->item_count - s->first ||
            (k && s->first < spans[k - 1].first + spans[k - 1].count) || s->change_count == 0 ||
            s->change_first != next_change || s->change_count > transition->count - next_change)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        reuse_rope_item last;
        size_t head_prefix;
        size_t last_prefix;
        body_span *b = &out[k];
        litryn_result status =
            litryn_reuse_sequence_get(story->body, s->first, &b->head, &head_prefix);
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_sequence_get(story->body, s->first + s->count - 1, &last,
                                               &last_prefix);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        b->first = s->first;
        b->count = s->count;
        b->replacement = s->replacement;
        b->region_start = body_base + head_prefix + b->head.gap_before;
        b->region_end = body_base + last_prefix + last.gap_before + last.extent;
        size_t old_in = 0;
        size_t new_in = 0;
        for (size_t i = 0; i < s->change_count; ++i)
        {
            const litryn_text_change c = transition->changes[s->change_first + i];
            if (c.old_start < b->region_start || c.old_start > b->region_end ||
                c.old_length > b->region_end - c.old_start)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            old_in += c.old_length; /* Apart within the region: no overflow. */
            if (!add_size(new_in, c.new_length, &new_in))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
        }
        /* The changes before the span lie before its bytes. */
        if (old_before > b->region_start ||
            !add_size(b->region_start - old_before, new_before, &b->new_start) ||
            !add_size(b->region_end - old_before - old_in, new_before, &b->new_end) ||
            !add_size(b->new_end, new_in, &b->new_end))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        old_before += old_in;
        if (!add_size(new_before, new_in, &new_before))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        next_change += s->change_count;
    }
    if (next_change != transition->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *old_total = old_before;
    *new_total = new_before;
    return LITRYN_OK;
}

litryn_result litryn_authored_reuse_replace_body(const litryn_authored_result *old_result,
                                                 const litryn_authored_reuse_edit *edit,
                                                 const litryn_authored_reuse_span *spans,
                                                 size_t span_count,
                                                 litryn_authored_result **out_result,
                                                 litryn_authored_reuse_measurement *measurement)
{
    if (old_result == NULL || old_result->backend != LITRYN_AUTHORED_BACKEND_REUSE_PROOF ||
        old_result->reuse == NULL || edit == NULL || out_result == NULL ||
        edit->transition == NULL || edit->new_source == NULL ||
        !litryn_source_id_is_valid(edit->source_id) ||
        !litryn_source_id_equal(edit->source_id, old_result->reuse->source.id) || spans == NULL ||
        span_count == 0 || span_count > SIZE_MAX / sizeof(body_span))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_reuse_result *old = old_result->reuse;
    const litryn_text_transition *transition = edit->transition;
    if (litryn_text_transition_validate(transition) != LITRYN_OK ||
        transition->old_revision != old->source.revision ||
        transition->old_length != old->source.length ||
        litryn_source_revision(edit->new_source) != transition->new_revision ||
        litryn_source_length(edit->new_source) != transition->new_length)
    {
        return transition->old_revision != old->source.revision ? LITRYN_ERROR_REVISION_MISMATCH
                                                                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The story, and each span's body items and the bytes they span: its changes lie within. */
    reuse_rope_item story;
    size_t story_prefix;
    bool paired = false;
    litryn_result status =
        litryn_reuse_sequence_get(old->root_children, edit->old_child_index, &story, &story_prefix);
    if (status != LITRYN_OK || story.body == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t story_start = story_prefix + story.gap_before;
    for (size_t k = 0; k < span_count; ++k)
    {
        litryn_authored_source_entry donor_source;
        const litryn_authored_result *donor = spans[k].replacement;
        if (donor == NULL || donor->backend != LITRYN_AUTHORED_BACKEND_FLAT ||
            litryn_authored_result_source(donor, 0, &donor_source) != LITRYN_OK ||
            !litryn_source_id_equal(donor_source.id, edit->source_id) ||
            donor_source.length != transition->new_length ||
            donor_source.revision != transition->new_revision)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        status = litryn_authored_result_check(donor);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    body_span *parts = NULL;
    status = litryn_allocate(old->domain->allocator, span_count * sizeof(body_span),
                             alignof(body_span), (void **)&parts);
    if (status != LITRYN_OK)
    {
        return status;
    }
    memset(parts, 0, span_count * sizeof(body_span));
    size_t old_total = 0;
    size_t new_total = 0;
    status = body_spans_place(transition, &story, story_start, spans, span_count, parts, &old_total,
                              &new_total);
    if (status != LITRYN_OK)
    {
        litryn_deallocate(old->domain->allocator, parts, span_count * sizeof(body_span),
                          alignof(body_span));
        return status;
    }
    if (measurement != NULL)
    {
        *measurement = (litryn_authored_reuse_measurement){0};
    }
    const size_t allocation_start = old->domain->allocation_calls;
    const size_t live_start = old->domain->live_bytes;
    const size_t peak_start = old->domain->peak_bytes;
    const size_t reclaimed_start = old->domain->pages_reclaimed;
    const size_t retain_start = old->domain->retain_calls;
    const size_t release_start = old->domain->ownership_release_calls;
    old->domain->operation_active = true;
    old->domain->operation_peak_live = old->domain->live_bytes;

    litryn_authored_result *result = NULL;
    litryn_authored_reuse_result *reuse = NULL;
    reuse_import imported; /* Every span's nodes and names, the rebuilt construct's and body's. */
    bool import_ready = false;
    litryn_vector targets = {0}; /* reuse_handle_ref: the rebuilt construct's and body's. */
    reuse_ref construct_ref = REUSE_REF_NONE;
    reuse_ref body_ref = REUSE_REF_NONE;
    litryn_vector removed_nodes = {0};
    litryn_vector removed_names = {0};
    litryn_vector items = {0};
    litryn_vector pairs = {0}; /* reuse_handle_pair: made nodes keeping removed ones' handles. */
    reuse_rope *new_body = NULL;
    reuse_rope *new_root = NULL;
    reuse_page *header = NULL;
    reuse_ref new_content_ref = REUSE_REF_NONE;
    reuse_ref new_document_ref = REUSE_REF_NONE;
    size_t new_story_extent = 0;
    status = litryn_reuse_import_init(&imported, old->domain->allocator);
    import_ready = status == LITRYN_OK;
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&removed_nodes, old->domain->allocator, sizeof(reuse_ref),
                                    alignof(reuse_ref));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&pairs, old->domain->allocator, sizeof(reuse_handle_pair),
                                    alignof(reuse_handle_pair));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&removed_names, old->domain->allocator, sizeof(reuse_ref),
                                    alignof(reuse_ref));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&items, old->domain->allocator, sizeof(reuse_rope_item),
                                    alignof(reuse_rope_item));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&targets, old->domain->allocator, sizeof(reuse_handle_ref),
                                    alignof(reuse_handle_ref));
    }
    /* Each donor's paragraphs as body items, each with origin groups of its own. */
    size_t replaced_items = 0;
    size_t made_items = 0;
    for (size_t k = 0; status == LITRYN_OK && k < span_count; ++k)
    {
        body_span *part = &parts[k];
        status = litryn_reuse_import_init(&part->import, old->domain->allocator);
        part->import_ready = status == LITRYN_OK;
        reuse_ref *donor_mapping = NULL;
        litryn_authored_handle donor_document;
        litryn_authored_handle donor_content;
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_import_children(
                old->domain, part->replacement, &part->import, part->new_start, part->new_end,
                false, NULL, &donor_mapping, &donor_document, &donor_content, measurement);
        }
        if (donor_mapping)
        {
            litryn_deallocate(old->domain->allocator, donor_mapping,
                              litryn_authored_result_node_count(part->replacement) *
                                  sizeof(*donor_mapping),
                              alignof(reuse_ref));
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_append(&imported.nodes, part->import.nodes.data,
                                          part->import.nodes.length);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_append(&imported.names, part->import.names.data,
                                          part->import.names.length);
        }
        replaced_items += part->count;
        made_items += part->import.items.length;
        /* What keeps the story's own flags: no paragraph replaced or made has issues or is
         * incomplete. */
        for (size_t i = 0; status == LITRYN_OK && i < part->import.items.length; ++i)
        {
            const reuse_rope_item *made = (const reuse_rope_item *)part->import.items.data + i;
            if (made->subtree_issues || made->subtree_incomplete)
            {
                status = LITRYN_ERROR_LIMIT;
            }
        }
    }
    /* An edit that makes none (a paragraph emptied, say) leaves its bytes to the next item's
     * leading gap, or after the last item to the body's end; a body left with no item is lowered
     * in full. */
    if (status == LITRYN_OK && made_items == 0 && replaced_items == story.body->item_count)
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_clone(old_result, &result, &reuse);
    }
    for (size_t k = 0; status == LITRYN_OK && k < span_count; ++k)
    {
        for (size_t i = 0; status == LITRYN_OK && i < parts[k].count; ++i)
        {
            reuse_rope_item item;
            status = litryn_reuse_sequence_get(story.body, parts[k].first + i, &item, NULL);
            if (status == LITRYN_OK && (item.subtree_issues || item.subtree_incomplete))
            {
                status = LITRYN_ERROR_LIMIT;
            }
            if (status == LITRYN_OK)
            {
                status = litryn_reuse_query_collect_subtree(old, item.child, &removed_nodes,
                                                            &removed_names);
            }
            if (status == LITRYN_OK)
            {
                status = litryn_reuse_store_item_locators(reuse, &item, false, measurement);
            }
        }
        for (size_t i = 0; status == LITRYN_OK && i < parts[k].import.pages.length; ++i)
        {
            status = litryn_reuse_store_catalog_add_page(
                reuse, ((reuse_page **)parts[k].import.pages.data)[i], measurement);
        }
    }
    /* The new items in the body, keyed between their neighbours and located under the story: the
     * spans from the last, so each one's items stand at their place in the body as it was. */
    const reuse_rope *body_now = story.body;
    for (size_t k = span_count; status == LITRYN_OK && k-- > 0;)
    {
        const body_span *part = &parts[k];
        items.length = 0;
        status = litryn_vector_append(&items, part->import.items.data, part->import.items.length);
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_store_assign_body_keys(body_now, part->first, part->count,
                                                         items.data, items.length);
        }
        /* The replaced items' leading gap stays before what follows them: the first made item,
         * or with none made the next item, after the region's bytes. */
        size_t carried = 0;
        if (status == LITRYN_OK && items.length == 0)
        {
            carried = part->head.gap_before;
        }
        if (status == LITRYN_OK && items.length)
        {
            reuse_rope_item *made = items.data;
            if (!add_size(made[0].gap_before, part->head.gap_before, &made[0].gap_before))
            {
                status = LITRYN_ERROR_OVERFLOW;
            }
            for (size_t i = 0; status == LITRYN_OK && i < items.length; ++i)
            {
                for (litryn_u32 g = 0; status == LITRYN_OK && g < made[i].group_count; ++g)
                {
                    status = litryn_reuse_store_locator_set(
                        reuse, made[i].group + g, made[i].order_key, story.order_key, measurement);
                }
            }
        }
        size_t replaced = part->count;
        if (status == LITRYN_OK && part->first + part->count < body_now->item_count)
        {
            reuse_rope_item next;
            status = litryn_reuse_sequence_get(body_now, part->first + part->count, &next, NULL);
            if (status == LITRYN_OK &&
                (!add_size(next.gap_before, part->import.tail_gap, &next.gap_before) ||
                 !add_size(next.gap_before, carried, &next.gap_before)))
            {
                status = LITRYN_ERROR_OVERFLOW;
            }
            if (status == LITRYN_OK)
            {
                status = litryn_vector_append(&items, &next, 1);
                ++replaced;
            }
        }
        reuse_rope *replaced_body = NULL;
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_sequence_replace(body_now, part->first, replaced, items.data,
                                                   items.length, &replaced_body, measurement);
        }
        if (status == LITRYN_OK)
        {
            litryn_reuse_sequence_release(new_body);
            new_body = replaced_body;
            body_now = replaced_body;
        }
    }
    /* The story construct and its body Content, rebuilt as they are after the changes. */
    litryn_authored_handle construct;
    litryn_authored_handle body = litryn_authored_handle_null();
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_query_ref_to_public(old, story.child, &construct);
    }
    litryn_authored_node_info construct_info;
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(old_result, construct, &construct_info);
    }
    for (size_t i = 0; status == LITRYN_OK && i < construct_info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        status = litryn_authored_result_entry(old_result, construct, i, &entry);
        if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            body = entry.target;
            break;
        }
    }
    litryn_u32 page_id = 0;
    if (status == LITRYN_OK &&
        (!litryn_authored_handle_is_valid(body) || construct.index >= old->node_count ||
         body.index >= old->node_count))
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        status = map_targets(old_result, construct, true, &targets);
    }
    /* The body's children are the new body sequence's items (REUSE_BODY_CHILDREN). */
    if (status == LITRYN_OK)
    {
        status = map_targets(old_result, body, false, &targets);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_import_page_id(reuse->domain, &page_id);
    }
    if (status == LITRYN_OK)
    {
        construct_ref = make_ref(page_id, 0);
        body_ref = make_ref(page_id, 1);
        status = target_set(&targets, construct.index, construct_ref);
        status = status == LITRYN_OK ? target_set(&targets, body.index, body_ref) : status;
    }
    if (status == LITRYN_OK && !add_size(story.extent - old_total, new_total, &new_story_extent))
    {
        status = LITRYN_ERROR_OVERFLOW;
    }
    if (status == LITRYN_OK)
    {
        const litryn_authored_handle ancestors[2] = {construct, body};
        const size_t before = imported.nodes.length;
        status = litryn_reuse_import_rebuild(reuse->domain, old_result, ancestors, 2, targets.data,
                                             targets.length, transition, story.group, story_start,
                                             new_story_extent, 1, page_id, &imported, measurement);
        if (status == LITRYN_OK && imported.nodes.length != before + 2)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_catalog_add_page(
            reuse, ((reuse_page **)imported.pages.data)[imported.pages.length - 1], measurement);
    }
    if (status == LITRYN_OK)
    {
        const reuse_ref gone[2] = {story.child, make_ref(0, 0)};
        status = litryn_vector_append(&removed_nodes, gone, 1);
        reuse_ref old_body;
        reuse_view *view;
        reuse_node *ignored;
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_query_public_to_node_ref(old, body, &old_body, &view, &ignored);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_append(&removed_nodes, &old_body, 1);
        }
        const reuse_ref names[2] = {node_name(old, story.child), status == LITRYN_OK
                                                                     ? node_name(old, old_body)
                                                                     : REUSE_REF_NONE};
        for (size_t i = 0; status == LITRYN_OK && i < 2; ++i)
        {
            if (names[i] != REUSE_REF_NONE)
            {
                status = litryn_vector_append(&removed_names, &names[i], 1);
            }
        }
    }
    /* The story's root item with its new construct, body and extent. */
    if (status == LITRYN_OK)
    {
        reuse_rope_item updated = story;
        updated.child = construct_ref;
        updated.extent = new_story_extent;
        updated.body = new_body;
        status = litryn_reuse_sequence_replace(reuse->root_children, edit->old_child_index, 1,
                                               &updated, 1, &new_root, measurement);
    }
    if (status == LITRYN_OK)
    {
        litryn_reuse_sequence_release(reuse->root_children);
        reuse->root_children = new_root;
        new_root = NULL;
        reuse->source.revision = transition->new_revision;
        reuse->source.length = transition->new_length;
        status = litryn_reuse_import_create_header_page(
            reuse->domain, reuse->source.length, reuse->root_children->item_count,
            reuse->root_children->has_issues, reuse->configuration_ref, &header, &new_content_ref,
            &new_document_ref, measurement);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_catalog_add_page(reuse, header, measurement);
    }
    if (status == LITRYN_OK)
    {
        const reuse_ref old_header[2] = {old->content_ref, old->root_ref};
        status = litryn_vector_append(&removed_nodes, old_header, 2);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_remap_names(
            reuse, (reuse_ref *)removed_names.data, removed_names.length,
            (reuse_ref *)imported.names.data, imported.names.length, measurement);
    }
    if (status == LITRYN_OK)
    {
        const reuse_ref shell[2] = {new_content_ref, new_document_ref};
        status = litryn_vector_append(&imported.nodes, shell, 2);
    }
    for (size_t i = 0; status == LITRYN_OK && measurement && i < removed_nodes.length; ++i)
    {
        reuse_view *view;
        reuse_node *node;
        status = litryn_reuse_query_lookup_node_ref(old, ((const reuse_ref *)removed_nodes.data)[i],
                                                    &view, &node);
        measurement->lua_bodies_replaced += status == LITRYN_OK && holds_lua_body(view, node);
    }
    for (size_t i = 0; status == LITRYN_OK && measurement && i < imported.nodes.length; ++i)
    {
        reuse_view *view;
        const reuse_node *node =
            made_node(reuse, ((const reuse_ref *)imported.nodes.data)[i], &view);
        status = node ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
        measurement->lua_bodies_replaced += node && holds_lua_body(view, node);
    }
    if (status == LITRYN_OK)
    {
        const reuse_handle_pair fixed[4] = {{.made = construct_ref, .handle = construct.index},
                                            {.made = body_ref, .handle = body.index},
                                            {.made = new_content_ref, .handle = old->content.index},
                                            {.made = new_document_ref, .handle = old->root.index}};
        status = pair_handles(old, reuse, removed_nodes.length, imported.nodes.length, fixed, 4,
                              story.body, parts, span_count, &pairs, &paired);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_remap_nodes(
            reuse, (reuse_ref *)removed_nodes.data, removed_nodes.length,
            (reuse_ref *)imported.nodes.data, imported.nodes.length, pairs.data, pairs.length,
            measurement);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_query_ref_to_public(reuse, new_content_ref, &reuse->content);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_query_ref_to_public(reuse, new_document_ref, &reuse->root);
    }
    if (status == LITRYN_OK)
    {
        reuse->content_ref = new_content_ref;
        reuse->root_ref = new_document_ref;
        size_t width = reuse->root_children->source_width;
        if (!add_size(width, reuse->tail_gap, &width) || width != reuse->source.length)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (status == LITRYN_OK)
    {
        if (measurement != NULL)
        {
            measurement->source_bytes = reuse->source.length;
            measurement->live_nodes = reuse->node_count - reuse->node_holes;
            measurement->live_names = reuse->name_count;
            measurement->semantic_pages_live = reuse->live_pages;
            measurement->semantic_page_slots_live = reuse->node_count - reuse->node_holes;
            measurement->semantic_page_slots_unused =
                reuse->catalog_node_capacity - (reuse->node_count - reuse->node_holes);
            measurement->validation_records_visited = removed_nodes.length + imported.nodes.length;
            measurement->body_paired = paired;
        }
        result->root = reuse->root;
        *out_result = result;
        result = NULL;
    }
    litryn_authored_result_destroy(result);
    litryn_reuse_store_page_release(header);
    litryn_reuse_sequence_release(new_root);
    litryn_reuse_sequence_release(new_body);
    litryn_vector_destroy(&targets);
    litryn_vector_destroy(&pairs);
    litryn_vector_destroy(&items);
    litryn_vector_destroy(&removed_names);
    litryn_vector_destroy(&removed_nodes);
    if (import_ready)
    {
        litryn_reuse_import_destroy(&imported);
    }
    for (size_t k = 0; k < span_count; ++k)
    {
        if (parts[k].import_ready)
        {
            litryn_reuse_import_destroy(&parts[k].import);
        }
    }
    litryn_deallocate(old->domain->allocator, parts, span_count * sizeof(body_span),
                      alignof(body_span));
    capture_measurement(old->domain, measurement, allocation_start, live_start, peak_start,
                        reclaimed_start, retain_start, release_start);
    return status;
}

litryn_result litryn_authored_reuse_replace(const litryn_authored_result *old_result,
                                            const litryn_authored_reuse_edit *edit,
                                            litryn_authored_result **out_result,
                                            litryn_authored_reuse_measurement *measurement)
{
    return replace_region(old_result, edit, NULL, out_result, measurement);
}

typedef struct reuse_batch_import
{
    reuse_import imported;
    reuse_ref *mapping;
    size_t mapping_bytes;
    bool ready;
} reuse_batch_import;

static void batch_import_destroy(reuse_domain *domain, reuse_batch_import *import)
{
    if (import->ready)
    {
        litryn_reuse_import_destroy(&import->imported);
    }
    litryn_deallocate(domain->allocator, import->mapping, import->mapping_bytes,
                      alignof(reuse_ref));
    *import = (reuse_batch_import){0};
}

static litryn_result validate_batch_regions(const litryn_authored_reuse_result *old,
                                            const litryn_text_transition *transition,
                                            const litryn_authored_reuse_region_edit *regions,
                                            size_t count)
{
    size_t previous_child_end = 0;
    size_t previous_old_end = 0;
    size_t previous_new_end = 0;
    size_t expected_change = 0;
    size_t old_cursor = 0;
    size_t new_cursor = 0;
    const size_t child_total = old->root_children == NULL ? 0 : old->root_children->item_count;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_authored_reuse_region_edit *region = &regions[i];
        size_t removed = 0;
        size_t added = 0;
        size_t first_new_start = 0;
        if (region->old_child_index < previous_child_end || region->old_child_index > child_total ||
            region->old_child_count > child_total - region->old_child_index ||
            region->region.old_start < previous_old_end ||
            region->region.new_start < previous_new_end || region->change_count == 0 ||
            region->change_first != expected_change ||
            region->change_count > transition->count - region->change_first ||
            region->region.old_start > transition->old_length ||
            region->region.old_length > transition->old_length - region->region.old_start ||
            region->region.new_start > transition->new_length ||
            region->region.new_length > transition->new_length - region->region.new_start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t j = 0; j < region->change_count; ++j)
        {
            const litryn_text_change change = transition->changes[region->change_first + j];
            const size_t gap = change.old_start - old_cursor;
            size_t change_new_start;
            if (gap > SIZE_MAX - new_cursor || change.new_length > SIZE_MAX - new_cursor - gap)
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            change_new_start = new_cursor + gap;
            if (j == 0)
            {
                first_new_start = change_new_start;
            }
            if (change.old_start < region->region.old_start ||
                change.old_length >
                    region->region.old_start + region->region.old_length - change.old_start ||
                change_new_start < region->region.new_start ||
                change.new_length >
                    region->region.new_start + region->region.new_length - change_new_start ||
                removed > SIZE_MAX - change.old_length || added > SIZE_MAX - change.new_length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            removed += change.old_length;
            added += change.new_length;
            old_cursor = change.old_start + change.old_length;
            new_cursor = change_new_start + change.new_length;
        }
        {
            const litryn_text_change first = transition->changes[region->change_first];
            if (first.old_start - region->region.old_start > first_new_start ||
                region->region.new_start !=
                    first_new_start - (first.old_start - region->region.old_start))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        if (removed > region->region.old_length ||
            region->region.old_length - removed > SIZE_MAX - added ||
            region->region.new_length != region->region.old_length - removed + added)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        previous_child_end = region->old_child_index + region->old_child_count;
        previous_old_end = region->region.old_start + region->region.old_length;
        previous_new_end = region->region.new_start + region->region.new_length;
        expected_change += region->change_count;
    }
    return expected_change == transition->count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* One private batch publication. Each region is imported independently, while
 * catalogs, dense maps, headers, source placement, and publication are staged once. */
litryn_result litryn_authored_reuse_replace_regions(
    const litryn_authored_result *old_result, const litryn_text_transition *transition,
    litryn_source_id source_id, const litryn_source *new_source,
    const litryn_authored_reuse_region_edit *regions, size_t region_count,
    litryn_authored_result **out_result, litryn_authored_reuse_measurement *measurement)
{
    const litryn_authored_reuse_result *old;
    litryn_authored_result *result = NULL;
    litryn_authored_reuse_result *reuse = NULL;
    reuse_batch_import *imports = NULL;
    litryn_vector removed_nodes = {0};
    litryn_vector removed_names = {0};
    litryn_vector added_nodes = {0};
    litryn_vector added_names = {0};
    reuse_page *header = NULL;
    reuse_ref new_content_ref = REUSE_REF_NONE;
    reuse_ref new_document_ref = REUSE_REF_NONE;
    size_t imports_bytes = 0;
    size_t allocation_start;
    size_t live_start;
    size_t peak_start;
    size_t reclaimed_start;
    size_t retain_start;
    size_t release_start;
    size_t added_before = 0;
    size_t removed_before = 0;
    litryn_result status;
    /* Validate the batch against one actual source transition, including donors. */
    if (old_result == NULL || old_result->backend != LITRYN_AUTHORED_BACKEND_REUSE_PROOF ||
        old_result->reuse == NULL || transition == NULL || new_source == NULL || regions == NULL ||
        region_count == 0 || out_result == NULL || !litryn_source_id_is_valid(source_id) ||
        !litryn_source_id_equal(source_id, old_result->reuse->source.id))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    old = old_result->reuse;
    status = litryn_text_transition_validate(transition);
    if (status != LITRYN_OK || transition->old_revision != old->source.revision ||
        transition->old_length != old->source.length ||
        litryn_source_revision(new_source) != transition->new_revision ||
        litryn_source_length(new_source) != transition->new_length)
    {
        return transition->old_revision != old->source.revision ? LITRYN_ERROR_REVISION_MISMATCH
                                                                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = validate_batch_regions(old, transition, regions, region_count);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!multiply_size(region_count, sizeof(*imports), &imports_bytes))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (measurement != NULL)
    {
        *measurement = (litryn_authored_reuse_measurement){0};
    }
    allocation_start = old->domain->allocation_calls;
    live_start = old->domain->live_bytes;
    peak_start = old->domain->peak_bytes;
    reclaimed_start = old->domain->pages_reclaimed;
    retain_start = old->domain->retain_calls;
    release_start = old->domain->ownership_release_calls;
    old->domain->operation_active = true;
    old->domain->operation_peak_live = old->domain->live_bytes;
    status = litryn_allocate(old->domain->allocator, imports_bytes, alignof(reuse_batch_import),
                             (void **)&imports);
    if (status == LITRYN_OK)
    {
        memset(imports, 0, imports_bytes);
    }
#define INIT_REFS(vector) \
    do \
    { \
        if (status == LITRYN_OK) \
            status = litryn_vector_init(&(vector), old->domain->allocator, sizeof(reuse_ref), \
                                        alignof(reuse_ref)); \
    } while (0)
    INIT_REFS(removed_nodes);
    INIT_REFS(removed_names);
    INIT_REFS(added_nodes);
    INIT_REFS(added_names);
#undef INIT_REFS
    if (status == LITRYN_OK && !litryn_reuse_sequence_local_summary_valid(old->root_children))
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK && measurement != NULL)
    {
        ++measurement->validation_summaries_visited;
    }
    for (size_t i = 0; status == LITRYN_OK && i < region_count; ++i)
    {
        litryn_authored_handle donor_document;
        litryn_authored_handle donor_content;
        litryn_authored_source_entry donor_source = {
            .id = {0},
            .revision = 0,
            .length = 0,
        };
        const litryn_authored_result *donor = regions[i].replacement;
        if (donor == NULL || donor->backend != LITRYN_AUTHORED_BACKEND_FLAT)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        status = litryn_authored_result_check(donor);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_source(donor, 0, &donor_source);
        }
        if (status != LITRYN_OK)
        {
            break;
        }
        if (!litryn_source_id_equal(donor_source.id, source_id) ||
            donor_source.revision != transition->new_revision ||
            donor_source.length != transition->new_length)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        status = litryn_reuse_import_init(&imports[i].imported, old->domain->allocator);
        if (status != LITRYN_OK)
        {
            break;
        }
        imports[i].ready = true;
        status = litryn_reuse_import_children(
            old->domain, donor, &imports[i].imported, regions[i].region.new_start,
            regions[i].region.new_start + regions[i].region.new_length, true, NULL,
            &imports[i].mapping, &donor_document, &donor_content, measurement);
        if (status == LITRYN_OK && !multiply_size(litryn_authored_result_node_count(donor),
                                                  sizeof(reuse_ref), &imports[i].mapping_bytes))
        {
            status = LITRYN_ERROR_OVERFLOW;
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_append(&added_nodes, imports[i].imported.nodes.data,
                                          imports[i].imported.nodes.length);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_append(&added_names, imports[i].imported.names.data,
                                          imports[i].imported.names.length);
        }
        (void)donor_document;
        (void)donor_content;
    }
    for (size_t i = 0; status == LITRYN_OK && i < region_count; ++i)
    {
        for (size_t j = 0; status == LITRYN_OK && j < regions[i].old_child_count; ++j)
        {
            reuse_rope_item item;
            status = litryn_reuse_sequence_get(old->root_children, regions[i].old_child_index + j,
                                               &item, NULL);
            if (status == LITRYN_OK && item.child == old->configuration_ref)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (status == LITRYN_OK)
            {
                status = litryn_reuse_query_collect_subtree(old, item.child, &removed_nodes,
                                                            &removed_names);
            }
        }
    }
    if (status == LITRYN_OK)
    {
        /* All regions share one staging result and one final handle-remapping phase. */
        status = litryn_reuse_store_clone(old_result, &result, &reuse);
    }
    for (size_t i = 0; status == LITRYN_OK && i < region_count; ++i)
    {
        for (size_t j = 0; status == LITRYN_OK && j < imports[i].imported.pages.length; ++j)
        {
            status = litryn_reuse_store_catalog_add_page(
                reuse, ((reuse_page **)imports[i].imported.pages.data)[j], measurement);
        }
    }
    for (size_t i = 0; status == LITRYN_OK && i < region_count; ++i)
    {
        for (size_t j = 0; status == LITRYN_OK && j < regions[i].old_child_count; ++j)
        {
            reuse_rope_item item;
            status = litryn_reuse_sequence_get(old->root_children, regions[i].old_child_index + j,
                                               &item, NULL);
            if (status == LITRYN_OK)
            {
                status = litryn_reuse_store_item_locators(reuse, &item, false, measurement);
            }
        }
    }
    for (size_t i = 0; status == LITRYN_OK && i < region_count; ++i)
    {
        reuse_import *imported = &imports[i].imported;
        reuse_rope *next_rope = NULL;
        size_t current_index;
        size_t current_total;
        size_t prefix;
        size_t remove_count;
        size_t last_new_end;
        if (regions[i].old_child_index < removed_before ||
            regions[i].old_child_index - removed_before > SIZE_MAX - added_before)
        {
            status = LITRYN_ERROR_OVERFLOW;
            break;
        }
        current_index = regions[i].old_child_index - removed_before + added_before;
        current_total = reuse->root_children == NULL ? 0 : reuse->root_children->item_count;
        if (current_index > current_total ||
            regions[i].old_child_count > current_total - current_index)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        if (current_index == current_total)
        {
            prefix = reuse->root_children == NULL ? 0 : reuse->root_children->source_width;
        }
        else
        {
            reuse_rope_item ignored;
            status =
                litryn_reuse_sequence_get(reuse->root_children, current_index, &ignored, &prefix);
        }
        if (status == LITRYN_OK && imported->items.length != 0)
        {
            reuse_rope_item *items = imported->items.data;
            size_t desired_base;
            status = litryn_reuse_store_assign_order_keys(reuse, current_index,
                                                          regions[i].old_child_count, items,
                                                          imported->items.length, measurement);
            if (status == LITRYN_OK &&
                (!add_size(regions[i].region.new_start, items[0].gap_before, &desired_base) ||
                 desired_base < prefix))
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (status == LITRYN_OK)
            {
                items[0].gap_before = desired_base - prefix;
            }
            for (size_t j = 0; status == LITRYN_OK && j < imported->items.length; ++j)
            {
                status = litryn_reuse_store_item_locators(reuse, &items[j], true, measurement);
            }
            if (status == LITRYN_OK &&
                (!add_size(regions[i].region.new_start,
                           regions[i].region.new_length - imported->tail_gap, &last_new_end)))
            {
                status = LITRYN_ERROR_OVERFLOW;
            }
        }
        else
        {
            last_new_end = prefix;
        }
        remove_count = regions[i].old_child_count;
        if (status == LITRYN_OK && current_index + remove_count < current_total)
        {
            const size_t old_next = regions[i].old_child_index + regions[i].old_child_count;
            reuse_rope_item next;
            size_t old_prefix;
            size_t old_base;
            size_t new_base;
            status = litryn_reuse_sequence_get(old->root_children, old_next, &next, &old_prefix);
            if (status == LITRYN_OK && !add_size(old_prefix, next.gap_before, &old_base))
            {
                status = LITRYN_ERROR_OVERFLOW;
            }
            if (status == LITRYN_OK &&
                litryn_text_transition_map_old(transition, old_base, next.extent, &new_base) ==
                    LITRYN_OK)
            {
                if (new_base < last_new_end)
                {
                    status = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                else if (next.body && !litryn_reuse_sequence_retain(next.body))
                {
                    status = LITRYN_ERROR_LIMIT;
                }
                else
                {
                    /* An import's item holds its body: this one now as well. */
                    next.gap_before = new_base - last_new_end;
                    status = litryn_vector_append(&imported->items, &next, 1);
                    if (status != LITRYN_OK)
                    {
                        litryn_reuse_sequence_release(next.body);
                    }
                    ++remove_count;
                }
            }
        }
        if (status == LITRYN_OK)
        {
            status =
                reuse->root_children == NULL
                    ? litryn_reuse_sequence_build(reuse->domain, imported->items.data,
                                                  imported->items.length, &next_rope, measurement)
                    : litryn_reuse_sequence_replace(
                          reuse->root_children, current_index, remove_count, imported->items.data,
                          imported->items.length, &next_rope, measurement);
        }
        if (status == LITRYN_OK)
        {
            size_t imported_children;

            litryn_reuse_sequence_release(reuse->root_children);
            reuse->root_children = next_rope;
            next_rope = NULL;
            imported_children =
                imported->items.length - (remove_count - regions[i].old_child_count);
            if (!add_size(removed_before, regions[i].old_child_count, &removed_before) ||
                !add_size(added_before, imported_children, &added_before))
            {
                status = LITRYN_ERROR_OVERFLOW;
            }
        }
        litryn_reuse_sequence_release(next_rope);
    }
    if (status == LITRYN_OK)
    {
        const size_t width = reuse->root_children == NULL ? 0 : reuse->root_children->source_width;
        if (width > transition->new_length)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            reuse->tail_gap = transition->new_length - width;
            reuse->source.revision = transition->new_revision;
            reuse->source.length = transition->new_length;
            const bool descendant_issues =
                reuse->root_children != NULL && reuse->root_children->has_issues;

            status = litryn_reuse_import_create_header_page(
                reuse->domain, reuse->source.length,
                reuse->root_children == NULL ? 0 : reuse->root_children->item_count,
                descendant_issues, reuse->configuration_ref, &header, &new_content_ref,
                &new_document_ref, measurement);
        }
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_catalog_add_page(reuse, header, measurement);
    }
    /* Compose one shell and dense mapping for the entire batch. */
    if (status == LITRYN_OK)
    {
        const reuse_ref old_header[2] = {old->content_ref, old->root_ref};
        const size_t old_header_count = 2u;
        status = litryn_vector_append(&removed_nodes, old_header, old_header_count);
    }

    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_remap_names(reuse, removed_names.data, removed_names.length,
                                                added_names.data, added_names.length, measurement);
    }
    if (status == LITRYN_OK)
    {
        const reuse_ref new_header[2] = {new_content_ref, new_document_ref};
        const size_t new_header_count = 2u;
        status = litryn_vector_append(&added_nodes, new_header, new_header_count);
    }
    if (status == LITRYN_OK)
    {
        const reuse_handle_pair shell[2] = {{.made = new_content_ref, .handle = old->content.index},
                                            {.made = new_document_ref, .handle = old->root.index}};
        status = litryn_reuse_store_remap_nodes(reuse, removed_nodes.data, removed_nodes.length,
                                                added_nodes.data, added_nodes.length, shell, 2,
                                                measurement);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_query_ref_to_public(reuse, new_content_ref, &reuse->content);
    }

    if (status == LITRYN_OK)
    {
        status = litryn_reuse_query_ref_to_public(reuse, new_document_ref, &reuse->root);
    }
    if (status == LITRYN_OK)
    {
        reuse->content_ref = new_content_ref;
        reuse->root_ref = new_document_ref;
        if (measurement != NULL)
        {
            measurement->source_bytes = reuse->source.length;
            measurement->live_nodes = reuse->node_count - reuse->node_holes;
            measurement->live_names = reuse->name_count;
            measurement->semantic_pages_live = reuse->live_pages;
            measurement->semantic_pages_shared =
                old->live_pages >= measurement->catalog_entries_removed
                    ? old->live_pages - measurement->catalog_entries_removed
                    : 0;
            measurement->semantic_page_slots_live = reuse->node_count - reuse->node_holes;
            measurement->semantic_page_slots_unused =
                reuse->catalog_node_capacity - (reuse->node_count - reuse->node_holes);
            metric_add(&measurement->validation_records_visited, removed_nodes.length);
            metric_add(&measurement->validation_records_visited, added_nodes.length);
            metric_add(&measurement->validation_relations_visited, region_count);
            metric_add(&measurement->validation_relations_visited, region_count);
            metric_add(&measurement->validation_summaries_visited,
                       measurement->sequence_nodes_created);
            metric_add(&measurement->validation_summaries_visited,
                       measurement->mapping_path_nodes_created);
            metric_add(&measurement->validation_boundaries_visited, region_count);
            metric_add(&measurement->validation_boundaries_visited, region_count);
        }
        result->root = reuse->root;
        /* The sole external publication; all preceding roots were only staging. */
        *out_result = result;
        result = NULL;
    }
    litryn_authored_result_destroy(result);
    litryn_reuse_store_page_release(header);
    litryn_vector_destroy(&added_names);
    litryn_vector_destroy(&added_nodes);
    litryn_vector_destroy(&removed_names);
    litryn_vector_destroy(&removed_nodes);
    if (imports != NULL)
    {
        for (size_t i = 0; i < region_count; ++i)
        {
            batch_import_destroy(old->domain, &imports[i]);
        }
    }
    litryn_deallocate(old->domain->allocator, imports, imports_bytes, alignof(reuse_batch_import));
    capture_measurement(old->domain, measurement, allocation_start, live_start, peak_start,
                        reclaimed_start, retain_start, release_start);
    return status;
}
