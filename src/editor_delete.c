#include "editor_delete.h"
#include "utf8.h"
#include "utf8proc.h"

typedef struct delete_scan
{
    litryn_utf8_decoder decoder;
    litryn_editor_delete_pass_measurement measurement;
    litryn_editor_delete_selection selection;
    utf8proc_int32_t state, previous;
    size_t caret, boundary, position, scalar_start;
    size_t visible_start, visible_end;
    size_t ordinary_start, ordinary_end, ordinary_fragment, fragment_index;
    bool ordinary_pending, ordinary_soft;
    bool hard_pending;
    size_t hard_start, hard_end;
    bool backward, surviving, have_previous, target_boundary, selected;
    bool projected, defer_projection_end;
    bool navigating, resolve, nav_match, nav_found, nav_have_boundary;
    size_t nav_before, nav_position;
    size_t clip_start, clip_end, extension, previous_end;
    bool range, range_end_boundary, validating;
    size_t range_end;
    bool seam_checked, seam_valid, retained_prefix;
    bool result_boundary_pending, result_boundaries_valid;
    bool horizontal_only, segment_horizontal, saw_soft, representation_valid;
} delete_scan;

static void observe(size_t *counter)
{
    if (*counter != SIZE_MAX)
    {
        ++*counter;
    }
}

static void range_boundary(delete_scan *scan, size_t position)
{
    if (position == scan->caret)
    {
        scan->target_boundary = true;
    }
    if (position == scan->range_end)
    {
        scan->range_end_boundary = true;
    }
    scan->selected = scan->target_boundary && scan->range_end_boundary;
}

/* A projected boundary has two source representatives, never a syntax-sized
 * grapheme between them. Mutation consumes the content-facing representatives:
 * the preceding grapheme ends at after; the following one starts at before.
 * Range validation retains its independent exact endpoint contract. */
static void deletion_boundary(delete_scan *scan, size_t after, size_t before)
{
    if (scan->range)
    {
        range_boundary(scan, after);
        if (before != after)
        {
            range_boundary(scan, before);
        }
        return;
    }
    if (scan->selected)
    {
        return;
    }
    if (!scan->backward && scan->target_boundary)
    {
        scan->selection.start = scan->boundary;
        scan->selection.end = after;
        scan->selected = true;
    }
    if (scan->caret == after || scan->caret == before)
    {
        scan->target_boundary = true;
        if (scan->backward && scan->boundary < after)
        {
            scan->selection.start = scan->boundary;
            scan->selection.end = after;
            scan->selected = true;
        }
    }
    scan->boundary = before;
}

/* One logical boundary has two source representatives across wrapper syntax.
 * Do not expose that source discontinuity as a second arrow stop. */
static void navigation_boundary(delete_scan *scan, size_t after, size_t before)
{
    const bool match = scan->caret == after || scan->caret == before;
    if (!scan->nav_found)
    {
        if (scan->resolve)
        {
            if (match)
            {
                scan->nav_position = scan->backward ? before : after;
                scan->nav_found = true;
            }
        }
        else if (scan->backward && match && scan->nav_have_boundary)
        {
            scan->nav_position = scan->nav_before;
            scan->nav_found = true;
        }
        else if (!scan->backward && scan->nav_match)
        {
            scan->nav_position = after;
            scan->nav_found = true;
        }
    }
    scan->nav_match = scan->nav_match || match;
    scan->nav_before = before;
    scan->nav_have_boundary = true;
}

