#include "authored_edit.h"
#include "authored_plan_build.h"
#include "authored_wrapper.h"
#include "parser_cursor.h"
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
    size_t edit_count, insert_length;
    litryn_authored_edit_disposition disposition;
    litryn_source_edit *edits;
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
/* A document comment opens only at a line prefix (FRONTEND). An edit must not
 * change whether retained text beside it, or text it inserts, opens one: joining
 * a line onto a comment line, deleting the text before a mid-line --, or
 * inserting a line ending before it would silently change visible content.
 * Reads are bounded by adjacent horizontal whitespace plus three bytes. */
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

/* The bytes the edits make, from past `within` bytes of what `edit` inserts, or, not `inside` one,
 * from the source's `at`. */
typedef struct made_bytes
{
    const litryn_authored_plan_basis *basis;
    const void *edits;
    litryn_authored_plan_edit (*at_edit)(const void *, size_t);
    size_t count, edit, within, at;
    bool inside;
} made_bytes;

/* The byte there; negative at the end. */
static litryn_result made_byte(made_bytes m, int *out)
{
    for (; m.edit < m.count; ++m.edit)
    {
        const litryn_authored_plan_edit e = m.at_edit(m.edits, m.edit);
        if (!m.inside && m.at != e.start)
        {
            break;
        }
        if (m.within < e.insert_length)
        {
            *out = e.insert[m.within];
            return LITRYN_OK;
        }
        m.at = e.start + e.delete_length;
        m.within = 0;
        m.inside = false;
    }
    return old_byte(m.basis, m.at, out);
}

/* Whether the source's `--` at `at`, before what `made` starts with, opens a comment where it did
 * not, or no longer where it did. `prefix`: only blanks stand before it on its line then. */
static litryn_result pair_changes(size_t at, bool prefix, made_bytes made, bool *out)
{
    int stood;
    int before;
    int after;
    litryn_result status = old_prefix(made.basis, at, 0, &stood);
    status = status == LITRYN_OK ? old_byte(made.basis, at + 2, &before) : status;
    status = status == LITRYN_OK ? made_byte(made, &after) : status;
    *out = status == LITRYN_OK && (stood != 0 && litryn_parser_comment_before(before)) !=
                                      (prefix && litryn_parser_comment_before(after));
    return status;
}

/* The hyphens that end the source's [floor, at), three at most. */
static litryn_result hyphens_before(const litryn_authored_plan_basis *basis, size_t at,
                                    size_t floor, size_t *out)
{
    litryn_result status = LITRYN_OK;
    int byte = '-';
    for (*out = 0; *out < 3 && at - *out > floor; ++*out)
    {
        status = old_byte(basis, at - *out - 1, &byte);
        if (status != LITRYN_OK || byte != '-')
        {
            break;
        }
    }
    return status;
}

