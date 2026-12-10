#include "authored_plan_build.h"
#include "authored_wrapper.h"
#include <stdalign.h>
#include <stdint.h>
#include <string.h>

#define EDIT_PLAN_INLINE_EDITS 4u
/* DELETE evidence is deliberately bounded independently of general batches. */
#define DELETE_PROOF_MAX_EDITS 4u

struct litryn_authored_text_edit_plan
{
    litryn_allocator allocator;
    const litryn_source *source_identity; /* Lifetime/association token only. */
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    size_t allocation_size;
    size_t footprint_start, footprint_length;
    size_t edit_count, insert_length, predicted_length;
    litryn_authored_edit_disposition disposition;
    litryn_source_edit *edits;
    litryn_text_change *changes;
    unsigned char *insert;
    litryn_authored_plan_draft draft;
    unsigned char storage[];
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

static bool align_size(size_t value, size_t alignment, size_t *out)
{
    const size_t remainder = value % alignment;
    return remainder == 0 ? (*out = value, true) : add_size(value, alignment - remainder, out);
}

static void *plan_storage_at(litryn_authored_text_edit_plan *plan, size_t offset)
{
    return (void *)((unsigned char *)(void *)plan + offset);
}

static litryn_result allocate_counted(litryn_allocator allocator, size_t size, size_t alignment,
                                      void **out, litryn_authored_edit_measurement *measurement)
{
    litryn_result status = litryn_allocate(allocator, size, alignment, out);
    if (status == LITRYN_OK)
    {
        ++measurement->allocation_calls;
        if (size > SIZE_MAX - measurement->allocated_bytes)
        {
            litryn_deallocate(allocator, *out, size, alignment);
            return LITRYN_ERROR_OVERFLOW;
        }
        measurement->allocated_bytes += size;
    }
    return status;
}

typedef struct edit_comparison
{
    const unsigned char *insert;
    size_t offset, remaining;
    bool same;
} edit_comparison;

static litryn_result compare_edit_span(void *user, const unsigned char *bytes, size_t length)
{
    edit_comparison *comparison = user;
    if (length > comparison->remaining)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Visit the complete range even after a mismatch. A traversal error must
     * never become a prepared edit, and compared-byte work remains explicit. */
    if (memcmp(comparison->insert + comparison->offset, bytes, length) != 0)
    {
        comparison->same = false;
    }
    comparison->offset += length; /* Bounded by the original insertion length. */
    comparison->remaining -= length;
    return LITRYN_OK;
}

/* Owning planners prove current block order/coverage. Here validate the value
 * shape before publishing any plan, including zero-byte structural ranges. */
static bool post_endpoint_valid(litryn_authored_selection_role role,
                                litryn_authored_edit_affinity affinity)
{
    switch (role)
    {
        case LITRYN_AUTHORED_SELECTION_TEXT:
            return true;
        case LITRYN_AUTHORED_SELECTION_BEFORE_BLOCK:
        case LITRYN_AUTHORED_SELECTION_EMPTY_BLOCK:
            return affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        case LITRYN_AUTHORED_SELECTION_AFTER_BLOCK:
            return affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        default:
            return false;
    }
}

/* Copies all effective payloads into the final plan before returning; edit inputs
 * may refer to immutable literals or bounded construction-time storage. */
/* A document comment opens only at a line prefix (GRAMMAR). An edit must not
 * change whether retained text after it, or text it inserts, opens one: joining
 * a line onto a comment line, deleting the text before a mid-line --, or
 * inserting a line ending before it would silently change visible content.
 * Reads are bounded by adjacent horizontal whitespace plus two bytes. */
static litryn_result old_byte(const litryn_authored_plan_basis *basis, size_t at, int *out)
{
    unsigned char byte = 0;
    *out = -1;
    if (at >= basis->expected_length)
    {
        return LITRYN_OK;
    }
    const litryn_result status =
        litryn_source_copy(basis->source, basis->expected_revision, at, 1, &byte);
    *out = byte;
    return status;
}

/* Whether old[line start, at) is only horizontal whitespace (or the BOM). */
static litryn_result old_prefix(const litryn_authored_plan_basis *basis, size_t at, size_t floor,
                                int *out)
{
    for (size_t i = at; i != 0; --i)
    {
        int byte;
        if (i <= floor)
        {
            *out = -1; /* Another edit's replacement owns this line position. */
            return LITRYN_OK;
        }
        const litryn_result status = old_byte(basis, i - 1, &byte);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (byte != ' ' && byte != '\t')
        {
            unsigned char bom[3] = {0};
            *out = byte == '\n' || byte == '\r';
            if (!*out && i == 3 &&
                litryn_source_copy(basis->source, basis->expected_revision, 0, 3, bom) ==
                    LITRYN_OK &&
                bom[0] == 0xef && bom[1] == 0xbb && bom[2] == 0xbf)
            {
                *out = 1;
            }
            return LITRYN_OK;
        }
    }
    *out = 1;
    return LITRYN_OK;
}

static litryn_authored_plan_edit plan_edit_at(const void *edits, size_t i)
{
    return ((const litryn_authored_plan_edit *)edits)[i];
}

static litryn_authored_plan_edit source_edit_at(const void *edits, size_t i)
{
    const litryn_source_edit e = ((const litryn_source_edit *)edits)[i];
    return (litryn_authored_plan_edit){e.start, e.delete_length, e.insert, e.insert_length};
}

static litryn_result
comment_prefix_hazard(const litryn_authored_plan_basis *basis, const void *edits,
                      litryn_authored_plan_edit (*at_edit)(const void *, size_t), size_t count,
                      bool *out)
{
    *out = false;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_authored_plan_edit e = at_edit(edits, i);
        const litryn_authored_plan_edit previous = i == 0 ? e : at_edit(edits, i - 1);
        const size_t floor = i == 0 ? 0 : previous.start + previous.delete_length;
        /* New line state at the edit start; unknown is treated as a prefix. */
        int before;
        litryn_result status = old_prefix(basis, e.start, floor, &before);
        if (status != LITRYN_OK)
        {
            return status;
        }
        bool known = before >= 0;
        bool prefix = before != 0;
        bool dash = false;
        if (e.start > floor || (i == 0 && e.start != 0))
        {
            int c;
            status = old_byte(basis, e.start - 1, &c);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (c == '-')
            {
                int at_prefix;
                status = old_prefix(basis, e.start - 1, floor, &at_prefix);
                if (status != LITRYN_OK)
                {
                    return status;
                }
                dash = at_prefix != 0;
            }
        }
        for (size_t j = 0; j < e.insert_length; ++j)
        {
            const unsigned char c = e.insert[j];
            if (c == '-' && dash)
            {
                *out = true;
                return LITRYN_OK;
            }
            dash = prefix && c == '-';
            if (c == '\r' || c == '\n')
            {
                prefix = known = true;
            }
            else if (c != ' ' && c != '\t')
            {
                prefix = false;
                known = true;
            }
        }
        /* Retained text after the edit, up to the next edit. */
        const size_t end = e.start + e.delete_length;
        const size_t limit = i + 1 < count ? at_edit(edits, i + 1).start : basis->expected_length;
        size_t at = end;
        int c = -1;
        if (at < limit)
        {
            status = old_byte(basis, at, &c);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        if (dash && c == '-')
        {
            *out = true;
            return LITRYN_OK;
        }
        while (c == ' ' || c == '\t')
        {
            c = -1;
            if (++at < limit)
            {
                status = old_byte(basis, at, &c);
                if (status != LITRYN_OK)
                {
                    return status;
                }
            }
        }
        int next = -1;
        if (c == '-' && at + 1 < limit)
        {
            status = old_byte(basis, at + 1, &next);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        if (next != '-')
        {
            continue;
        }
        int retained;
        status = old_prefix(basis, end, 0, &retained);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!known || prefix != (retained != 0))
        {
            *out = true;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_source_comment_prefix_hazard(const litryn_source *source, litryn_u64 revision,
                                                  const litryn_source_edit *edits, size_t count,
                                                  bool *out)
{
    if (source == NULL || out == NULL || (count != 0 && edits == NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(source) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const litryn_authored_plan_basis basis = {.source = source,
                                              .expected_revision = revision,
                                              .expected_length = litryn_source_length(source)};
    for (size_t i = 0; i < count; ++i)
    {
        if (edits[i].start > basis.expected_length ||
            edits[i].delete_length > basis.expected_length - edits[i].start ||
            (edits[i].insert == NULL && edits[i].insert_length != 0) ||
            (i != 0 && edits[i].start < edits[i - 1].start + edits[i - 1].delete_length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return comment_prefix_hazard(&basis, edits, source_edit_at, count, out);
}

static litryn_result plan_batch(
    litryn_allocator allocator, litryn_authored_plan_basis basis,
    const litryn_authored_plan_edit *edits, size_t edit_count, size_t footprint_start,
    size_t footprint_end, size_t post_start, size_t post_length,
    litryn_authored_edit_affinity post_start_affinity,
    litryn_authored_edit_affinity post_end_affinity, litryn_authored_selection_role post_start_role,
    litryn_authored_selection_role post_end_role, litryn_authored_edit_measurement measurement,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement, litryn_authored_plan_edit *effective)
{
    litryn_authored_text_edit_plan *plan = NULL;
    size_t effective_count = 0;
    size_t insert_total = 0;
    size_t allocation_size;
    size_t predicted;
    size_t edits_offset = 0;
    size_t changes_offset = 0;
    size_t insert_offset = 0;
    size_t bytes;
    litryn_result status;
    /* Caller planners validate syntax/authored ownership and SourceId association.
     * Recheck source state here independently of whether equality needs any bytes. */
    if (!litryn_allocator_is_valid(allocator) || basis.source == NULL ||
        !litryn_source_id_is_valid(basis.source_id) || out_plan == NULL ||
        out_disposition == NULL || out_capability == NULL ||
        post_start_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        post_start_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS ||
        post_end_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        post_end_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS ||
        (!post_endpoint_valid(post_start_role, post_start_affinity) ||
         !post_endpoint_valid(post_end_role, post_end_affinity)) ||
        (post_length == 0 && post_start_role == LITRYN_AUTHORED_SELECTION_TEXT &&
         post_end_role == LITRYN_AUTHORED_SELECTION_TEXT &&
         post_start_affinity != post_end_affinity) ||
        (edit_count != 0 && edits == NULL) || footprint_end < footprint_start ||
        footprint_end > basis.expected_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(basis.source) != basis.expected_revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (litryn_source_length(basis.source) != basis.expected_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    predicted = basis.expected_length;
    for (size_t i = 0; i < edit_count; ++i)
    {
        const litryn_authored_plan_edit edit = edits[i];
        if ((edit.insert == NULL && edit.insert_length != 0) ||
            edit.start > basis.expected_length ||
            edit.delete_length > basis.expected_length - edit.start ||
            (i != 0 && (edit.start <= edits[i - 1].start ||
                        edit.start < edits[i - 1].start + edits[i - 1].delete_length)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (edit.delete_length > predicted ||
            edit.insert_length > SIZE_MAX - (predicted - edit.delete_length))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        predicted = predicted - edit.delete_length + edit.insert_length;
    }
    /* Bounds, ordering and predicted arithmetic above apply to every edit,
     * including empty, unequal-length and individually byte-identical edits. */
    for (size_t i = 0; i < edit_count; ++i)
    {
        const litryn_authored_plan_edit edit = edits[i];
        bool same = edit.delete_length == edit.insert_length;
        if (same && edit.delete_length != 0)
        {
            edit_comparison comparison = {
                .insert = edit.insert, .remaining = edit.insert_length, .same = true};
            status = litryn_source_visit(basis.source, basis.expected_revision, edit.start,
                                         edit.delete_length, compare_edit_span, &comparison);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (comparison.remaining != 0)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (!add_size(measurement.source_bytes_compared, comparison.offset,
                          &measurement.source_bytes_compared))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            same = comparison.same;
        }
        if (!same)
        {
            if (edit.insert_length > SIZE_MAX - insert_total)
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            effective[effective_count++] = edit;
            insert_total += edit.insert_length;
        }
    }
    if (effective_count != 0 && basis.expected_revision == UINT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    bool hazard = false;
    status = comment_prefix_hazard(&basis, effective, plan_edit_at, effective_count, &hazard);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (hazard)
    {
        *out_plan = NULL;
        *out_disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        *out_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        if (out_measurement != NULL)
        {
            *out_measurement = measurement;
        }
        return LITRYN_OK;
    }
    for (size_t i = 0; i < effective_count; ++i)
    {
        if (effective[i].insert_length != 0 && effective[i].insert == NULL)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (post_start > predicted || post_length > predicted - post_start ||
        effective_count > SIZE_MAX / sizeof(litryn_source_edit) ||
        effective_count > SIZE_MAX / sizeof(litryn_text_change) ||
        !align_size(sizeof(*plan), alignof(litryn_source_edit), &edits_offset) ||
        !add_size(edits_offset, effective_count * sizeof(litryn_source_edit), &bytes) ||
        !align_size(bytes, alignof(litryn_text_change), &changes_offset) ||
        !add_size(changes_offset, effective_count * sizeof(litryn_text_change), &bytes) ||
        !align_size(bytes, alignof(unsigned char), &insert_offset) ||
        !add_size(insert_offset, insert_total, &allocation_size))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    status = allocate_counted(allocator, allocation_size, alignof(litryn_authored_text_edit_plan),
                              (void **)&plan, &measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *plan = (litryn_authored_text_edit_plan){0};
    plan->allocator = allocator;
    plan->source_identity = basis.source;
    plan->source_id = basis.source_id;
    plan->expected_revision = basis.expected_revision;
    plan->expected_length = basis.expected_length;
    plan->allocation_size = allocation_size;
    plan->footprint_start = footprint_start;
    plan->footprint_length = footprint_end - footprint_start;
    plan->edit_count = effective_count;
    plan->insert_length = insert_total;
    plan->predicted_length = effective_count == 0 ? basis.expected_length : predicted;
    plan->disposition =
        effective_count == 0 ? LITRYN_AUTHORED_EDIT_NOOP : LITRYN_AUTHORED_EDIT_PREPARED;
    plan->edits = effective_count == 0 ? NULL : plan_storage_at(plan, edits_offset);
    plan->changes = effective_count == 0 ? NULL : plan_storage_at(plan, changes_offset);
    plan->insert = insert_total == 0 ? NULL : (unsigned char *)plan + insert_offset;
    plan->draft.measurement = measurement;
    plan->draft.measurement.emitted_edit_count = effective_count;
    plan->draft.measurement.emitted_insert_bytes = effective_count == 0 ? 0 : insert_total;
    if (insert_total != 0 && plan->insert == NULL)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t insert_at = 0;
    for (size_t i = 0; i < effective_count; ++i)
    {
        if (effective[i].insert_length != 0)
        {
            if (plan->insert == NULL)
            {
                litryn_authored_text_edit_plan_destroy(plan);
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            memcpy(plan->insert + insert_at, effective[i].insert, effective[i].insert_length);
        }
        plan->edits[i] = (litryn_source_edit){
            .start = effective[i].start,
            .delete_length = effective[i].delete_length,
            .insert = effective[i].insert_length == 0 ? NULL : plan->insert + insert_at,
            .insert_length = effective[i].insert_length,
        };
        plan->changes[i] = (litryn_text_change){
            .old_start = effective[i].start,
            .old_length = effective[i].delete_length,
            .new_length = effective[i].insert_length,
        };
        insert_at += effective[i].insert_length;
    }
    plan->draft.post_selection = (litryn_authored_edit_post_selection){
        .source_id = basis.source_id,
        .revision = effective_count == 0 ? basis.expected_revision : basis.expected_revision + 1,
        .start = post_start,
        .length = post_length,
        .start_affinity = post_start_affinity,
        .end_affinity = post_end_affinity,
        .roles = {post_start_role, post_end_role},
    };
    *out_plan = plan;
    *out_disposition = plan->disposition;
    *out_capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    if (out_measurement != NULL)
    {
        *out_measurement = plan->draft.measurement;
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_plan_batch(
    litryn_allocator allocator, litryn_authored_plan_basis basis,
    const litryn_authored_plan_edit *edits, size_t edit_count, size_t footprint_start,
    size_t footprint_end, size_t post_start, size_t post_length,
    litryn_authored_edit_affinity post_start_affinity,
    litryn_authored_edit_affinity post_end_affinity, litryn_authored_selection_role post_start_role,
    litryn_authored_selection_role post_end_role, litryn_authored_edit_measurement measurement,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    litryn_authored_plan_edit local[EDIT_PLAN_INLINE_EDITS];
    litryn_authored_plan_edit *effective = local;
    size_t bytes = 0;
    if (!litryn_allocator_is_valid(allocator) || (edit_count != 0 && edits == NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (edit_count > EDIT_PLAN_INLINE_EDITS)
    {
        if (edit_count > SIZE_MAX / sizeof(*effective))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        bytes = edit_count * sizeof(*effective);
        litryn_result status =
            allocate_counted(allocator, bytes, alignof(litryn_authored_plan_edit),
                             (void **)&effective, &measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    const litryn_result status = plan_batch(
        allocator, basis, edits, edit_count, footprint_start, footprint_end, post_start,
        post_length, post_start_affinity, post_end_affinity, post_start_role, post_end_role,
        measurement, out_plan, out_disposition, out_capability, out_measurement, effective);
    if (bytes != 0)
    {
        litryn_deallocate(allocator, effective, bytes, alignof(litryn_authored_plan_edit));
    }
    return status;
}

litryn_result litryn_authored_text_edit_plan_test_batch(
    litryn_allocator allocator, const litryn_authored_edit_test_batch *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    litryn_authored_plan_edit local[EDIT_PLAN_INLINE_EDITS];
    litryn_authored_plan_edit *edits = local;
    size_t bytes = 0;
    if (!litryn_allocator_is_valid(allocator) || request == NULL ||
        (request->edit_count != 0 && request->edits == NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (request->edit_count > EDIT_PLAN_INLINE_EDITS)
    {
        if (request->edit_count > SIZE_MAX / sizeof(*edits))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        bytes = request->edit_count * sizeof(*edits);
        litryn_result status =
            litryn_allocate(allocator, bytes, alignof(litryn_authored_plan_edit), (void **)&edits);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    for (size_t i = 0; i < request->edit_count; ++i)
    {
        edits[i] =
            (litryn_authored_plan_edit){request->edits[i].start, request->edits[i].delete_length,
                                        request->edits[i].insert, request->edits[i].insert_length};
    }
    const litryn_result status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){request->source, request->source_id,
                                     request->expected_revision, request->expected_length},
        edits, request->edit_count, request->footprint_start, request->footprint_end,
        request->post.start, request->post.length, request->post.start_affinity,
        request->post.end_affinity, request->roles[0], request->roles[1],
        (litryn_authored_edit_measurement){0}, out_plan, out_disposition, out_capability,
        out_measurement);
    if (bytes != 0)
    {
        litryn_deallocate(allocator, edits, bytes, alignof(litryn_authored_plan_edit));
    }
    return status;
}

litryn_result litryn_authored_plan_single(
    litryn_allocator allocator, litryn_authored_plan_basis basis, size_t edit_start,
    size_t edit_end, const unsigned char *insert, size_t insert_length, size_t caret_prefix,
    litryn_authored_edit_affinity caret_affinity, litryn_authored_edit_measurement measurement,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    size_t caret_position;
    litryn_authored_plan_edit edit;
    if (edit_end < edit_start || !add_size(edit_start, caret_prefix, &caret_position))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    edit = (litryn_authored_plan_edit){
        .start = edit_start,
        .delete_length = edit_end - edit_start,
        .insert = insert,
        .insert_length = insert_length,
    };
    return litryn_authored_plan_batch(
        allocator, basis, &edit, 1, edit_start, edit_end, caret_position, 0, caret_affinity,
        caret_affinity, LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, measurement,
        out_plan, out_disposition, out_capability, out_measurement);
}

static litryn_result validate_plan_proof(const litryn_authored_text_edit_plan *plan,
                                         const litryn_authored_result *proof_result,
                                         const litryn_authored_result *result,
                                         const litryn_source *source,
                                         const litryn_text_transition *transition)
{
    if (proof_result != result || plan->source_identity != source || transition == NULL ||
        plan->expected_revision == UINT64_MAX ||
        (transition->count != 0 && transition->changes == NULL) ||
        transition->old_revision != plan->expected_revision ||
        transition->new_revision != plan->expected_revision + 1 ||
        transition->old_length != plan->expected_length ||
        transition->new_length != plan->predicted_length || transition->count != plan->edit_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < plan->edit_count; ++i)
    {
        const litryn_text_change a = transition->changes[i];
        const litryn_text_change b = plan->changes[i];
        if (a.old_start != b.old_start || a.old_length != b.old_length ||
            a.new_length != b.new_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_text_edit_plan_literal_proof(
    const litryn_authored_text_edit_plan *plan, const litryn_authored_result *result,
    const litryn_source *source, const litryn_text_transition *transition, bool *out_literal)
{
    if (out_literal == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (plan == NULL || plan->draft.literal_insert_result == NULL)
    {
        *out_literal = false;
        return LITRYN_OK;
    }
    const litryn_result status =
        validate_plan_proof(plan, plan->draft.literal_insert_result, result, source, transition);
    if (status == LITRYN_OK)
    {
        *out_literal = true;
    }
    return status;
}

typedef struct proof_payload
{
    const unsigned char *bytes;
    size_t remaining, spans;
} proof_payload;

static litryn_result compare_proof_payload(void *user, const unsigned char *bytes, size_t length)
{
    proof_payload *p = user;
    if (length > p->remaining || memcmp(p->bytes, bytes, length) != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    p->bytes += length;
    p->remaining -= length;
    if (p->spans != SIZE_MAX)
    {
        ++p->spans;
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_text_edit_plan_region_proof(
    const litryn_authored_text_edit_plan *plan, const litryn_authored_result *result,
    const litryn_source *source, const litryn_text_transition *transition, bool *out_present,
    litryn_authored_paragraph_region *out_region, size_t *out_bytes, size_t *out_spans)
{
    if (out_present == NULL || out_region == NULL || out_bytes == NULL || out_spans == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_present = false;
    *out_bytes = *out_spans = 0;
    if (plan == NULL || plan->draft.region_result == NULL)
    {
        return LITRYN_OK;
    }
    litryn_authored_paragraph_region region = plan->draft.region;
    if (!((region.old_count == 1 && (region.new_count == 1 || region.new_count == 2)) ||
          (region.old_count == 2 && region.new_count == 1)) ||
        plan->disposition != LITRYN_AUTHORED_EDIT_PREPARED || plan->edit_count == 0 ||
        validate_plan_proof(plan, plan->draft.region_result, result, source, transition) !=
            LITRYN_OK ||
        litryn_text_transition_validate(transition) != LITRYN_OK ||
        litryn_source_revision(source) != transition->new_revision ||
        litryn_source_length(source) != transition->new_length)
    {
        return LITRYN_OK;
    }
    size_t old_end = 0;
    size_t new_end = 0;
    size_t bytes = 0;
    size_t spans = 0;
    for (size_t i = 0; i < plan->edit_count; ++i)
    {
        const litryn_source_edit edit = plan->edits[i];
        const litryn_text_change change = transition->changes[i];
        if (edit.start != change.old_start || edit.delete_length != change.old_length ||
            edit.insert_length != change.new_length || (edit.insert_length && edit.insert == NULL))
        {
            return LITRYN_OK;
        }
        const size_t start = new_end + (edit.start - old_end);
        new_end = start + edit.insert_length;
        old_end = edit.start + edit.delete_length;
        proof_payload payload = {.bytes = edit.insert, .remaining = edit.insert_length};
        const litryn_result status =
            litryn_source_visit(source, transition->new_revision, start, edit.insert_length,
                                compare_proof_payload, &payload);
        if (status == LITRYN_ERROR_INVALID_ARGUMENT || payload.remaining != 0)
        {
            return LITRYN_OK;
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        bytes += edit.insert_length;
        spans = payload.spans > SIZE_MAX - spans ? SIZE_MAX : spans + payload.spans;
    }
    const size_t start = plan->edits[0].start;
    if (plan->footprint_start != start || plan->footprint_length != old_end - start)
    {
        return LITRYN_OK;
    }
    region.envelope = (litryn_text_change){start, old_end - start, new_end - start};
    *out_region = region;
    *out_bytes = bytes;
    *out_spans = spans;
    *out_present = true;
    return LITRYN_OK;
}

litryn_result litryn_authored_text_edit_plan_test_region(litryn_authored_text_edit_plan *plan,
                                                         size_t field)
{
    if (plan == NULL || plan->draft.region_result == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_paragraph_region *r = &plan->draft.region;
    switch (field)
    {
        case 0:
            r->owners[0].index ^= UINT32_MAX;
            break;
        case 1:
            r->old_count ^= 4u;
            break;
        case 2:
            r->new_count ^= 4u;
            break;
        case 3:
            r->publication ^= 1u;
            break;
        case 4:
            r->owners[1].index ^= UINT32_MAX;
            break;
        default:
            return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

bool litryn_authored_replacement_proof_valid(const litryn_authored_replacement_proof *p,
                                             litryn_authored_source_entry old_source,
                                             litryn_authored_source_entry new_source)
{
    if (p == NULL || old_source.revision == UINT64_MAX ||
        new_source.revision != old_source.revision + 1 ||
        !litryn_source_id_equal(old_source.id, new_source.id) ||
        !litryn_source_id_equal(p->post.source_id, new_source.id) ||
        p->post.revision != new_source.revision || p->selection.length == 0 ||
        p->post.length != 0 || p->selection.start_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        p->selection.end_affinity != LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS ||
        p->post.start_affinity != LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS ||
        p->post.end_affinity != p->post.start_affinity ||
        !litryn_authored_handle_is_valid(p->text) || !litryn_authored_handle_is_valid(p->body))
    {
        return false;
    }
    const litryn_text_change c = p->change;
    if (p->body_origin.source_entry != 0 || p->body_origin.start > old_source.length ||
        p->body_origin.length > old_source.length - p->body_origin.start ||
        p->paragraph.source_entry != 0 || p->paragraph.start < p->body_origin.start ||
        p->paragraph.start > p->body_origin.start + p->body_origin.length ||
        p->paragraph.length > p->body_origin.start + p->body_origin.length - p->paragraph.start ||
        p->literal.source_entry != 0 || p->literal.start < p->paragraph.start ||
        p->literal.start - p->paragraph.start > p->paragraph.length ||
        p->literal.length > p->paragraph.length - (p->literal.start - p->paragraph.start) ||
        p->selection.start < p->literal.start ||
        p->selection.start - p->literal.start > p->literal.length ||
        p->selection.length > p->literal.length - (p->selection.start - p->literal.start) ||
        c.old_start < p->paragraph.start ||
        c.old_start - p->paragraph.start > p->paragraph.length ||
        c.old_length > p->paragraph.length - (c.old_start - p->paragraph.start) ||
        c.old_start > p->selection.start ||
        p->retained_prefix != p->selection.start - c.old_start ||
        p->retained_prefix > c.old_length ||
        p->selection.length > c.old_length - p->retained_prefix ||
        p->retained_suffix != c.old_length - p->retained_prefix - p->selection.length ||
        c.new_length == 0 || c.new_length > SIZE_MAX - (old_source.length - c.old_length) ||
        new_source.length != old_source.length - c.old_length + c.new_length ||
        p->inserted_prefix > c.new_length || p->inserted_replacement == 0 ||
        p->inserted_replacement > c.new_length - p->inserted_prefix ||
        c.old_start > new_source.length || c.new_length > new_source.length - c.old_start ||
        p->post.start != c.old_start + p->inserted_prefix + p->inserted_replacement)
    {
        return false;
    }
    return true;
}

litryn_result litryn_authored_text_edit_plan_replacement_proof(
    const litryn_authored_text_edit_plan *plan, const litryn_authored_result *result,
    const litryn_source *source, const litryn_text_transition *transition, bool *out_present,
    litryn_authored_replacement_proof *out_proof, size_t *out_bytes, size_t *out_spans)
{
    if (out_present == NULL || out_proof == NULL || out_bytes == NULL || out_spans == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (plan == NULL || plan->draft.replacement_result == NULL)
    {
        *out_present = false;
        *out_bytes = *out_spans = 0;
        return LITRYN_OK;
    }
    litryn_result status =
        validate_plan_proof(plan, plan->draft.replacement_result, result, source, transition);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_authored_replacement_proof p = plan->draft.replacement;
    if (plan->disposition != LITRYN_AUTHORED_EDIT_PREPARED || plan->edit_count != 1 ||
        litryn_source_revision(source) != transition->new_revision ||
        litryn_source_length(source) != transition->new_length ||
        !litryn_authored_replacement_proof_valid(
            &p,
            (litryn_authored_source_entry){plan->source_id, plan->expected_revision,
                                           plan->expected_length},
            (litryn_authored_source_entry){plan->source_id, transition->new_revision,
                                           transition->new_length}) ||
        p.change.old_start != plan->edits[0].start ||
        p.change.old_length != plan->edits[0].delete_length ||
        p.change.new_length != plan->edits[0].insert_length ||
        plan->footprint_start != p.change.old_start ||
        plan->footprint_length != p.change.old_length ||
        p.post.start != plan->draft.post_selection.start ||
        p.post.length != plan->draft.post_selection.length ||
        p.post.start_affinity != plan->draft.post_selection.start_affinity ||
        p.post.end_affinity != plan->draft.post_selection.end_affinity)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    proof_payload payload = {.bytes = plan->edits[0].insert, .remaining = p.change.new_length};
    status = litryn_source_visit(source, transition->new_revision, p.change.old_start,
                                 p.change.new_length, compare_proof_payload, &payload);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (payload.remaining != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_present = true;
    *out_proof = p;
    *out_bytes = p.change.new_length;
    *out_spans = payload.spans;
    return LITRYN_OK;
}

bool litryn_authored_wrapper_proof_valid(const litryn_authored_wrapper_proof *proof,
                                         litryn_authored_source_entry old_source,
                                         litryn_authored_source_entry new_source)
{
    litryn_authored_wrapper_facts shape;
    if (proof == NULL || !litryn_authored_wrapper_description(proof->kind, &shape) ||
        memcmp(proof->opening, shape.opening, shape.opening_length) != 0 ||
        old_source.revision == UINT64_MAX || new_source.revision != old_source.revision + 1 ||
        !litryn_source_id_equal(old_source.id, new_source.id) ||
        !litryn_source_id_equal(proof->post.source_id, new_source.id) ||
        proof->post.revision != new_source.revision || proof->selection.length == 0 ||
        proof->post.length != proof->selection.length ||
        proof->post.start_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        proof->post.end_affinity != LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS ||
        proof->paragraph.source_entry != 0 || proof->paragraph.start > old_source.length ||
        proof->paragraph.length > old_source.length - proof->paragraph.start ||
        !litryn_authored_handle_is_valid(proof->text))
    {
        return false;
    }
    const litryn_text_transition t = {.old_revision = old_source.revision,
                                      .new_revision = new_source.revision,
                                      .old_length = old_source.length,
                                      .new_length = new_source.length,
                                      .changes = proof->changes,
                                      .count = 2};
    if (litryn_text_transition_validate(&t) != LITRYN_OK)
    {
        return false;
    }
    const litryn_text_change a = proof->changes[0];
    const litryn_text_change b = proof->changes[1];
    const size_t old_end = b.old_start + b.old_length;
    size_t new_end;
    size_t retained_start;
    if (!add_size(a.old_start, a.new_length, &retained_start) ||
        !add_size(retained_start, b.old_start - (a.old_start + a.old_length), &new_end) ||
        !add_size(new_end, b.new_length, &new_end))
    {
        return false;
    }
    if (a.old_start < proof->paragraph.start ||
        old_end - proof->paragraph.start > proof->paragraph.length ||
        proof->selection.start != a.old_start + a.old_length ||
        proof->selection.length != b.old_start - proof->selection.start ||
        proof->post.start != retained_start || proof->envelope.old_start != a.old_start ||
        proof->envelope.old_length != old_end - a.old_start ||
        proof->envelope.new_length != new_end - a.old_start)
    {
        return false;
    }
    if (proof->state == LITRYN_AUTHORED_EDIT_WRAPPER_ON)
    {
        return a.old_length == 0 && b.old_length == 0 && a.new_length == shape.opening_length &&
               b.new_length == 1 && proof->payload_length == shape.opening_length + 1 &&
               memcmp(proof->payload, shape.opening, shape.opening_length) == 0 &&
               proof->payload[shape.opening_length] == '}';
    }
    if (proof->state != LITRYN_AUTHORED_EDIT_WRAPPER_OFF || a.old_length != shape.opening_length ||
        a.new_length != 0)
    {
        return false;
    }
    return (b.old_length == 1 && b.new_length == 0 && proof->payload_length == 0) ||
           (b.old_length == 2 && b.new_length == 2 && proof->payload_length == 2 &&
            memcmp(proof->payload, "\\.", 2) == 0);
}

litryn_result litryn_authored_text_edit_plan_wrapper_proof(
    const litryn_authored_text_edit_plan *plan, const litryn_authored_result *result,
    const litryn_source *source, const litryn_text_transition *transition, bool *out_present,
    litryn_authored_wrapper_proof *out_proof, size_t *out_bytes, size_t *out_spans)
{
    if (out_present == NULL || out_proof == NULL || out_bytes == NULL || out_spans == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (plan == NULL || plan->draft.wrapper_result == NULL)
    {
        *out_present = false;
        *out_bytes = *out_spans = 0;
        return LITRYN_OK;
    }
    litryn_result status =
        validate_plan_proof(plan, plan->draft.wrapper_result, result, source, transition);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_text_transition_validate(transition);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_wrapper_proof proof = plan->draft.wrapper;
    const litryn_authored_edit_post_selection post = plan->draft.post_selection;
    if (plan->edit_count != 2 || plan->disposition != LITRYN_AUTHORED_EDIT_PREPARED ||
        litryn_source_revision(source) != transition->new_revision ||
        litryn_source_length(source) != transition->new_length ||
        !litryn_source_id_equal(post.source_id, plan->source_id) ||
        post.revision != transition->new_revision || post.length == 0 ||
        post.start > transition->new_length || post.length > transition->new_length - post.start ||
        post.start_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        post.end_affinity != LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t old_end = 0;
    size_t new_end = 0;
    size_t inspected = 0;
    size_t spans = 0;
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_source_edit edit = plan->edits[i];
        const litryn_text_change change = transition->changes[i];
        if (edit.start != change.old_start || edit.delete_length != change.old_length ||
            edit.insert_length != change.new_length ||
            edit.insert_length > sizeof(proof.payload) - inspected)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t start;
        if (!add_size(new_end, edit.start - old_end, &start) ||
            !add_size(start, edit.insert_length, &new_end))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        old_end = edit.start + edit.delete_length;
        proof_payload payload = {.bytes = edit.insert, .remaining = edit.insert_length};
        status = litryn_source_visit(source, post.revision, start, edit.insert_length,
                                     compare_proof_payload, &payload);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (payload.remaining != 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (edit.insert_length != 0)
        {
            memcpy(proof.payload + inspected, edit.insert, edit.insert_length);
        }
        inspected += edit.insert_length;
        spans = payload.spans > SIZE_MAX - spans ? SIZE_MAX : spans + payload.spans;
        proof.changes[i] = change;
    }
    const size_t retained_start = proof.changes[0].old_start + proof.changes[0].old_length;
    if (retained_start != proof.selection.start ||
        proof.changes[1].old_start - retained_start != proof.selection.length ||
        post.start != proof.changes[0].old_start + proof.changes[0].new_length ||
        post.length != proof.selection.length ||
        plan->footprint_start != proof.changes[0].old_start ||
        plan->footprint_length != old_end - plan->footprint_start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    proof.envelope = (litryn_text_change){.old_start = plan->footprint_start,
                                          .old_length = plan->footprint_length,
                                          .new_length = new_end - plan->footprint_start};
    proof.post = post;
    proof.payload_length = inspected;
    if (!litryn_authored_wrapper_proof_valid(
            &proof,
            (litryn_authored_source_entry){.id = plan->source_id,
                                           .revision = plan->expected_revision,
                                           .length = plan->expected_length},
            (litryn_authored_source_entry){.id = plan->source_id,
                                           .revision = post.revision,
                                           .length = plan->predicted_length}))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_proof = proof;
    *out_present = true;
    *out_bytes = inspected;
    *out_spans = spans;
    return LITRYN_OK;
}

litryn_result litryn_authored_text_edit_plan_deletion_proof(
    const litryn_authored_text_edit_plan *plan, const litryn_authored_result *result,
    const litryn_source *source, const litryn_text_transition *transition, bool *out_deletion,
    litryn_authored_handle *out_owner, size_t *out_payload_bytes, size_t *out_payload_spans)
{
    if (out_deletion == NULL || out_owner == NULL || out_payload_bytes == NULL ||
        out_payload_spans == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (plan == NULL || plan->draft.deletion_result == NULL)
    {
        *out_deletion = false;
        *out_owner = litryn_authored_handle_null();
        *out_payload_bytes = 0;
        *out_payload_spans = 0;

        return LITRYN_OK;
    }
    if (plan->edit_count == 0 || plan->edit_count > DELETE_PROOF_MAX_EDITS)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status =
        validate_plan_proof(plan, plan->draft.deletion_result, result, source, transition);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_authored_edit_post_selection post = plan->draft.post_selection;
    if (plan->disposition != LITRYN_AUTHORED_EDIT_PREPARED ||
        litryn_source_revision(source) != transition->new_revision ||
        litryn_source_length(source) != transition->new_length ||
        !litryn_source_id_equal(post.source_id, plan->source_id) ||
        post.revision != transition->new_revision || post.length != 0 ||
        post.start > transition->new_length || post.start_affinity != post.end_affinity ||
        (post.start_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
         post.start_affinity != LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = litryn_text_transition_validate(transition);
    if (status != LITRYN_OK)
    {
        return status;
    }

    size_t old_end = 0;
    size_t new_end = 0;
    size_t inspected = 0;
    size_t spans = 0;
    for (size_t i = 0; i < plan->edit_count; ++i)
    {
        const litryn_source_edit edit = plan->edits[i];
        const litryn_text_change change = plan->changes[i];
        if (edit.start != change.old_start || edit.delete_length != change.old_length ||
            edit.insert_length != change.new_length ||
            (edit.insert_length != 0 && edit.insert == NULL))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t start;
        if (!add_size(new_end, edit.start - old_end, &start) ||
            !add_size(start, edit.insert_length, &new_end) ||
            !add_size(inspected, edit.insert_length, &inspected))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        old_end = edit.start + edit.delete_length; /* Validated transition bounds. */
        proof_payload payload = {.bytes = edit.insert, .remaining = edit.insert_length};
        status = litryn_source_visit(source, post.revision, start, edit.insert_length,
                                     compare_proof_payload, &payload);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (payload.remaining != 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        spans = payload.spans > SIZE_MAX - spans ? SIZE_MAX : spans + payload.spans;
    }
    *out_deletion = true;
    *out_owner = plan->draft.deletion_owner;
    *out_payload_bytes = inspected;
    *out_payload_spans = spans;

    return LITRYN_OK;
}

litryn_result
litryn_authored_text_edit_plan_test_deletion_finalization(litryn_authored_text_edit_plan *plan,
                                                          bool corrupt)
{
    if (plan == NULL || plan->draft.deletion_result == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    plan->draft.post_selection.length = corrupt ? 1u : 0u;
    return LITRYN_OK;
}

litryn_result litryn_authored_text_edit_plan_paragraph_break_proof(
    const litryn_authored_text_edit_plan *plan, const litryn_authored_result *result,
    const litryn_source *source, const litryn_text_transition *transition,
    litryn_authored_paragraph_break_route *out_route, litryn_authored_handle *out_paragraph,
    size_t *out_payload_bytes, size_t *out_payload_spans)
{
    if (out_route == NULL || out_paragraph == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (plan == NULL || plan->draft.paragraph_break_result == NULL)
    {
        *out_route = LITRYN_AUTHORED_PARAGRAPH_BREAK_NONE;
        *out_paragraph = litryn_authored_handle_null();
        if (out_payload_bytes != NULL)
        {
            *out_payload_bytes = 0;
        }
        if (out_payload_spans != NULL)
        {
            *out_payload_spans = 0;
        }
        return LITRYN_OK;
    }
    litryn_result status =
        validate_plan_proof(plan, plan->draft.paragraph_break_result, result, source, transition);
    if (status == LITRYN_OK)
    {
        const litryn_authored_paragraph_break_route route =
            plan->draft.measurement.paragraph_break_route;
        if (route != LITRYN_AUTHORED_PARAGRAPH_BREAK_MIDDLE ||
            plan->draft.post_selection.length != 0 ||
            plan->draft.post_selection.start_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
            plan->draft.post_selection.end_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
            plan->draft.post_selection.start > transition->new_length ||
            plan->draft.post_selection.revision != transition->new_revision ||
            !litryn_source_id_equal(plan->draft.post_selection.source_id, plan->source_id))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t bytes = 0;
        size_t spans = 0;
        size_t old_end = 0;
        size_t new_end = 0;
        if (litryn_source_revision(source) == transition->new_revision)
        {
            status = litryn_text_transition_validate(transition);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (litryn_source_length(source) != transition->new_length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            for (size_t i = 0; i < plan->edit_count; ++i)
            {
                const litryn_source_edit edit = plan->edits[i];
                size_t start;
                if (!add_size(new_end, edit.start - old_end, &start) ||
                    !add_size(start, edit.insert_length, &new_end) ||
                    !add_size(bytes, edit.insert_length, &bytes))
                {
                    return LITRYN_ERROR_OVERFLOW;
                }
                old_end = edit.start + edit.delete_length;
                proof_payload payload = {.bytes = edit.insert, .remaining = edit.insert_length};
                status = litryn_source_visit(source, transition->new_revision, start,
                                             edit.insert_length, compare_proof_payload, &payload);
                if (status != LITRYN_OK)
                {
                    return status;
                }
                if (payload.remaining != 0)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (!add_size(spans, payload.spans, &spans))
                {
                    return LITRYN_ERROR_OVERFLOW;
                }
            }
        }
        else if (litryn_source_revision(source) != transition->old_revision ||
                 litryn_source_length(source) != transition->old_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *out_route = route;
        *out_paragraph = plan->draft.paragraph_break_owner;
        if (out_payload_bytes != NULL)
        {
            *out_payload_bytes = bytes;
        }
        if (out_payload_spans != NULL)
        {
            *out_payload_spans = spans;
        }
    }
    return status;
}

litryn_result
litryn_authored_text_edit_plan_test_break_facts(litryn_authored_text_edit_plan *plan,
                                                litryn_authored_paragraph_break_route route,
                                                size_t post_length)
{
    if (plan == NULL || plan->draft.paragraph_break_result == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    plan->draft.measurement.paragraph_break_route = route;
    plan->draft.post_selection.length = post_length;
    return LITRYN_OK;
}

litryn_result litryn_authored_plan_map_retained(const litryn_authored_text_edit_plan *plan,
                                                size_t old_position, size_t *out_position)
{
    size_t mapped = old_position;
    for (size_t i = 0; i < plan->edit_count; ++i)
    {
        const litryn_source_edit edit = plan->edits[i];
        size_t end;
        if (!add_size(edit.start, edit.delete_length, &end))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        if (old_position < edit.start)
        {
            break;
        }
        if (old_position < end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (edit.insert_length >= edit.delete_length)
        {
            if (!add_size(mapped, edit.insert_length - edit.delete_length, &mapped))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
        }
        else
        {
            const size_t removed = edit.delete_length - edit.insert_length;
            if (mapped < removed)
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            mapped -= removed;
        }
    }
    *out_position = mapped;
    return LITRYN_OK;
}

void litryn_authored_text_edit_plan_destroy(litryn_authored_text_edit_plan *plan)
{
    if (plan != NULL)
    {
        litryn_deallocate(plan->allocator, plan, plan->allocation_size,
                          alignof(litryn_authored_text_edit_plan));
    }
}

litryn_authored_edit_disposition
litryn_authored_text_edit_plan_disposition(const litryn_authored_text_edit_plan *plan)
{
    return plan == NULL ? LITRYN_AUTHORED_EDIT_UNSUPPORTED : plan->disposition;
}

size_t litryn_authored_text_edit_plan_edit_count(const litryn_authored_text_edit_plan *plan)
{
    return plan == NULL ? 0 : plan->edit_count;
}

litryn_result litryn_authored_text_edit_plan_edit(const litryn_authored_text_edit_plan *plan,
                                                  size_t index, litryn_source_edit *out_edit)
{
    if (plan == NULL || out_edit == NULL || index >= plan->edit_count ||
        plan->disposition != LITRYN_AUTHORED_EDIT_PREPARED)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_edit = plan->edits[index];
    return LITRYN_OK;
}

litryn_result litryn_authored_text_edit_plan_transition(const litryn_authored_text_edit_plan *plan,
                                                        litryn_text_transition *out_transition)
{
    if (plan == NULL || out_transition == NULL ||
        plan->disposition != LITRYN_AUTHORED_EDIT_PREPARED)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_transition = (litryn_text_transition){
        .old_revision = plan->expected_revision,
        .new_revision = plan->expected_revision + 1,
        .old_length = plan->expected_length,
        .new_length = plan->predicted_length,
        .changes = plan->changes,
        .count = plan->edit_count,
    };
    return LITRYN_OK;
}

litryn_result litryn_authored_text_edit_plan_footprint(const litryn_authored_text_edit_plan *plan,
                                                       size_t *out_start, size_t *out_length)
{
    if (plan == NULL || out_start == NULL || out_length == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_start = plan->footprint_start;
    *out_length = plan->footprint_length;
    return LITRYN_OK;
}

litryn_result litryn_authored_text_edit_plan_caret(const litryn_authored_text_edit_plan *plan,
                                                   litryn_authored_edit_caret *out_caret)
{
    if (plan == NULL || out_caret == NULL || plan->draft.post_selection.length != 0 ||
        plan->draft.post_selection.roles[0] != LITRYN_AUTHORED_SELECTION_TEXT ||
        plan->draft.post_selection.roles[1] != LITRYN_AUTHORED_SELECTION_TEXT ||
        plan->draft.post_selection.start_affinity != plan->draft.post_selection.end_affinity)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_caret = (litryn_authored_edit_caret){
        .source_id = plan->draft.post_selection.source_id,
        .revision = plan->draft.post_selection.revision,
        .position = plan->draft.post_selection.start,
        .affinity = plan->draft.post_selection.start_affinity,
    };
    return LITRYN_OK;
}

litryn_result
litryn_authored_text_edit_plan_post_selection(const litryn_authored_text_edit_plan *plan,
                                              litryn_authored_edit_post_selection *out_selection)
{
    if (plan == NULL || out_selection == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_selection = plan->draft.post_selection;
    return LITRYN_OK;
}

litryn_authored_edit_measurement
litryn_authored_text_edit_plan_measurement(const litryn_authored_text_edit_plan *plan)
{
    return plan == NULL ? (litryn_authored_edit_measurement){0} : plan->draft.measurement;
}

litryn_result litryn_authored_text_edit_plan_apply(const litryn_authored_text_edit_plan *plan,
                                                   litryn_source *source, bool *out_changed)
{
    litryn_result status;
    if (plan == NULL || source == NULL || out_changed == NULL || source != plan->source_identity)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(source) != plan->expected_revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (litryn_source_length(source) != plan->expected_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = litryn_source_apply(
        source, plan->expected_revision,
        plan->disposition == LITRYN_AUTHORED_EDIT_PREPARED ? plan->edits : NULL, plan->edit_count);
    if (status == LITRYN_OK)
    {
        *out_changed = plan->disposition == LITRYN_AUTHORED_EDIT_PREPARED;
    }
    return status;
}

litryn_authored_plan_draft *litryn_authored_plan_draft_get(litryn_authored_text_edit_plan *plan)
{
    return &plan->draft;
}

litryn_text_change litryn_authored_plan_first_change(const litryn_authored_text_edit_plan *plan)
{
    return plan->changes[0];
}