static void emit_scalar(delete_scan *scan, litryn_u32 scalar, size_t start, size_t end, bool soft,
                        bool explicit_space)
{
    if (start < scan->visible_start || end > scan->visible_end)
    {
        if (explicit_space || (scalar != ' ' && scalar != '\t') ||
            (start < scan->visible_start && end > scan->visible_start) ||
            (start < scan->visible_end && end > scan->visible_end))
        {
            scan->decoder.valid = false;
        }
        return;
    }
    if (scan->surviving && start >= scan->selection.start && end <= scan->selection.end)
    {
        return;
    }
    bool boundary = !scan->have_previous;
    /* Deletion consumes a consecutive prefix of required pairs and stops once
     * answered; updating previous must not skip pairs and resume that state.
     * Navigation and formatting consume every pair in the validated Paragraph stream. */
    if (scan->have_previous && (scan->navigating || scan->validating ||
                                (scan->surviving ? !scan->seam_checked : !scan->selected)))
    {
        observe(&scan->measurement.boundary_calls);
        boundary = utf8proc_grapheme_break_stateful(scan->previous, (utf8proc_int32_t)scalar,
                                                    &scan->state) != 0;
    }
    if (scan->result_boundary_pending)
    {
        scan->result_boundaries_valid = scan->result_boundaries_valid && boundary;
        scan->result_boundary_pending = false;
    }
    if (scan->navigating)
    {
        if (boundary)
        {
            navigation_boundary(scan, scan->have_previous ? scan->previous_end : start, start);
        }
    }
    else if (!scan->surviving)
    {
        if (boundary)
        {
            deletion_boundary(scan, scan->have_previous ? scan->previous_end : start, start);
        }
    }
    else
    {
        if (start >= scan->selection.end && !scan->seam_checked)
        {
            scan->seam_checked = true;
            scan->seam_valid = boundary;
        }
        if (end <= scan->selection.start)
        {
            scan->retained_prefix = true;
        }
        if (soft)
        {
            if (scan->segment_horizontal)
            {
                scan->representation_valid = false;
            }
            scan->segment_horizontal = true;
            scan->saw_soft = true;
        }
        else if (explicit_space || (scalar != ' ' && scalar != '\t'))
        {
            scan->horizontal_only = false;
            scan->segment_horizontal = false;
        }
    }
    observe(&scan->measurement.scalars_emitted);
    scan->previous_end = end;
    scan->previous = (utf8proc_int32_t)scalar;
    scan->have_previous = true;
}

/* Canonical LiteralBytes already contain only isolated raw spaces. Coalesce
 * consecutive ordinary contributions across authored fragment boundaries. A removed region
 * terminates the original sequence; survivor seam analysis must still see both
 * surviving logical units before the source planner protects their spelling. */
static void flush_ordinary(delete_scan *scan)
{
    if (scan->ordinary_pending)
    {
        emit_scalar(scan, ' ', scan->ordinary_start, scan->ordinary_end, scan->ordinary_soft,
                    false);
        scan->ordinary_pending = false;
        scan->ordinary_soft = false;
    }
}

static void flush_hard(delete_scan *scan)
{
    if (scan->hard_pending)
    {
        emit_scalar(scan, '\n', scan->hard_start, scan->hard_end, false, false);
        scan->hard_pending = false;
    }
}

static void feed_scalar(delete_scan *scan, litryn_u32 scalar, size_t start, size_t end, bool soft,
                        bool explicit_space)
{
    if (scalar == '\n' && !soft)
    {
        flush_hard(scan);
        scan->hard_start = scan->ordinary_pending && scan->ordinary_start >= scan->visible_start
                               ? scan->ordinary_start
                               : start;
        scan->hard_end = end;
        scan->hard_pending = true;
        scan->ordinary_pending = scan->ordinary_soft = false;
        return;
    }
    const bool ordinary = !explicit_space && (soft || scalar == ' ');
    if (scan->hard_pending)
    {
        if (ordinary && scan->hard_end == start)
        {
            scan->hard_end = end < scan->visible_end ? end : scan->visible_end;
            return;
        }
        flush_hard(scan);
    }
    const bool removed =
        scan->surviving && start >= scan->selection.start && end <= scan->selection.end;
    if (ordinary && !removed)
    {
        if (scan->ordinary_pending &&
            (scan->ordinary_end != start || scan->ordinary_fragment == scan->fragment_index))
        {
            flush_ordinary(scan);
        }
        if (!scan->ordinary_pending)
        {
            scan->ordinary_start = start;
            scan->ordinary_pending = true;
        }
        scan->ordinary_end = end;
        scan->ordinary_fragment = scan->fragment_index;
        scan->ordinary_soft = scan->ordinary_soft || soft;
    }
    else
    {
        flush_ordinary(scan);
        emit_scalar(scan, scalar, start, end, false, explicit_space);
    }
}