static litryn_result
comment_prefix_hazard(const litryn_authored_plan_basis *basis, const void *edits,
                      litryn_authored_plan_edit (*at_edit)(const void *, size_t), size_t count,
                      bool *out)
{
    *out = false;
    bool prefix = true; /* Only blanks stand before on the line, as the edits make it. */
    bool dash = false;  /* Its first text is a hyphen, the last byte before. */
    size_t floor = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_authored_plan_edit e = at_edit(edits, i);
        made_bytes made = {basis, edits, at_edit, count, .edit = i, .at = e.start};
        if (e.start > floor || !i)
        {
            size_t hyphens;
            int leads;
            litryn_result status = hyphens_before(basis, e.start, floor, &hyphens);
            status =
                status == LITRYN_OK ? old_prefix(basis, e.start - hyphens, floor, &leads) : status;
            if (status != LITRYN_OK)
            {
                return status;
            }
            prefix = leads >= 0 ? leads != 0 : prefix;
            dash = prefix && hyphens == 1;
            if (hyphens == 2)
            {
                status = pair_changes(e.start - 2, prefix, made, out);
                if (status != LITRYN_OK || *out)
                {
                    return status;
                }
            }
            prefix = prefix && !hyphens;
        }
        made.inside = true;
        for (size_t j = 0; j < e.insert_length; ++j)
        {
            const unsigned char c = e.insert[j];
            if (c == '-' && dash)
            {
                int after;
                made.within = j + 1;
                const litryn_result status = made_byte(made, &after);
                *out = status == LITRYN_OK && litryn_parser_comment_before(after);
                if (status != LITRYN_OK || *out)
                {
                    return status;
                }
            }
            dash = prefix && c == '-';
            prefix = c == '\r' || c == '\n' || (prefix && (c == ' ' || c == '\t'));
        }
        /* The source goes on after the edit, up to the next one. */
        const size_t end = e.start + e.delete_length;
        const size_t limit = i + 1 < count ? at_edit(edits, i + 1).start : basis->expected_length;
        size_t at = end;
        int c = ' ';
        litryn_result status = LITRYN_OK;
        while (status == LITRYN_OK && at < limit && !dash && (c == ' ' || c == '\t'))
        {
            status = old_byte(basis, at, &c);
            at += c == ' ' || c == '\t';
        }
        int next = -1;
        made = (made_bytes){basis, edits, at_edit, count, .edit = i + 1};
        if (status == LITRYN_OK && dash && at < limit)
        {
            status = old_byte(basis, at, &next);
            made.at = at + 1;
            status = status == LITRYN_OK && next == '-' ? made_byte(made, &c) : status;
            *out = status == LITRYN_OK && next == '-' && litryn_parser_comment_before(c);
        }
        else if (status == LITRYN_OK && c == '-' && at + 1 < limit)
        {
            status = old_byte(basis, at + 1, &next);
            made.at = at + 2;
            status =
                status == LITRYN_OK && next == '-' ? pair_changes(at, prefix, made, out) : status;
        }
        if (status != LITRYN_OK || *out)
        {
            return status;
        }
        floor = end;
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
        !align_size(sizeof(*plan), alignof(litryn_source_edit), &edits_offset) ||
        !add_size(edits_offset, effective_count * sizeof(litryn_source_edit), &bytes) ||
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
    plan->disposition =
        effective_count == 0 ? LITRYN_AUTHORED_EDIT_NOOP : LITRYN_AUTHORED_EDIT_PREPARED;
    plan->edits = effective_count == 0 ? NULL : plan_storage_at(plan, edits_offset);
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

/* Whether old line `[line, ...)` opens a comment of prose after its indentation. */
static litryn_result comment_line(const litryn_authored_plan_basis *basis, size_t line, bool *out)
{
    int byte = ' ';
    *out = false;
    while (byte == ' ' || byte == '\t')
    {
        const litryn_result status = old_byte(basis, line++, &byte);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    int next = -1, after = -1;
    litryn_result status = byte == '-' ? old_byte(basis, line, &next) : LITRYN_OK;
    if (status == LITRYN_OK && next == '-')
    {
        status = old_byte(basis, line + 1, &after);
    }
    *out = byte == '-' && next == '-' && litryn_parser_comment_before(after);
    return status;
}

/* The start of the old line holding `at` (just after a line ending, or 0). */
static litryn_result line_start(const litryn_authored_plan_basis *basis, size_t at, size_t *out)
{
    while (at != 0)
    {
        int byte;
        const litryn_result status = old_byte(basis, at - 1, &byte);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (byte == '\n' || byte == '\r')
        {
            break;
        }
        --at;
    }
    *out = at;
    return LITRYN_OK;
}

/* The bytes an atom `name` the planners write takes at `at`: its name, ended by
 * LITRYN_EDIT_NAME_END or not; 0 when none stands there. */
static size_t written_atom(const unsigned char *bytes, size_t length, size_t at, const char *name)
{
    const size_t n = strlen(name), end = sizeof(LITRYN_EDIT_NAME_END) - 1;
    if (length - at < n || memcmp(bytes + at, name, n) != 0)
    {
        return 0;
    }
    return length - at - n >= end && memcmp(bytes + at + n, LITRYN_EDIT_NAME_END, end) == 0
               ? n + end
               : n;
}

/* Whether an insert is only the explicit whitespace atoms planners write in place of soft
 * whitespace: `\\space` and `\\newline`, each ended by LITRYN_EDIT_NAME_END or by what follows
 * it. */
static bool explicit_whitespace(const unsigned char *bytes, size_t length)
{
    for (size_t at = 0; at < length;)
    {
        size_t width = written_atom(bytes, length, at, "\\space");
        width = width ? width : written_atom(bytes, length, at, "\\newline");
        if (width == 0 || (at + width < length && bytes[at + width] != '\\'))
        {
            return false;
        }
        at += width;
    }
    return true;
}

/* Whether an insert ends in a forced line break the planners write, `\\newline` ended by
 * LITRYN_EDIT_NAME_END or not. */
static bool ends_in_break(const unsigned char *bytes, size_t length)
{
    static const char ended[] = "\\newline" LITRYN_EDIT_NAME_END;
    size_t at;
    if (length >= sizeof(ended) - 1 &&
        memcmp(bytes + length - (sizeof(ended) - 1), ended, sizeof(ended) - 1) == 0)
    {
        at = length - (sizeof(ended) - 1);
    }
    else if (length >= 8 && memcmp(bytes + length - 8, "\\newline", 8) == 0)
    {
        at = length - 8;
    }
    else
    {
        return false;
    }
    /* An escaped backslash before it makes it text. */
    size_t slashes = 0;
    while (slashes < at && bytes[at - slashes - 1] == '\\')
    {
        ++slashes;
    }
    return slashes % 2 == 0;
}

/* Where the text after the comment lines opening at old `line` starts (after its indentation),
 * or SIZE_MAX where none follows on the next line (the end, or a blank line). */
static litryn_result text_after_comments(const litryn_authored_plan_basis *basis, size_t line,
                                         size_t *out)
{
    *out = SIZE_MAX;
    for (bool comment = true;;)
    {
        litryn_result status = comment_line(basis, line, &comment);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!comment)
        {
            break;
        }
        int byte = 0;
        while (byte >= 0 && byte != '\n' && byte != '\r')
        {
            status = old_byte(basis, line++, &byte);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        int next = -1;
        status = byte == '\r' ? old_byte(basis, line, &next) : LITRYN_OK;
        if (status != LITRYN_OK || byte < 0)
        {
            return status;
        }
        line += next == '\n';
    }
    int byte = ' ';
    while (byte == ' ' || byte == '\t')
    {
        const litryn_result status = old_byte(basis, line, &byte);
        if (status != LITRYN_OK)
        {
            return status;
        }
        line += byte == ' ' || byte == '\t';
    }
    *out = byte >= 0 && byte != '\n' && byte != '\r' ? line : SIZE_MAX;
    return LITRYN_OK;
}

/* Whether the old text at `at` would be a literal group after a command's name or options. */
static litryn_result literal_opens(const litryn_authored_plan_basis *basis, size_t at, bool *out)
{
    int byte = 0;
    litryn_result status = old_byte(basis, at, &byte);
    *out = byte == '[';
    if (*out)
    {
        do
        {
            status = old_byte(basis, ++at, &byte);
        } while (status == LITRYN_OK && byte == '=');
        *out = byte == '[';
    }
    return status;
}

/* A comment opens only as a line's first text and ends with its line (FRONTEND "Comments and
 * Lua"). An edit re-spelling soft whitespace whose line endings stand beside a comment line
 * keeps those line endings: one deleting the line ending before a comment line keeps it, and
 * its insert, explicit whitespace standing for the space the comment's line endings read as,
 * goes after the comment lines, before the text they precede; one deleting the line ending after a
 * comment line keeps it, and its insert, explicit whitespace standing for the space the comment's
 * line endings read as, goes before the comment lines, after the text they follow. `repaired` holds
 * up to twice `count` edits; the post selection moves with the bytes. Edits it cannot repair so,
 * as before text the explicit whitespace would take as its body, are kept, for
 * comment_prefix_hazard and the planners' checks to refuse. */
static litryn_result keep_comment_lines(const litryn_authored_plan_basis *basis,
                                        const litryn_authored_plan_edit *edits, size_t count,
                                        litryn_authored_plan_edit *repaired, size_t *repaired_count,
                                        size_t *footprint_start, size_t *footprint_end,
                                        size_t *post_start, size_t *post_end)
{
    size_t out = 0;
    size_t delta = 0; /* new - old before the current edit, modulo SIZE_MAX + 1 */
    for (size_t i = 0; i < count; ++i)
    {
        if (edits[i].start > basis->expected_length ||
            edits[i].delete_length > basis->expected_length - edits[i].start ||
            (edits[i].insert == NULL && edits[i].insert_length != 0))
        {
            memcpy(repaired, edits, count * sizeof(*edits)); /* plan_batch refuses them */
            *repaired_count = count;
            return LITRYN_OK;
        }
    }
    size_t floor = 0;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_authored_plan_edit e = edits[i];
        const size_t end = e.start + e.delete_length;
        const size_t new_start = e.start + delta;
        litryn_result status;
        size_t start_of_line = 0;
        bool before_comment = false, after_comment = false;
        if (e.delete_length != 0 && end < basis->expected_length)
        {
            status = line_start(basis, end, &start_of_line);
            if (status == LITRYN_OK && start_of_line > e.start)
            {
                int prefix;
                status = old_prefix(basis, end, 0, &prefix);
                if (status == LITRYN_OK && prefix == 1)
                {
                    status = comment_line(basis, end, &before_comment);
                }
            }
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        int first = -1;
        if (e.delete_length != 0 && e.start != 0)
        {
            status = old_byte(basis, e.start, &first);
            if (status == LITRYN_OK && (first == '\n' || first == '\r'))
            {
                status = line_start(basis, e.start, &start_of_line);
                if (status == LITRYN_OK)
                {
                    status = comment_line(basis, start_of_line, &after_comment);
                }
            }
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        if (before_comment)
        {
            /* Only where the edit leaves the comment's opener off a line's start. */
            status = comment_prefix_hazard(basis, &e, plan_edit_at, 1, &before_comment);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        if (after_comment)
        {
            /* Only where the edit leaves no line ending right after the comment. */
            int next = -1;
            status = e.insert_length == 0 ? old_byte(basis, end, &next) : LITRYN_OK;
            if (status != LITRYN_OK)
            {
                return status;
            }
            const int written = e.insert_length ? e.insert[0] : next;
            after_comment = written != '\n' && written != '\r';
        }
        if (before_comment)
        {
            /* Keep [last line ending, end): the edit stops before it. */
            size_t kept = end;
            int byte = ' ';
            while (byte == ' ' || byte == '\t')
            {
                status = old_byte(basis, --kept, &byte);
                if (status != LITRYN_OK)
                {
                    return status;
                }
            }
            if (byte == '\n' && kept > e.start)
            {
                status = old_byte(basis, kept - 1, &byte);
                kept -= status == LITRYN_OK && byte == '\r';
            }
            if (status != LITRYN_OK)
            {
                return status;
            }
            const size_t gained = end - kept;
            const size_t moved = e.insert_length;
            const size_t after_insert = new_start + moved;
            size_t at = SIZE_MAX;
            if (moved != 0 && explicit_whitespace(e.insert, moved))
            {
                status = text_after_comments(basis, end, &at);
                if (status != LITRYN_OK)
                {
                    return status;
                }
                at = i + 1 == count || at < edits[i + 1].start ? at : SIZE_MAX;
                bool body = false;
                status = at == SIZE_MAX ? LITRYN_OK : literal_opens(basis, at, &body);
                if (status != LITRYN_OK)
                {
                    return status;
                }
                if (body)
                {
                    repaired[out++] = e;
                    delta += moved - e.delete_length;
                    floor = end;
                    continue;
                }
            }
            if (at != SIZE_MAX)
            {
                /* The deletion stops before the kept line ending; the insert goes to `at`. */
                const size_t new_at = at + delta - (kept - e.start);
                for (size_t k = 0; k < 2; ++k)
                {
                    size_t *x = k == 0 ? post_start : post_end;
                    if (*x >= new_start && *x <= after_insert)
                    {
                        *x = new_at + (*x - new_start);
                    }
                    else if (*x > after_insert)
                    {
                        const size_t old = *x - after_insert + end;
                        *x = old + delta - (kept - e.start) + (old >= at ? moved : 0);
                    }
                }
                repaired[out++] = (litryn_authored_plan_edit){e.start, kept - e.start, NULL, 0};
                repaired[out++] = (litryn_authored_plan_edit){at, 0, e.insert, moved};
                delta += moved - (kept - e.start);
                floor = at;
                *footprint_end = at > *footprint_end ? at : *footprint_end;
                continue;
            }
            *post_start += *post_start > after_insert ? gained : 0;
            *post_end += *post_end > after_insert ? gained : 0;
            e.delete_length = kept - e.start;
        }
        else if (after_comment && explicit_whitespace(e.insert, e.insert_length))
        {
            /* The run's start: back over comment lines to the line ending after the text. */
            size_t line = start_of_line, ending = SIZE_MAX;
            bool comment = true;
            while (comment && line != 0)
            {
                int byte;
                ending = line - 1;
                status = old_byte(basis, ending, &byte);
                if (status == LITRYN_OK && byte == '\n' && ending != 0)
                {
                    int cr;
                    status = old_byte(basis, ending - 1, &cr);
                    ending -= status == LITRYN_OK && cr == '\r';
                }
                if (status == LITRYN_OK)
                {
                    status = line_start(basis, ending, &line);
                }
                if (status == LITRYN_OK)
                {
                    status = comment_line(basis, line, &comment);
                }
                if (status != LITRYN_OK)
                {
                    return status;
                }
            }
            size_t at = ending;
            int byte = ' ';
            while (!comment && at > line && (byte == ' ' || byte == '\t'))
            {
                status = old_byte(basis, at - 1, &byte);
                if (status != LITRYN_OK)
                {
                    return status;
                }
                at -= byte == ' ' || byte == '\t';
            }
            int second = -1;
            status = first == '\r' ? old_byte(basis, e.start + 1, &second) : LITRYN_OK;
            if (status != LITRYN_OK)
            {
                return status;
            }
            const size_t kept = first == '\r' && second == '\n' ? 2 : 1;
            if (!comment && ending != SIZE_MAX && at >= floor &&
                (out == 0 || at > repaired[out - 1].start) && e.delete_length >= kept)
            {
                /* The insert at `at`, the rest of the deletion after the kept line ending. */
                const size_t new_at = at + delta;
                const size_t moved = e.insert_length;
                /* A caret after an insert ending in a forced break stands at the next line's
                 * start: the text after the comment lines, their line endings reading nothing
                 * after the break. */
                const bool breaks = ends_in_break(e.insert, moved);
                for (size_t k = 0; k < 2; ++k)
                {
                    size_t *x = k == 0 ? post_start : post_end;
                    if (breaks && *x == new_start + moved)
                    {
                        *x += kept;
                    }
                    else if (*x >= new_start && *x <= new_start + moved)
                    {
                        *x = new_at + (*x - new_start);
                    }
                    else if (*x > new_at && *x < new_start)
                    {
                        *x += moved;
                    }
                    else if (*x > new_start + moved)
                    {
                        *x += kept;
                    }
                }
                if (moved != 0)
                {
                    repaired[out++] = (litryn_authored_plan_edit){at, 0, e.insert, moved};
                }
                *footprint_start = at < *footprint_start ? at : *footprint_start;
                e = (litryn_authored_plan_edit){e.start + kept, e.delete_length - kept, NULL, 0};
                delta += moved;
            }
        }
        repaired[out++] = e;
        delta += e.insert_length - e.delete_length;
        floor = e.start + e.delete_length;
    }
    *repaired_count = out;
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
    /* The edits kept beside comment lines (up to twice as many), then plan_batch's filtered
     * copy of them. */
    litryn_authored_plan_edit local[4 * EDIT_PLAN_INLINE_EDITS];
    litryn_authored_plan_edit *effective = local;
    size_t bytes = 0;
    if (!litryn_allocator_is_valid(allocator) || (edit_count != 0 && edits == NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (edit_count > EDIT_PLAN_INLINE_EDITS)
    {
        if (edit_count > SIZE_MAX / 4 / sizeof(*effective))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        bytes = 4 * edit_count * sizeof(*effective);
        litryn_result status =
            allocate_counted(allocator, bytes, alignof(litryn_authored_plan_edit),
                             (void **)&effective, &measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    size_t repaired_count = edit_count;
    size_t post_end = post_start + post_length;
    litryn_result status = LITRYN_OK;
    const size_t capacity =
        edit_count > EDIT_PLAN_INLINE_EDITS ? edit_count : EDIT_PLAN_INLINE_EDITS;
    if (basis.source != NULL && litryn_source_revision(basis.source) == basis.expected_revision &&
        litryn_source_length(basis.source) == basis.expected_length &&
        post_length <= SIZE_MAX - post_start)
    {
        status = keep_comment_lines(&basis, edits, edit_count, effective, &repaired_count,
                                    &footprint_start, &footprint_end, &post_start, &post_end);
        edits = effective;
    }
    if (status == LITRYN_OK)
    {
        status =
            plan_batch(allocator, basis, edits, repaired_count, footprint_start, footprint_end,
                       post_start, post_end - post_start, post_start_affinity, post_end_affinity,
                       post_start_role, post_end_role, measurement, out_plan, out_disposition,
                       out_capability, out_measurement, effective + 2 * capacity);
    }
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