static litryn_result literal_span(void *user, const unsigned char *bytes, size_t length)
{
    delete_scan *scan = user;
    observe(&scan->measurement.spans_visited);
    for (size_t i = 0; i < length && scan->decoder.valid; ++i)
    {
        observe(&scan->measurement.bytes_decoded);
        const bool complete = litryn_utf8_decode_byte(&scan->decoder, bytes[i]);
        ++scan->position; /* Fragment bounds were checked before traversal. */
        if (complete)
        {
            if (!scan->projected)
            {
                feed_scalar(scan, litryn_utf8_decoded_scalar(&scan->decoder), scan->scalar_start,
                            scan->position, false, false);
            }
            else if (scan->scalar_start >= scan->clip_start && scan->position <= scan->clip_end)
            {
                emit_scalar(scan, litryn_utf8_decoded_scalar(&scan->decoder), scan->scalar_start,
                            scan->position +
                                (scan->position == scan->clip_end ? scan->extension : 0),
                            false, false);
            }
            scan->scalar_start = scan->position;
        }
    }
    return LITRYN_OK;
}

/* The canonical projection already normalized ordinary whitespace across fixed
 * scopes. Stream its atoms without flattening text or restarting segmentation at
 * wrappers. Decode hidden literal bytes too, retaining full-domain validation. */
static litryn_result stream_projection(const litryn_source *source, litryn_u64 revision,
                                       const litryn_authored_profile_projection *projection,
                                       delete_scan *scan)
{
    scan->projected = true;
    const size_t count = litryn_authored_profile_projection_event_count(projection);
    for (size_t i = 0; i < count; ++i)
    {
        litryn_authored_profile_event event;
        litryn_authored_text_fragment fragment;
        litryn_result status = litryn_authored_profile_projection_event(projection, i, &event);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (event.kind == LITRYN_AUTHORED_PROFILE_PIECE)
        {
            /* A piece is an object of the text, and code its own characters between its header and
             * its closer. */
            litryn_authored_profile_piece piece;
            status = litryn_authored_profile_projection_piece(projection, i, &piece);
            if (status != LITRYN_OK || piece.start >= scan->visible_end ||
                piece.end <= scan->visible_start)
            {
                if (status != LITRYN_OK)
                {
                    return status;
                }
                continue;
            }
            const size_t text = piece.text_end - piece.text_start;
            scan->extension = 0;
            emit_scalar(scan, 0xFFFC, piece.start, text ? piece.text_start : piece.end, false,
                        false);
            if (text)
            {
                scan->clip_start = piece.text_start;
                scan->clip_end = piece.text_end;
                scan->decoder = (litryn_utf8_decoder){.valid = true};
                scan->position = scan->scalar_start = piece.text_start;
                status = litryn_source_visit(source, revision, piece.text_start, text, literal_span,
                                             scan);
                if (status != LITRYN_OK || !scan->decoder.valid || scan->decoder.have)
                {
                    scan->decoder.valid = false;
                    return status;
                }
                emit_scalar(scan, 0xFFFC, piece.text_end, piece.end, false, false);
            }
            continue;
        }
        if (event.kind != LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
        {
            continue;
        }
        status = litryn_authored_profile_projection_fragment(projection, i, &fragment);
        if (status != LITRYN_OK)
        {
            return status;
        }
        /* A source flow owner may contribute several logical Paragraphs.
         * This operation's checked visible interval selects one; do not join
         * its scalar stream to text on the other side of a real separator. */
        if (litryn_authored_profile_projection_block_count(projection) > 1 &&
            (fragment.origin.start >= scan->visible_end ||
             fragment.origin.start + fragment.origin.length <= scan->visible_start))
        {
            continue;
        }
        observe(&scan->measurement.fragments_visited);
        scan->clip_start = fragment.origin.start + event.suppressed_prefix;
        scan->clip_end = fragment.origin.start + fragment.origin.length - event.suppressed_suffix;
        scan->extension = event.suppressed_suffix == 0 ? event.ordinary_extension : 0;
        if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
        {
            scan->decoder = (litryn_utf8_decoder){.valid = true};
            scan->position = scan->scalar_start = fragment.origin.start;
            status = litryn_source_visit(source, revision, fragment.origin.start,
                                         fragment.origin.length, literal_span, scan);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!scan->decoder.valid || scan->decoder.have != 0)
            {
                scan->decoder.valid = false;
                return LITRYN_OK;
            }
        }
        else if (scan->clip_start != scan->clip_end)
        {
            const bool ordinary = fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE ||
                                  fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE;
            emit_scalar(scan, ordinary ? ' ' : fragment.value, scan->clip_start - event.line_prefix,
                        scan->clip_end + event.ordinary_extension, false,
                        fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE);
        }
    }
    if (scan->defer_projection_end)
    {
        return LITRYN_OK;
    }
    if (scan->navigating)
    {
        navigation_boundary(scan, scan->visible_end, scan->visible_end);
    }
    else if (!scan->surviving)
    {
        deletion_boundary(scan, scan->visible_end, scan->visible_end);
    }
    return LITRYN_OK;
}

litryn_result
litryn_editor_boundary_validate_range(const litryn_source *source, litryn_u64 revision,
                                      const litryn_authored_profile_projection *projection,
                                      size_t visible_start, size_t visible_end, size_t start,
                                      size_t end, bool *out_valid,
                                      litryn_editor_delete_pass_measurement *out_measurement)
{
    if (source == NULL || projection == NULL || out_valid == NULL || out_measurement == NULL ||
        revision != litryn_source_revision(source) || visible_start >= visible_end ||
        visible_end > litryn_source_length(source) || start < visible_start || start >= end ||
        end > visible_end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    delete_scan scan = {.decoder = {.valid = true},
                        .range = true,
                        .validating = true,
                        .caret = start,
                        .range_end = end,
                        .visible_start = visible_start,
                        .visible_end = visible_end};
    const litryn_result status = stream_projection(source, revision, projection, &scan);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_valid = scan.decoder.valid && scan.selected;
    *out_measurement = scan.measurement;
    return LITRYN_OK;
}

litryn_result litryn_editor_boundary_query(const litryn_source *source, litryn_u64 revision,
                                           const litryn_authored_profile_projection *projection,
                                           size_t start, size_t end, size_t caret, bool backward,
                                           bool resolve,
                                           litryn_editor_boundary_outcome *out_outcome,
                                           size_t *out_position,
                                           litryn_editor_delete_pass_measurement *out_measurement)
{
    if (source == NULL || projection == NULL || out_outcome == NULL || out_position == NULL ||
        out_measurement == NULL || revision != litryn_source_revision(source) || start >= end ||
        end > litryn_source_length(source) || caret < start || caret > end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    delete_scan scan = {.decoder = {.valid = true},
                        .navigating = true,
                        .resolve = resolve,
                        .caret = caret,
                        .backward = backward,
                        .visible_start = start,
                        .visible_end = end};
    litryn_result status = stream_projection(source, revision, projection, &scan);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_editor_boundary_outcome outcome = LITRYN_EDITOR_BOUNDARY_UNSUPPORTED;
    if (scan.decoder.valid && scan.nav_match)
    {
        outcome = scan.nav_found ? LITRYN_EDITOR_BOUNDARY_FOUND : LITRYN_EDITOR_BOUNDARY_EDGE;
    }
    if (outcome == LITRYN_EDITOR_BOUNDARY_FOUND)
    {
        *out_position = scan.nav_position;
    }
    *out_outcome = outcome;
    *out_measurement = scan.measurement;
    return LITRYN_OK;
}

static litryn_result stream_text(const litryn_source *source, litryn_u64 revision,
                                 const litryn_authored_result *result, litryn_authored_handle text,
                                 litryn_authored_delete_domain domain, delete_scan *scan)
{
    if (domain.projection != NULL)
    {
        return stream_projection(source, revision, domain.projection, scan);
    }
    size_t count;
    litryn_result status = litryn_authored_result_text_fragment_count(result, text, &count);
    if (status != LITRYN_OK)
    {
        return status;
    }
    size_t position = domain.start;
    for (size_t i = 0; i < count; ++i)
    {
        scan->fragment_index = i;
        litryn_authored_text_fragment fragment;
        status = litryn_authored_result_text_fragment(result, text, i, &fragment);
        if (status != LITRYN_OK)
        {
            return status;
        }
        observe(&scan->measurement.fragments_visited);
        if (fragment.origin.source_entry != 0 || fragment.origin.start < position ||
            fragment.origin.start > domain.end ||
            fragment.origin.length > domain.end - fragment.origin.start ||
            fragment.origin.length == 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* Hidden comment ranges separate real origins, not the logical scalar stream. */
        position = fragment.origin.start;
        const size_t end = position + fragment.origin.length;
        if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
        {
            scan->decoder = (litryn_utf8_decoder){.valid = true};
            scan->position = position;
            scan->scalar_start = position;
            status = litryn_source_visit(source, revision, position, fragment.origin.length,
                                         literal_span, scan);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!scan->decoder.valid || scan->decoder.have != 0)
            {
                scan->decoder.valid = false;
                return LITRYN_OK;
            }
        }
        else if (fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE ||
                 fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK ||
                 fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE ||
                 fragment.kind == LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION ||
                 fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE)
        {
            const litryn_u32 scalar =
                fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE ? ' ' : fragment.value;
            if (scalar > 0x10ffffu || (scalar >= 0xd800u && scalar <= 0xdfffu))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            feed_scalar(scan, scalar, position, end,
                        fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE,
                        fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE);
        }
        else
        {
            scan->decoder.valid = false;
            return LITRYN_OK;
        }
        position = end;
    }
    if (position != domain.end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    flush_hard(scan);
    flush_ordinary(scan);
    if (!scan->surviving)
    {
        deletion_boundary(scan, scan->visible_end, scan->visible_end);
    }
    return LITRYN_OK;
}

litryn_result litryn_editor_delete_discover(const litryn_source *source, litryn_u64 revision,
                                            const litryn_authored_result *result,
                                            litryn_authored_handle text,
                                            litryn_authored_delete_domain domain, size_t caret,
                                            bool backward,
                                            litryn_editor_delete_selection *out_selection,
                                            litryn_editor_delete_pass_measurement *out_measurement)
{
    if (source == NULL || result == NULL || out_selection == NULL || out_measurement == NULL ||
        revision != litryn_source_revision(source) || domain.end > litryn_source_length(source) ||
        domain.start > domain.end || caret < domain.start || caret > domain.end ||
        domain.suppressed_prefix > domain.end - domain.start ||
        domain.suppressed_suffix > domain.end - domain.start - domain.suppressed_prefix)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    delete_scan scan = {.decoder = {.valid = true},
                        .caret = caret,
                        .boundary = domain.start + domain.suppressed_prefix,
                        .backward = backward,
                        .visible_start = domain.start + domain.suppressed_prefix,
                        .visible_end = domain.end - domain.suppressed_suffix};
    litryn_editor_delete_selection selection = {.outcome = LITRYN_EDITOR_DELETE_EDGE};

    const litryn_result status = stream_text(source, revision, result, text, domain, &scan);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!scan.decoder.valid)
    {
        selection.outcome = LITRYN_EDITOR_DELETE_NONINTERACTIVE;
    }
    else if (!scan.target_boundary)
    {
        selection.outcome = LITRYN_EDITOR_DELETE_NOT_GRAPHEME_BOUNDARY;
    }
    else if (scan.selected)
    {
        selection = scan.selection;
        selection.outcome = LITRYN_EDITOR_DELETE_SELECTED;
    }

    *out_selection = selection;
    *out_measurement = scan.measurement;
    return LITRYN_OK;
}

litryn_result litryn_editor_delete_validate_range(
    const litryn_source *source, litryn_u64 revision, const litryn_authored_result *result,
    litryn_authored_handle text, litryn_authored_delete_domain domain, size_t start, size_t end,
    litryn_editor_delete_selection *out_selection,
    litryn_editor_delete_pass_measurement *out_measurement)
{
    if (source == NULL || result == NULL || out_selection == NULL || out_measurement == NULL ||
        revision != litryn_source_revision(source) || domain.end > litryn_source_length(source) ||
        domain.start > domain.end || start < domain.start || start >= end || end > domain.end ||
        domain.suppressed_prefix > domain.end - domain.start ||
        domain.suppressed_suffix > domain.end - domain.start - domain.suppressed_prefix)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    delete_scan scan = {.decoder = {.valid = true},
                        .range = true,
                        .caret = start,
                        .range_end = end,
                        .visible_start = domain.start + domain.suppressed_prefix,
                        .visible_end = domain.end - domain.suppressed_suffix};
    const litryn_result status = stream_text(source, revision, result, text, domain, &scan);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_editor_delete_selection selected = {
        .outcome = !scan.decoder.valid ? LITRYN_EDITOR_DELETE_NONINTERACTIVE
                   : scan.selected     ? LITRYN_EDITOR_DELETE_SELECTED
                                       : LITRYN_EDITOR_DELETE_NOT_GRAPHEME_BOUNDARY,
        .start = start,
        .end = end};
    *out_selection = selected;
    *out_measurement = scan.measurement;
    return LITRYN_OK;
}

litryn_result litryn_editor_delete_survivors(const litryn_source *source, litryn_u64 revision,
                                             const litryn_authored_result *result,
                                             litryn_authored_handle text,
                                             litryn_authored_delete_domain domain,
                                             litryn_editor_delete_selection selected,
                                             litryn_editor_delete_selection *out_selection,
                                             litryn_editor_delete_pass_measurement *out_measurement)
{
    if (source == NULL || result == NULL || out_selection == NULL || out_measurement == NULL ||
        revision != litryn_source_revision(source) || domain.end > litryn_source_length(source) ||
        domain.start > selected.start || selected.start >= selected.end ||
        selected.end > domain.end || selected.outcome != LITRYN_EDITOR_DELETE_SELECTED ||
        domain.suppressed_prefix > domain.end - domain.start ||
        domain.suppressed_suffix > domain.end - domain.start - domain.suppressed_prefix)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    delete_scan scan = {.decoder = {.valid = true},
                        .selection = selected,
                        .visible_start = domain.start + domain.suppressed_prefix,
                        .visible_end = domain.end - domain.suppressed_suffix,
                        .surviving = true,
                        .seam_checked = selected.start == domain.start + domain.suppressed_prefix ||
                                        selected.end == domain.end - domain.suppressed_suffix,
                        .seam_valid = true,
                        .horizontal_only = true,
                        .segment_horizontal = true,
                        .representation_valid = true};
    const litryn_result status = stream_text(source, revision, result, text, domain, &scan);
    if (status != LITRYN_OK)
    {
        return status;
    }
    selected.retained_prefix = scan.retained_prefix;
    if (!scan.decoder.valid)
    {
        selected.outcome = LITRYN_EDITOR_DELETE_NONINTERACTIVE;
    }
    else if (!scan.seam_valid)
    {
        selected.outcome = LITRYN_EDITOR_DELETE_MERGED_SEAM;
    }
    else if (scan.horizontal_only || !scan.representation_valid ||
             (scan.saw_soft && scan.segment_horizontal))
    {
        selected.outcome = LITRYN_EDITOR_DELETE_UNREPRESENTABLE;
    }
    *out_selection = selected;
    *out_measurement = scan.measurement;
    return LITRYN_OK;
}

litryn_result litryn_editor_delete_validate_document_seam(
    const litryn_source *source, litryn_u64 revision, const litryn_authored_formatted_text *left,
    size_t start, const litryn_authored_formatted_text *right, size_t end, bool *out_valid,
    litryn_editor_delete_pass_measurement *out_measurement)
{
    if (source == NULL || left == NULL || right == NULL || out_valid == NULL ||
        out_measurement == NULL || revision != litryn_source_revision(source) ||
        start < left->visible_start || start > left->visible_end || end < right->visible_start ||
        end > right->visible_end || start > end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool prefix = start > left->visible_start;
    const bool suffix = end < right->visible_end;
    delete_scan scan = {.decoder = {.valid = true},
                        .selection = {.start = start, .end = end},
                        .visible_start = left->visible_start,
                        .visible_end = right->visible_end,
                        .surviving = true,
                        .validating = true,
                        .defer_projection_end = true,
                        .seam_checked = !prefix || !suffix,
                        .seam_valid = true,
                        .representation_valid = true};
    litryn_result status = LITRYN_OK;
    if (prefix)
    {
        status = stream_projection(source, revision, left->projection, &scan);
    }
    if (status == LITRYN_OK && scan.decoder.valid && suffix &&
        (!prefix || left->projection != right->projection))
    {
        status = stream_projection(source, revision, right->projection, &scan);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_valid = scan.decoder.valid && scan.seam_valid;
    *out_measurement = scan.measurement;
    return LITRYN_OK;
}

litryn_result litryn_editor_delete_validate_text_seam(
    const unsigned char *left, size_t left_length, const unsigned char *payload,
    size_t payload_length, const unsigned char *right, size_t right_length, bool *out_valid,
    size_t *out_joined, litryn_editor_delete_pass_measurement *out_measurement)
{
    if ((!left && left_length) || (!payload && payload_length) || (!right && right_length) ||
        !out_valid || !out_joined || !out_measurement)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_editor_delete_pass_measurement measured = {0};
    const unsigned char *parts[3] = {left, payload, right};
    const size_t lengths[3] = {left_length, payload_length, right_length};
    utf8proc_int32_t previous = 0, state = 0;
    bool have_previous = false, utf8 = true, boundaries = true;
    size_t joined = 0;
    for (size_t part = 0; part < 3 && utf8; ++part)
    {
        bool seam = have_previous && lengths[part];
        bool done = false;
        litryn_utf8_decoder decoder = {.valid = true};
        for (size_t i = 0; i < lengths[part] && utf8 && !done; ++i)
        {
            observe(&measured.bytes_decoded);
            if (!litryn_utf8_decode_byte(&decoder, parts[part][i]))
            {
                utf8 = decoder.valid;
                continue;
            }
            utf8proc_int32_t scalar = (utf8proc_int32_t)litryn_utf8_decoded_scalar(&decoder);
            if (part == 1 && scalar == '\t')
            {
                scalar = ' ';
            }
            observe(&measured.scalars_emitted);
            bool boundary = true;
            if (have_previous)
            {
                observe(&measured.boundary_calls);
                boundary = utf8proc_grapheme_break_stateful(previous, scalar, &state);
                boundaries = boundaries && (!seam || boundary);
            }
            previous = scalar;
            have_previous = true;
            /* The kept text after is read to its first boundary: the bytes before it continue
             * the grapheme the seam into it joins. */
            done = part == 2 && boundary;
            joined = part == 2 && !boundary ? i + 1 : joined;
            seam = false;
        }
        utf8 = utf8 && decoder.valid && decoder.have == 0;
    }
    *out_valid = utf8 && boundaries;
    *out_joined = utf8 ? joined : 0;
    *out_measurement = measured;
    return LITRYN_OK;
}

/* Validate the actual replacement stream, never a temporary deletion seam.
 * Projections retain their original coordinates. Payload scalars use a temporary
 * zero coordinate solely while emitting into the same stateful Unicode stream. */
litryn_result litryn_editor_boundary_validate_replacement(
    const litryn_source *source, litryn_u64 revision, const litryn_authored_formatted_text *left,
    size_t start, const litryn_authored_formatted_text *right, size_t end, const void *payload,
    size_t length, bool *out_valid, litryn_editor_delete_pass_measurement *out_measurement)
{
    if (source == NULL || left == NULL || right == NULL || payload == NULL || length == 0 ||
        out_valid == NULL || out_measurement == NULL ||
        revision != litryn_source_revision(source) || start < left->visible_start ||
        start > left->visible_end || end < right->visible_start || end > right->visible_end ||
        start > end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    delete_scan scan = {.decoder = {.valid = true},
                        .selection = {.start = start, .end = end},
                        .visible_start = left->visible_start,
                        .visible_end = right->visible_end,
                        .surviving = true,
                        .validating = true,
                        .range = true,
                        .defer_projection_end = true,
                        .seam_checked = true,
                        .result_boundaries_valid = true};
    litryn_result status = LITRYN_OK;
    if (start > left->visible_start)
    {
        status = stream_projection(source, revision, left->projection, &scan);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    bool valid = scan.decoder.valid;
    scan.visible_start = 0;
    scan.visible_end = SIZE_MAX;
    scan.surviving = false;
    scan.result_boundary_pending = true;
    litryn_utf8_decoder decoder = {.valid = true};
    const unsigned char *bytes = payload;
    for (size_t i = 0; i < length && valid && decoder.valid; ++i)
    {
        observe(&scan.measurement.bytes_decoded);
        if (litryn_utf8_decode_byte(&decoder, bytes[i]))
        {
            litryn_u32 scalar = litryn_utf8_decoded_scalar(&decoder);
            /* Literal input spells each tab as one intended U+0020. */
            if (scalar == '\t')
            {
                scalar = ' ';
            }
            emit_scalar(&scan, scalar, 0, 0, false, scalar == ' ');
        }
    }
    valid = valid && decoder.valid && decoder.have == 0;
    scan.visible_start = left->visible_start;
    scan.visible_end = right->visible_end;
    scan.surviving = true;
    scan.result_boundary_pending = true;
    if (valid && end < right->visible_end)
    {
        status = stream_projection(source, revision, right->projection, &scan);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_valid = valid && scan.decoder.valid && scan.result_boundaries_valid;
    *out_measurement = scan.measurement;
    return LITRYN_OK;
}

size_t litryn_editor_delete_state_bytes(void)
{
    return sizeof(delete_scan);
}

litryn_result litryn_editor_delete_select(const litryn_source *source, litryn_u64 revision,
                                          const litryn_authored_result *result,
                                          litryn_authored_handle text,
                                          litryn_authored_delete_domain domain, size_t caret,
                                          bool backward,
                                          litryn_editor_delete_selection *out_selection,
                                          litryn_editor_delete_measurement *out_measurement)
{
    if (out_selection == NULL || out_measurement == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_editor_delete_selection selected;
    litryn_editor_delete_measurement measurement = {.state_bytes = sizeof(delete_scan)};
    litryn_result status = litryn_editor_delete_discover(
        source, revision, result, text, domain, caret, backward, &selected, &measurement.original);
    if (status == LITRYN_OK && selected.outcome == LITRYN_EDITOR_DELETE_SELECTED)
    {
        status = litryn_editor_delete_survivors(source, revision, result, text, domain, selected,
                                                &selected, &measurement.surviving);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_selection = selected;
    *out_measurement = measurement;
    return LITRYN_OK;
}
