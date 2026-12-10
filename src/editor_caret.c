#include "editor_caret.h"
#include "editor_view_internal.h"
#include "editor_view_query.h"
#include "utf8.h"

#include <stdalign.h>

struct litryn_editor_caret_map
{
    litryn_allocator allocator;
    litryn_source_id source_id;
    litryn_u64 revision;
    size_t source_length;
    size_t run;
    size_t block;
    litryn_editor_caret_disposition disposition;
    litryn_editor_caret_reason reason;
    size_t stop_count;
    litryn_editor_caret_stop *stops;
    litryn_editor_caret_measurement measurement;
};

typedef struct utf8_scan
{
    litryn_editor_caret_map *map;
    size_t source_start;
    size_t offset;
    size_t inspected, spans;
    size_t scalar_count;
    size_t next_stop;
    size_t suppressed_prefix, visible_end;
    litryn_utf8_decoder decoder;
    bool emit;
} utf8_scan;

static bool add_size(size_t left, size_t right, size_t *out)
{
    if (left > SIZE_MAX - right)
    {
        return false;
    }
    *out = left + right;
    return true;
}

static bool valid_run_projection(const litryn_editor_view_run *run)
{
    const size_t length = run->fragment.origin.length;
    return run->line_prefix <= run->fragment.origin.start &&
           run->line_prefix_fragments <= run->fragment_index &&
           (run->line_prefix == 0 || run->fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK) &&
           run->suppressed_prefix <= length &&
           run->suppressed_suffix < length - run->suppressed_prefix &&
           ((run->suppressed_prefix == 0 && run->suppressed_suffix == 0) ||
            run->fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES);
}

static litryn_result scan_bytes(void *user, const unsigned char *bytes, size_t length)
{
    utf8_scan *scan = user;
    ++scan->spans;
    for (size_t i = 0; i < length && scan->decoder.valid; ++i)
    {
        if (scan->inspected == SIZE_MAX)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        ++scan->inspected;
        const bool complete = litryn_utf8_decode_byte(&scan->decoder, bytes[i]);
        ++scan->offset;
        if (complete)
        {
            if (scan->scalar_count == SIZE_MAX)
            {
                scan->decoder.valid = false;
                break;
            }
            ++scan->scalar_count;
            if (scan->emit && scan->offset > scan->suppressed_prefix &&
                scan->offset <= scan->visible_end)
            {
                size_t source_position;
                if (scan->next_stop >= scan->map->stop_count ||
                    !add_size(scan->source_start, scan->offset, &source_position))
                {
                    return LITRYN_ERROR_OVERFLOW;
                }
                scan->map->stops[scan->next_stop++] = (litryn_editor_caret_stop){
                    .run = scan->map->run,
                    .block = scan->map->block,
                    .display_byte_offset = scan->offset - scan->suppressed_prefix,
                    .scalar_ordinal = scan->scalar_count - scan->suppressed_prefix,
                    .source = {.source_id = scan->map->source_id,
                               .revision = scan->map->revision,
                               .position = source_position,
                               .affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
                };
            }
        }
    }
    return LITRYN_OK;
}

/* Hard-break prefix coverage is derived from contiguous ordinary fragments of
 * the same Text. Validate all relied-on literal bytes, including the unselected
 * portion of a partial supplier, with bounded streaming state. */
static litryn_result validate_line_prefix(const litryn_editor_view *view,
                                          const litryn_source *source, litryn_u64 revision,
                                          const litryn_editor_view_run *run, bool *valid,
                                          litryn_editor_caret_query_measurement *measurement)
{
    size_t remaining = run->line_prefix;
    size_t index = run->fragment_index;
    size_t hidden = 0;
    size_t position = run->fragment.origin.start;
    while (remaining != 0)
    {
        if (index == 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_authored_text_fragment fragment;
        litryn_result status =
            litryn_authored_result_text_fragment(view->result, run->text, --index, &fragment);
        ++measurement->ordinary_fragments_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (fragment.origin.source_entry != run->fragment.origin.source_entry ||
            fragment.origin.start > position ||
            fragment.origin.length != position - fragment.origin.start ||
            fragment.origin.length == 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t contribution = fragment.origin.length;
        if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
        {
            unsigned char byte;
            status = litryn_source_copy(source, revision, position - 1, 1, &byte);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (byte != ' ' || remaining != 1)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            utf8_scan scan = {.decoder = {.valid = true}};
            status = litryn_source_visit(source, revision, fragment.origin.start,
                                         fragment.origin.length, scan_bytes, &scan);
            ++measurement->literal_passes;
            measurement->literal_bytes_inspected += scan.inspected + 1;
            measurement->source_spans_visited += scan.spans;
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!scan.decoder.valid || scan.decoder.have != 0)
            {
                *valid = false;
            }
            contribution = 1;
        }
        else if (fragment.kind != LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE &&
                 fragment.kind != LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (contribution > remaining)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        hidden += contribution == fragment.origin.length ? 1u : 0u;
        position -= contribution;
        remaining -= contribution;
    }
    return hidden == run->line_prefix_fragments ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Validate the bounded source-backed suffix without constructing a cursor map.
 * In particular, a contributing prefix does not excuse invalid UTF-8 later in
 * that literal. Whole hidden atoms retain their canonical authored identity. */
static litryn_result validate_ordinary_extension(const litryn_editor_view *view,
                                                 const litryn_source *source, litryn_u64 revision,
                                                 const litryn_editor_view_run *run, bool *valid,
                                                 litryn_editor_caret_query_measurement *measurement)
{
    *valid = true;
    litryn_result prefix_status =
        validate_line_prefix(view, source, revision, run, valid, measurement);
    if (prefix_status != LITRYN_OK)
    {
        return prefix_status;
    }
    if (run->ordinary_extension == 0)
    {
        return run->ordinary_fragments == 0 ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (run->suppressed_suffix != 0 ||
        (run->fragment.kind != LITRYN_AUTHORED_TEXT_HARD_BREAK &&
         run->fragment.kind != LITRYN_AUTHORED_TEXT_LITERAL_BYTES &&
         run->fragment.kind != LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE &&
         run->fragment.kind != LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    measurement->scan_state_bytes = sizeof(utf8_scan);
    size_t position = run->fragment.origin.start + run->fragment.origin.length;
    if (run->fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
    {
        unsigned char last;
        litryn_result status = litryn_source_copy(source, revision, position - 1, 1, &last);
        ++measurement->literal_bytes_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (last != ' ')
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    size_t remaining = run->ordinary_extension;
    size_t index = run->fragment_index;
    size_t hidden = 0;
    while (remaining != 0)
    {
        if (index == SIZE_MAX)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        litryn_authored_text_fragment fragment;
        litryn_result status =
            litryn_authored_result_text_fragment(view->result, run->text, ++index, &fragment);
        ++measurement->ordinary_fragments_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (fragment.origin.source_entry != run->fragment.origin.source_entry ||
            fragment.origin.start != position || fragment.origin.length == 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t contribution = fragment.origin.length;
        if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
        {
            unsigned char byte;
            status = litryn_source_copy(source, revision, position, 1, &byte);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (byte != ' ' || remaining != 1)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            utf8_scan scan = {.decoder = {.valid = true}};
            status = litryn_source_visit(source, revision, position, fragment.origin.length,
                                         scan_bytes, &scan);
            ++measurement->literal_passes;
            measurement->literal_bytes_inspected += scan.inspected + 1;
            measurement->source_spans_visited += scan.spans;
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!scan.decoder.valid || scan.decoder.have != 0)
            {
                *valid = false;
            }
            contribution = 1;
        }
        else if (fragment.kind != LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE &&
                 fragment.kind != LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (contribution > remaining)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        hidden += contribution == fragment.origin.length ? 1u : 0u;
        position += contribution;
        remaining -= contribution;
    }
    return hidden == run->ordinary_fragments ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result allocate_map(litryn_allocator allocator, size_t stop_count,
                                  litryn_editor_caret_map **out_map)
{
    litryn_editor_caret_map *map = NULL;
    litryn_result status =
        litryn_allocate(allocator, sizeof(*map), alignof(litryn_editor_caret_map), (void **)&map);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *map = (litryn_editor_caret_map){0};
    map->allocator = allocator;
    map->measurement.allocation_calls = 1;
    map->measurement.allocated_bytes = sizeof(*map);
    if (stop_count != 0)
    {
        if (stop_count > SIZE_MAX / sizeof(*map->stops))
        {
            litryn_editor_caret_map_destroy(map);
            return LITRYN_ERROR_OVERFLOW;
        }
        const size_t bytes = stop_count * sizeof(*map->stops);
        status = litryn_allocate(allocator, bytes, alignof(litryn_editor_caret_stop),
                                 (void **)&map->stops);
        if (status != LITRYN_OK)
        {
            litryn_editor_caret_map_destroy(map);
            return status;
        }
        map->stop_count = stop_count;
        ++map->measurement.allocation_calls;
        if (!add_size(map->measurement.allocated_bytes, bytes, &map->measurement.allocated_bytes))
        {
            litryn_editor_caret_map_destroy(map);
            return LITRYN_ERROR_OVERFLOW;
        }
    }
    map->measurement.live_bytes = map->measurement.allocated_bytes;
    *out_map = map;
    return LITRYN_OK;
}

static litryn_result make_unsupported(litryn_allocator allocator, size_t run, size_t block,
                                      litryn_source_id source_id, litryn_u64 revision,
                                      size_t source_length, litryn_editor_caret_reason reason,
                                      size_t source_bytes_inspected,
                                      litryn_editor_caret_map **out_map)
{
    litryn_editor_caret_map *map = NULL;
    litryn_result status = allocate_map(allocator, 0, &map);
    if (status != LITRYN_OK)
    {
        return status;
    }
    map->source_id = source_id;
    map->revision = revision;
    map->source_length = source_length;
    map->run = run;
    map->block = block;
    map->disposition = LITRYN_EDITOR_CARET_UNSUPPORTED;
    map->reason = reason;
    map->measurement.source_bytes_inspected = source_bytes_inspected;
    *out_map = map;
    return LITRYN_OK;
}

static litryn_result two_stop_map(litryn_allocator allocator, size_t run_index,
                                  const litryn_editor_view_run *run, litryn_source_id source_id,
                                  litryn_u64 revision, size_t source_length, size_t display_length,
                                  litryn_editor_caret_map **out_map)
{
    size_t source_end;
    if (!add_size(run->fragment.origin.start, run->fragment.origin.length, &source_end) ||
        !add_size(source_end, run->ordinary_extension, &source_end))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_editor_caret_map *map = NULL;
    litryn_result status = allocate_map(allocator, 2, &map);
    if (status != LITRYN_OK)
    {
        return status;
    }
    map->source_id = source_id;
    map->revision = revision;
    map->source_length = source_length;
    map->run = run_index;
    map->block = run->block;
    map->disposition = LITRYN_EDITOR_CARET_INTERACTIVE;
    map->reason = LITRYN_EDITOR_CARET_REASON_NONE;
    map->measurement.display_bytes = display_length;
    map->measurement.scalar_stops_emitted = 2;
    map->stops[0] = (litryn_editor_caret_stop){
        .run = run_index,
        .block = run->block,
        .display_byte_offset = 0,
        .scalar_ordinal = 0,
        .source = {.source_id = source_id,
                   .revision = revision,
                   .position = run->fragment.origin.start - run->line_prefix,
                   .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
    };
    map->stops[1] = (litryn_editor_caret_stop){
        .run = run_index,
        .block = run->block,
        .display_byte_offset = display_length,
        .scalar_ordinal = 1,
        .source = {.source_id = source_id,
                   .revision = revision,
                   .position = source_end,
                   .affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
    };
    *out_map = map;
    return LITRYN_OK;
}

litryn_result litryn_editor_caret_map_create(litryn_allocator allocator,
                                             const litryn_editor_view *view, size_t run_index,
                                             const litryn_source *source,
                                             litryn_source_id source_id, litryn_u64 revision,
                                             size_t source_length,
                                             litryn_editor_caret_map **out_map)
{
    if (!litryn_allocator_is_valid(allocator) || view == NULL || source == NULL || out_map == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status =
        litryn_editor_view_validate_source(view, source, source_id, revision, source_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_editor_view_run run;
    status = litryn_editor_view_run_at(view, run_index, &run);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!valid_run_projection(&run) || run.fragment.origin.source_entry != 0 ||
        run.fragment.origin.start > source_length ||
        run.fragment.origin.length > source_length - run.fragment.origin.start ||
        run.ordinary_extension >
            source_length - run.fragment.origin.start - run.fragment.origin.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool valid_extension;
    litryn_editor_caret_query_measurement extension_work = {0};
    status = validate_ordinary_extension(view, source, revision, &run, &valid_extension,
                                         &extension_work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!valid_extension)
    {
        return make_unsupported(allocator, run_index, run.block, source_id, revision, source_length,
                                LITRYN_EDITOR_CARET_REASON_INVALID_UTF8,
                                extension_work.literal_bytes_inspected, out_map);
    }
    if (run.fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE ||
        run.fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK ||
        run.fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE ||
        run.fragment.kind == LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION ||
        run.fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE)
    {
        size_t display_length = 0;
        status = litryn_editor_view_copy_run_text(view, run_index, source, source_id, revision,
                                                  source_length, NULL, 0, &display_length, NULL);
        if (status != LITRYN_OK)
        {
            return status;
        }
        return two_stop_map(allocator, run_index, &run, source_id, revision, source_length,
                            display_length, out_map);
    }
    if (run.fragment.kind != LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
    {
        litryn_editor_caret_map *map = NULL;
        status =
            make_unsupported(allocator, run_index, run.block, source_id, revision, source_length,
                             LITRYN_EDITOR_CARET_REASON_UNSUPPORTED_FRAGMENT, 0, &map);
        if (status == LITRYN_OK)
        {
            *out_map = map;
        }
        return status;
    }

    utf8_scan count = {.source_start = run.fragment.origin.start, .decoder = {.valid = true}};
    status = litryn_source_visit(source, revision, run.fragment.origin.start,
                                 run.fragment.origin.length, scan_bytes, &count);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!count.decoder.valid || count.decoder.have != 0 ||
        count.offset != run.fragment.origin.length)
    {
        litryn_editor_caret_map *map = NULL;
        status =
            make_unsupported(allocator, run_index, run.block, source_id, revision, source_length,
                             LITRYN_EDITOR_CARET_REASON_INVALID_UTF8, count.inspected, &map);
        if (status == LITRYN_OK)
        {
            *out_map = map;
        }
        return status;
    }
    size_t stop_count;
    if (count.scalar_count < run.suppressed_prefix + run.suppressed_suffix ||
        !add_size(count.scalar_count - run.suppressed_prefix - run.suppressed_suffix, 1,
                  &stop_count))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_editor_caret_map *map = NULL;
    status = allocate_map(allocator, stop_count, &map);
    if (status != LITRYN_OK)
    {
        return status;
    }
    map->source_id = source_id;
    map->revision = revision;
    map->source_length = source_length;
    map->run = run_index;
    map->block = run.block;
    map->disposition = LITRYN_EDITOR_CARET_INTERACTIVE;
    map->reason = LITRYN_EDITOR_CARET_REASON_NONE;
    map->measurement.display_bytes =
        run.fragment.origin.length - run.suppressed_prefix - run.suppressed_suffix;
    map->stops[0] = (litryn_editor_caret_stop){
        .run = run_index,
        .block = run.block,
        .display_byte_offset = 0,
        .scalar_ordinal = 0,
        .source = {.source_id = source_id,
                   .revision = revision,
                   .position = run.fragment.origin.start + run.suppressed_prefix,
                   .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
    };
    utf8_scan emit = {
        .map = map,
        .source_start = run.fragment.origin.start,
        .next_stop = 1,
        .suppressed_prefix = run.suppressed_prefix,
        .visible_end = run.fragment.origin.length - run.suppressed_suffix,
        .decoder = {.valid = true},
        .emit = true,
    };
    status = litryn_source_visit(source, revision, run.fragment.origin.start,
                                 run.fragment.origin.length, scan_bytes, &emit);
    if (status != LITRYN_OK || !emit.decoder.valid || emit.decoder.have != 0 ||
        emit.next_stop != stop_count)
    {
        litryn_editor_caret_map_destroy(map);
        return status != LITRYN_OK ? status : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!add_size(count.inspected, emit.inspected, &map->measurement.source_bytes_inspected))
    {
        litryn_editor_caret_map_destroy(map);
        return LITRYN_ERROR_OVERFLOW;
    }
    map->stops[stop_count - 1].source.position += run.ordinary_extension;
    map->measurement.scalar_stops_emitted = stop_count;
    *out_map = map;
    return LITRYN_OK;
}

void litryn_editor_caret_map_destroy(litryn_editor_caret_map *map)
{
    if (map == NULL)
    {
        return;
    }
    const litryn_allocator allocator = map->allocator;
    if (map->stops != NULL)
    {
        litryn_deallocate(allocator, map->stops, map->stop_count * sizeof(*map->stops),
                          alignof(litryn_editor_caret_stop));
    }
    litryn_deallocate(allocator, map, sizeof(*map), alignof(litryn_editor_caret_map));
}

litryn_u32 litryn_editor_caret_map_version(const litryn_editor_caret_map *map)
{
    return map == NULL ? 0 : LITRYN_EDITOR_CARET_VERSION;
}

litryn_editor_caret_disposition
litryn_editor_caret_map_disposition(const litryn_editor_caret_map *map)
{
    return map == NULL ? LITRYN_EDITOR_CARET_UNSUPPORTED : map->disposition;
}

litryn_editor_caret_reason litryn_editor_caret_map_reason(const litryn_editor_caret_map *map)
{
    return map == NULL ? LITRYN_EDITOR_CARET_REASON_UNSUPPORTED_FRAGMENT : map->reason;
}

size_t litryn_editor_caret_map_stop_count(const litryn_editor_caret_map *map)
{
    return map == NULL ? 0 : map->stop_count;
}

litryn_result litryn_editor_caret_map_stop(const litryn_editor_caret_map *map, size_t index,
                                           litryn_editor_caret_stop *out_stop)
{
    if (map == NULL || out_stop == NULL || map->disposition != LITRYN_EDITOR_CARET_INTERACTIVE ||
        index >= map->stop_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_stop = map->stops[index];
    return LITRYN_OK;
}

bool litryn_editor_caret_map_find_display(const litryn_editor_caret_map *map,
                                          size_t display_byte_offset,
                                          litryn_editor_caret_stop *out_stop)
{
    if (map == NULL || out_stop == NULL || map->disposition != LITRYN_EDITOR_CARET_INTERACTIVE)
    {
        return false;
    }
    size_t low = 0;
    size_t high = map->stop_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (map->stops[middle].display_byte_offset < display_byte_offset)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    if (low >= map->stop_count || map->stops[low].display_byte_offset != display_byte_offset)
    {
        return false;
    }
    *out_stop = map->stops[low];
    return true;
}

litryn_editor_caret_measurement
litryn_editor_caret_map_measurement(const litryn_editor_caret_map *map)
{
    return map == NULL ? (litryn_editor_caret_measurement){0} : map->measurement;
}

litryn_result litryn_editor_caret_map_validate_source(const litryn_editor_caret_map *map,
                                                      const litryn_source *source,
                                                      litryn_source_id source_id,
                                                      litryn_u64 revision, size_t source_length)
{
    if (map == NULL || source == NULL || !litryn_source_id_is_valid(source_id) ||
        source_id.value != map->source_id.value)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != map->revision || litryn_source_revision(source) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    return source_length == map->source_length && litryn_source_length(source) == source_length
               ? LITRYN_OK
               : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_editor_caret_empty_block(const litryn_editor_view *view, size_t block_index,
                                              const litryn_source *source,
                                              litryn_source_id source_id, litryn_u64 revision,
                                              size_t source_length,
                                              litryn_editor_caret_disposition *out_disposition,
                                              litryn_editor_caret_reason *out_reason,
                                              litryn_authored_edit_caret *out_caret)
{
    if (view == NULL || source == NULL || out_disposition == NULL || out_reason == NULL ||
        out_caret == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status =
        litryn_editor_view_validate_source(view, source, source_id, revision, source_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_editor_view_block block;
    status = litryn_editor_view_block_at(view, block_index, &block);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_editor_caret_disposition disposition = LITRYN_EDITOR_CARET_UNSUPPORTED;
    litryn_editor_caret_reason reason = LITRYN_EDITOR_CARET_REASON_BLOCK_NOT_EMPTY;
    if (block.kind == LITRYN_EDITOR_VIEW_BLOCK_UNSUPPORTED)
    {
        reason = LITRYN_EDITOR_CARET_REASON_UNSUPPORTED_BLOCK;
    }
    else if (block.empty && !block.has_empty_insertion)
    {
        reason = LITRYN_EDITOR_CARET_REASON_NO_EMPTY_INSERTION;
    }
    else if (block.empty)
    {
        if (block.empty_insertion.source_entry != 0 || block.empty_insertion.length != 0 ||
            block.empty_insertion.start > source_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_authored_edit_caret caret = {
            .source_id = source_id,
            .revision = revision,
            .position = block.empty_insertion.start,
            .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        };
        *out_caret = caret;
        disposition = LITRYN_EDITOR_CARET_INTERACTIVE;
        reason = LITRYN_EDITOR_CARET_REASON_NONE;
    }
    *out_disposition = disposition;
    *out_reason = reason;
    return LITRYN_OK;
}

typedef struct query_scan
{
    litryn_utf8_decoder decoder;
    size_t wanted;
    size_t offset;
    size_t inspected;
    size_t spans;
    bool found;
} query_scan;

static litryn_result query_bytes(void *user, const unsigned char *bytes, size_t length)
{
    query_scan *scan = user;
    /* Nonempty spans partition a checked size_t source range: these operation-
     * local observations cannot exceed that range. Invalidity stops decoding,
     * not source_visit's remaining span traversal. */
    ++scan->spans;
    for (size_t i = 0; i < length && scan->decoder.valid; ++i)
    {
        ++scan->inspected;
        const bool complete = litryn_utf8_decode_byte(&scan->decoder, bytes[i]);
        ++scan->offset;
        if (complete && scan->offset == scan->wanted)
        {
            scan->found = true;
        }
    }
    return LITRYN_OK;
}

static litryn_result
query_run(const litryn_editor_view *view, size_t index, const litryn_source *source,
          litryn_source_id source_id, litryn_u64 revision, size_t source_length, bool source_query,
          bool selection_endpoint, size_t display_offset, litryn_authored_edit_caret caret,
          litryn_editor_caret_query_disposition *out_disposition,
          litryn_editor_caret_reason *out_reason, litryn_editor_caret_candidate *out_candidate,
          litryn_editor_caret_query_measurement *out_measurement)
{
    if (view == NULL || source == NULL || out_disposition == NULL || out_reason == NULL ||
        out_candidate == NULL ||
        (source_query && (caret.affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
                          caret.affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status =
        litryn_editor_view_validate_source(view, source, source_id, revision, source_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_editor_view_run run;
    litryn_editor_view_query_work record_work;
    status = litryn_editor_view_query_run(view, index, &run, &record_work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_authored_origin origin = run.fragment.origin;
    if (!valid_run_projection(&run) || origin.source_entry != 0 || origin.start > source_length ||
        origin.length > source_length - origin.start ||
        run.ordinary_extension > source_length - origin.start - origin.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (source_query)
    {
        if (caret.revision != revision)
        {
            return LITRYN_ERROR_REVISION_MISMATCH;
        }
        if (caret.source_id.value != source_id.value || caret.position > source_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    litryn_editor_caret_query_measurement measurement = {
        .queries = 1,
        .record_directory_nodes = record_work.directory_nodes,
        .record_page_owners = record_work.page_owners};
    litryn_editor_caret_query_disposition disposition = LITRYN_EDITOR_CARET_QUERY_NO_EXACT_BOUNDARY;
    litryn_editor_caret_reason reason = LITRYN_EDITOR_CARET_REASON_NONE;
    litryn_editor_caret_candidate candidate = {
        .run = index, .block = run.block, .source = {.source_id = source_id, .revision = revision}};
    bool valid_extension;
    status =
        validate_ordinary_extension(view, source, revision, &run, &valid_extension, &measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    bool found = false;
    const size_t visible_start = origin.start - run.line_prefix + run.suppressed_prefix;
    const size_t supplier_end = origin.start + origin.length - run.suppressed_suffix;
    const size_t end = supplier_end + run.ordinary_extension;
    const bool outside =
        source_query &&
        (caret.position < visible_start || caret.position > end ||
         (run.ordinary_extension != 0 && caret.position >= supplier_end && caret.position < end));
    if (!outside && run.fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
    {
        size_t wanted;
        if (!add_size(source_query
                          ? (caret.position == end ? supplier_end : caret.position) - visible_start
                          : display_offset,
                      run.suppressed_prefix, &wanted))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        query_scan scan = {.decoder = {.valid = true}, .wanted = wanted, .found = wanted == 0};
        ++measurement.literal_passes;
        if (measurement.scan_state_bytes < sizeof(scan))
        {
            measurement.scan_state_bytes = sizeof(scan);
        }
        status =
            litryn_source_visit(source, revision, origin.start, origin.length, query_bytes, &scan);
        if (status != LITRYN_OK)
        {
            return status;
        }
        measurement.literal_bytes_inspected += scan.inspected;
        measurement.source_spans_visited += scan.spans;
        if (!scan.decoder.valid || scan.decoder.have != 0)
        {
            disposition = LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE;
            reason = LITRYN_EDITOR_CARET_REASON_INVALID_UTF8;
        }
        else if (scan.offset != origin.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else if (scan.found && wanted >= run.suppressed_prefix &&
                 wanted <= origin.length - run.suppressed_suffix)
        {
            found = true;
            candidate.display_byte_offset = wanted - run.suppressed_prefix;
            candidate.source.position = origin.start + wanted;
            if (candidate.source.position == supplier_end)
            {
                candidate.source.position = end;
            }
        }
    }
    else if (!outside && (run.fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE ||
                          run.fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK ||
                          run.fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE ||
                          run.fragment.kind == LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION ||
                          run.fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE))
    {
        size_t display_length;
        status = litryn_editor_view_copy_run_text(view, index, source, source_id, revision,
                                                  source_length, NULL, 0, &display_length, NULL);
        if (status != LITRYN_OK)
        {
            return status;
        }
        /* copy_run_text performs one identical point lookup for this atom. */
        measurement.record_directory_nodes += record_work.directory_nodes;
        measurement.record_page_owners += record_work.page_owners;
        const bool first = source_query ? caret.position == visible_start : display_offset == 0;
        const bool last = source_query ? caret.position == end : display_offset == display_length;
        found = first || last;
        candidate.display_byte_offset = first ? 0 : display_length;
        candidate.source.position = first ? visible_start : end;
    }
    else if (!outside)
    {
        disposition = LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE;
        reason = LITRYN_EDITOR_CARET_REASON_UNSUPPORTED_FRAGMENT;
    }
    if (!valid_extension)
    {
        found = false;
        disposition = LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE;
        reason = LITRYN_EDITOR_CARET_REASON_INVALID_UTF8;
    }
    if (found)
    {
        candidate.source.affinity = candidate.display_byte_offset == 0
                                        ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                        : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        /* Selection endpoints have a justified source side on either side of
         * a strictly interior scalar boundary in one continuous literal run.
         * Atomic fragments and run edges retain their side-specific roles. */
        if (selection_endpoint && run.fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES &&
            candidate.source.position > visible_start && candidate.source.position < end)
        {
            candidate.source.affinity = caret.affinity;
        }
        if ((!source_query && !selection_endpoint) || candidate.source.affinity == caret.affinity)
        {
            disposition = LITRYN_EDITOR_CARET_QUERY_FOUND;
            measurement.candidates_produced = 1;
        }
    }
    *out_disposition = disposition;
    *out_reason = reason;
    if (disposition == LITRYN_EDITOR_CARET_QUERY_FOUND)
    {
        *out_candidate = candidate;
    }
    if (out_measurement != NULL)
    {
        *out_measurement = measurement;
    }
    return LITRYN_OK;
}

litryn_result litryn_editor_caret_query_display(
    const litryn_editor_view *view, size_t run, const litryn_source *source,
    litryn_source_id source_id, litryn_u64 revision, size_t source_length,
    size_t display_byte_offset, litryn_editor_caret_query_disposition *out_disposition,
    litryn_editor_caret_reason *out_reason, litryn_editor_caret_candidate *out_candidate,
    litryn_editor_caret_query_measurement *out_measurement)
{
    return query_run(view, run, source, source_id, revision, source_length, false, false,
                     display_byte_offset, (litryn_authored_edit_caret){0}, out_disposition,
                     out_reason, out_candidate, out_measurement);
}

litryn_result litryn_editor_caret_query_source(
    const litryn_editor_view *view, size_t run, const litryn_source *source,
    litryn_source_id source_id, litryn_u64 revision, size_t source_length,
    litryn_authored_edit_caret caret, litryn_editor_caret_query_disposition *out_disposition,
    litryn_editor_caret_reason *out_reason, litryn_editor_caret_candidate *out_candidate,
    litryn_editor_caret_query_measurement *out_measurement)
{
    return query_run(view, run, source, source_id, revision, source_length, true, false, 0, caret,
                     out_disposition, out_reason, out_candidate, out_measurement);
}

static size_t saturated_add(size_t a, size_t b)
{
    return b > SIZE_MAX - a ? SIZE_MAX : a + b;
}

static void add_query_measurement(litryn_editor_caret_query_measurement *out,
                                  litryn_editor_caret_query_measurement query)
{
    out->queries = saturated_add(out->queries, query.queries);
    out->record_directory_nodes =
        saturated_add(out->record_directory_nodes, query.record_directory_nodes);
    out->record_page_owners = saturated_add(out->record_page_owners, query.record_page_owners);
    out->ordinary_fragments_inspected =
        saturated_add(out->ordinary_fragments_inspected, query.ordinary_fragments_inspected);
    out->literal_passes = saturated_add(out->literal_passes, query.literal_passes);
    out->literal_bytes_inspected =
        saturated_add(out->literal_bytes_inspected, query.literal_bytes_inspected);
    out->source_spans_visited =
        saturated_add(out->source_spans_visited, query.source_spans_visited);
    out->candidates_produced = saturated_add(out->candidates_produced, query.candidates_produced);
    /* Queries allocate nothing. State is sequential, not cumulative live memory. */
    if (query.scan_state_bytes > out->scan_state_bytes)
    {
        out->scan_state_bytes = query.scan_state_bytes;
    }
}

static litryn_result measured_run(const litryn_editor_view *view, size_t index,
                                  litryn_editor_view_run *out,
                                  litryn_editor_caret_query_measurement *measurement)
{
    litryn_editor_view_query_work work;
    litryn_result status = litryn_editor_view_query_run(view, index, out, &work);
    if (status == LITRYN_OK)
    {
        measurement->record_directory_nodes =
            saturated_add(measurement->record_directory_nodes, work.directory_nodes);
        measurement->record_page_owners =
            saturated_add(measurement->record_page_owners, work.page_owners);
    }
    return status;
}

static litryn_result measured_block(const litryn_editor_view *view, size_t index,
                                    litryn_editor_view_block *out,
                                    litryn_editor_caret_query_measurement *measurement)
{
    litryn_editor_view_query_work work;
    litryn_result status = litryn_editor_view_query_block(view, index, out, &work);
    if (status == LITRYN_OK)
    {
        measurement->record_directory_nodes =
            saturated_add(measurement->record_directory_nodes, work.directory_nodes);
        measurement->record_page_owners =
            saturated_add(measurement->record_page_owners, work.page_owners);
    }
    return status;
}

static litryn_result block_origin(const litryn_editor_view *view, size_t index,
                                  litryn_editor_view_block *out_block, size_t *out_end,
                                  litryn_editor_caret_location_measurement *measurement)
{
    litryn_result status = measured_block(view, index, out_block, &measurement->query);
    if (status != LITRYN_OK)
    {
        return status;
    }
    ++measurement->block_records_probed;
    if (!out_block->has_whole_origin || out_block->whole_origin.source_entry != 0 ||
        !add_size(out_block->whole_origin.start, out_block->whole_origin.length, out_end))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

static litryn_result run_origin(const litryn_editor_view *view, size_t index,
                                litryn_editor_view_run *out_run, size_t *out_end,
                                litryn_editor_caret_location_measurement *measurement)
{
    litryn_result status = measured_run(view, index, out_run, &measurement->query);
    if (status != LITRYN_OK)
    {
        return status;
    }
    ++measurement->run_records_probed;
    if (!valid_run_projection(out_run) || out_run->fragment.origin.source_entry != 0 ||
        !add_size(out_run->fragment.origin.start, out_run->fragment.origin.length, out_end) ||
        !add_size(*out_end, out_run->ordinary_extension, out_end))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

static litryn_result try_run(const litryn_editor_view *view, const litryn_source *source,
                             litryn_source_id source_id, litryn_u64 revision, size_t source_length,
                             size_t run_index, litryn_authored_edit_caret caret,
                             bool selection_endpoint,
                             litryn_editor_caret_location_measurement *measurement, bool *out_found,
                             litryn_editor_visual_target *out_target,
                             litryn_editor_caret_location_reason *out_reason)
{
    litryn_editor_view_run run;
    size_t end;
    litryn_result status = run_origin(view, run_index, &run, &end, measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (caret.position < run.fragment.origin.start - run.line_prefix || caret.position > end)
    {
        return LITRYN_OK;
    }
    litryn_editor_caret_query_disposition disposition;
    litryn_editor_caret_reason reason;
    litryn_editor_caret_candidate candidate;
    litryn_editor_caret_query_measurement query;
    status = query_run(view, run_index, source, source_id, revision, source_length, true,
                       selection_endpoint, 0, caret, &disposition, &reason, &candidate, &query);
    if (status != LITRYN_OK)
    {
        return status;
    }
    add_query_measurement(&measurement->query, query);
    if (disposition == LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE)
    {
        *out_reason = LITRYN_EDITOR_CARET_LOCATION_REASON_NONINTERACTIVE_RUN;
    }
    else if (disposition == LITRYN_EDITOR_CARET_QUERY_FOUND)
    {
        *out_target =
            (litryn_editor_visual_target){.kind = LITRYN_EDITOR_VISUAL_RUN,
                                          .index = run_index,
                                          .display_byte_offset = candidate.display_byte_offset};
        *out_found = true;
    }

    return LITRYN_OK;
}

static litryn_result try_block(const litryn_editor_view *view, const litryn_source *source,
                               litryn_source_id source_id, litryn_u64 revision,
                               size_t source_length, size_t block_index,
                               litryn_authored_edit_caret caret, bool selection_endpoint,
                               litryn_editor_caret_location_measurement *measurement,
                               bool *out_found, litryn_editor_visual_target *out_target,
                               litryn_editor_caret_location_reason *out_reason)
{
    litryn_editor_view_block block;
    size_t block_end;
    litryn_result status = block_origin(view, block_index, &block, &block_end, measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (caret.position < block.whole_origin.start || caret.position > block_end)
    {
        return LITRYN_OK;
    }
    *out_reason = LITRYN_EDITOR_CARET_LOCATION_REASON_NO_EXACT_STOP;
    if (block.kind == LITRYN_EDITOR_VIEW_BLOCK_UNSUPPORTED ||
        (selection_endpoint && (block.kind != LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH || block.empty)))
    {
        *out_reason = LITRYN_EDITOR_CARET_LOCATION_REASON_UNSUPPORTED_BLOCK;
        return LITRYN_OK;
    }
    if (block.empty)
    {
        litryn_editor_caret_disposition disposition;
        litryn_editor_caret_reason reason;
        litryn_authored_edit_caret empty;
        status = litryn_editor_caret_empty_block(view, block_index, source, source_id, revision,
                                                 source_length, &disposition, &reason, &empty);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (disposition == LITRYN_EDITOR_CARET_INTERACTIVE && empty.position == caret.position &&
            empty.affinity == caret.affinity)
        {
            *out_target = (litryn_editor_visual_target){
                .kind = LITRYN_EDITOR_VISUAL_EMPTY_BLOCK,
                .index = block_index,
                .display_byte_offset = 0,
            };
            *out_found = true;
        }
        return LITRYN_OK;
    }
    if (block.run_count == 0)
    {
        return LITRYN_OK;
    }
    size_t low = 0;
    size_t high = block.run_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        litryn_editor_view_run run;
        size_t run_end;
        status = run_origin(view, block.first_run + middle, &run, &run_end, measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (run.fragment.origin.start - run.line_prefix <= caret.position)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    size_t candidates[2];
    size_t count = 0;
    if (caret.affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT)
    {
        if (low != 0)
        {
            candidates[count++] = low - 1;
        }
        if (low > 1)
        {
            candidates[count++] = low - 2;
        }
    }
    else
    {
        if (low > 1)
        {
            candidates[count++] = low - 2;
        }
        if (low != 0)
        {
            candidates[count++] = low - 1;
        }
    }
    for (size_t i = 0; i < count && !*out_found; ++i)
    {
        status = try_run(view, source, source_id, revision, source_length,
                         block.first_run + candidates[i], caret, selection_endpoint, measurement,
                         out_found, out_target, out_reason);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    return LITRYN_OK;
}

static litryn_result locate_source(litryn_allocator allocator, const litryn_editor_view *view,
                                   const litryn_source *source, litryn_source_id source_id,
                                   litryn_u64 revision, size_t source_length,
                                   litryn_authored_edit_caret caret, bool selection_endpoint,
                                   litryn_editor_caret_location_disposition *out_disposition,
                                   litryn_editor_caret_location_reason *out_reason,
                                   litryn_editor_visual_target *out_target,
                                   litryn_editor_caret_location_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || view == NULL || source == NULL ||
        out_disposition == NULL || out_reason == NULL || out_target == NULL ||
        caret.affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        caret.affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status =
        litryn_editor_view_validate_source(view, source, source_id, revision, source_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (caret.source_id.value != source_id.value || caret.revision != revision)
    {
        return caret.revision != revision ? LITRYN_ERROR_REVISION_MISMATCH
                                          : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (caret.position > source_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_editor_caret_location_measurement measurement = {0};
    litryn_editor_caret_location_reason reason = LITRYN_EDITOR_CARET_LOCATION_REASON_NO_BLOCK;
    litryn_editor_visual_target target = {0};
    bool found = false;
    size_t low = 0;
    if (litryn_editor_view_is_persistent(view))
    {
        litryn_editor_view_query_work work;
        status = litryn_editor_view_source_upper_bound(view, caret.position, &low, &work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        measurement.directory_nodes_probed = work.directory_nodes;
        measurement.page_owners_probed = work.page_owners;
    }
    else
    {
        const size_t block_count = litryn_editor_view_block_count(view);
        size_t high = block_count;
        while (low < high)
        {
            const size_t middle = low + (high - low) / 2;
            litryn_editor_view_block block;
            size_t block_end;
            status = block_origin(view, middle, &block, &block_end, &measurement);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (block.whole_origin.start <= caret.position)
            {
                low = middle + 1;
            }
            else
            {
                high = middle;
            }
        }
    }
    size_t candidates[2];
    size_t count = 0;
    if (caret.affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT)
    {
        if (low != 0)
        {
            candidates[count++] = low - 1;
        }
        if (low > 1)
        {
            candidates[count++] = low - 2;
        }
    }
    else
    {
        if (low > 1)
        {
            candidates[count++] = low - 2;
        }
        if (low != 0)
        {
            candidates[count++] = low - 1;
        }
    }
    for (size_t i = 0; i < count && !found; ++i)
    {
        status = try_block(view, source, source_id, revision, source_length, candidates[i], caret,
                           selection_endpoint, &measurement, &found, &target, &reason);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    if (!found && reason == LITRYN_EDITOR_CARET_LOCATION_REASON_NONE)
    {
        reason = LITRYN_EDITOR_CARET_LOCATION_REASON_NO_EXACT_STOP;
    }
    *out_disposition =
        found ? LITRYN_EDITOR_CARET_LOCATION_FOUND : LITRYN_EDITOR_CARET_LOCATION_NOT_FOUND;
    *out_reason = found ? LITRYN_EDITOR_CARET_LOCATION_REASON_NONE : reason;
    if (found)
    {
        *out_target = target;
    }
    if (out_measurement != NULL)
    {
        *out_measurement = measurement;
    }
    return LITRYN_OK;
}

litryn_result litryn_editor_caret_locate_source(
    litryn_allocator allocator, const litryn_editor_view *view, const litryn_source *source,
    litryn_source_id source_id, litryn_u64 revision, size_t source_length,
    litryn_authored_edit_caret caret, litryn_editor_caret_location_disposition *out_disposition,
    litryn_editor_caret_location_reason *out_reason, litryn_editor_visual_target *out_target,
    litryn_editor_caret_location_measurement *out_measurement)
{
    return locate_source(allocator, view, source, source_id, revision, source_length, caret, false,
                         out_disposition, out_reason, out_target, out_measurement);
}

litryn_result litryn_editor_selection_locate_endpoint(
    const litryn_editor_view *view, const litryn_authored_result *result,
    const litryn_source *source, litryn_source_id source_id, litryn_u64 revision,
    size_t source_length, litryn_authored_edit_caret caret,
    litryn_editor_caret_location_disposition *out_disposition,
    litryn_editor_caret_location_reason *out_reason, litryn_editor_selection_endpoint *out_endpoint,
    litryn_editor_caret_location_measurement *out_measurement)
{
    if (out_endpoint == NULL || view == NULL || view->source_identity != source ||
        litryn_editor_view_validate_result(view, result) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_editor_visual_target target;
    litryn_editor_caret_location_disposition disposition;
    litryn_editor_caret_location_reason reason;
    litryn_editor_caret_location_measurement measurement;
    if (out_disposition == NULL || out_reason == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_result status =
        locate_source(view->allocator, view, source, source_id, revision, source_length, caret,
                      true, &disposition, &reason, &target, &measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (disposition == LITRYN_EDITOR_CARET_LOCATION_FOUND)
    {
        *out_endpoint = (litryn_editor_selection_endpoint){.view = view,
                                                           .result = result,
                                                           .source_identity = source,
                                                           .source_length = source_length,
                                                           .source = caret,
                                                           .target = target};
    }
    *out_disposition = disposition;
    *out_reason = reason;
    if (out_measurement != NULL)
    {
        *out_measurement = measurement;
    }
    return LITRYN_OK;
}

/* Endpoints have already validated their complete runs. Validate every intervening
 * fragment once, including literal bytes outside no endpoint, without allocating. */
static litryn_result selection_extent(const litryn_editor_view *view, const litryn_source *source,
                                      size_t source_length,
                                      const litryn_editor_selection_range *range,
                                      bool *out_supported,
                                      litryn_editor_caret_location_measurement *measurement)
{
    *out_supported = false;
    const size_t first = range->endpoints[0].target.index;
    const size_t last = range->endpoints[1].target.index;
    if (range->endpoints[0].target.kind != LITRYN_EDITOR_VISUAL_RUN ||
        range->endpoints[1].target.kind != LITRYN_EDITOR_VISUAL_RUN || first > last ||
        range->endpoints[0].source.position >= range->endpoints[1].source.position)
    {
        return LITRYN_OK;
    }
    litryn_editor_view_run previous = {0};
    size_t previous_end = 0;
    for (size_t i = first;; ++i)
    {
        litryn_editor_view_run run;
        size_t end;
        litryn_result status = run_origin(view, i, &run, &end, measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (end > source_length || run.fragment.origin.length == 0 ||
            (run.fragment.kind != LITRYN_AUTHORED_TEXT_LITERAL_BYTES &&
             run.fragment.kind != LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE &&
             run.fragment.kind != LITRYN_AUTHORED_TEXT_HARD_BREAK &&
             run.fragment.kind != LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE &&
             run.fragment.kind != LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION &&
             run.fragment.kind != LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE))
        {
            return LITRYN_OK;
        }
        if (i == first)
        {
            litryn_editor_view_block block;
            status = measured_block(view, run.block, &block, &measurement->query);
            ++measurement->block_records_probed;
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (block.kind != LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH || block.empty)
            {
                return LITRYN_OK;
            }
        }
        else if (run.block != previous.block ||
                 !litryn_authored_handle_equal(run.text, previous.text) ||
                 previous.fragment_index == SIZE_MAX ||
                 previous.ordinary_fragments > SIZE_MAX - previous.fragment_index - 1 ||
                 run.line_prefix_fragments > run.fragment_index ||
                 run.fragment_index - run.line_prefix_fragments !=
                     previous.fragment_index + previous.ordinary_fragments + 1 ||
                 run.fragment.origin.start - run.line_prefix + run.suppressed_prefix !=
                     previous_end)
        {
            return LITRYN_OK;
        }
        if (i != first && i != last)
        {
            litryn_editor_caret_query_disposition disposition;
            litryn_editor_caret_reason reason;
            litryn_editor_caret_candidate candidate;
            litryn_editor_caret_query_measurement query;
            status = query_run(
                view, i, source, range->selection.source_id, range->selection.revision,
                source_length, false, true, 0,
                (litryn_authored_edit_caret){.affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
                &disposition, &reason, &candidate, &query);
            if (status != LITRYN_OK)
            {
                return status;
            }
            add_query_measurement(&measurement->query, query);
            if (disposition != LITRYN_EDITOR_CARET_QUERY_FOUND)
            {
                return LITRYN_OK;
            }
        }
        if (i == last)
        {
            break;
        }
        previous = run;
        previous_end = end - run.suppressed_suffix;
    }
    *out_supported = true;
    return LITRYN_OK;
}

litryn_result
litryn_editor_selection_same_text(const litryn_editor_selection_range *range, bool *out_supported,
                                  litryn_editor_caret_location_measurement *out_measurement)
{
    if (range == NULL || out_supported == NULL || out_measurement == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_editor_selection_endpoint first = range->endpoints[0];
    const litryn_editor_selection_endpoint last = range->endpoints[1];
    if (first.view != last.view || first.result != last.result ||
        first.source_identity != last.source_identity ||
        first.source_length != last.source_length ||
        first.source.revision != last.source.revision ||
        !litryn_source_id_equal(first.source.source_id, last.source.source_id) ||
        litryn_editor_view_validate_result(first.view, first.result) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_editor_view_validate_source(
        first.view, first.source_identity, first.source.source_id, first.source.revision,
        first.source_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    bool supported;
    litryn_editor_caret_location_measurement work = {0};
    status = selection_extent(first.view, first.source_identity, first.source_length, range,
                              &supported, &work);
    if (status == LITRYN_OK)
    {
        *out_supported = supported;
        *out_measurement = work;
    }
    return status;
}

static litryn_result selection_structure(const litryn_editor_view *view,
                                         const litryn_authored_result *result,
                                         const litryn_source *source, litryn_source_id source_id,
                                         litryn_u64 revision, size_t source_length,
                                         litryn_editor_visual_target target,
                                         litryn_editor_selection_endpoint *out, bool *found,
                                         litryn_editor_caret_location_measurement *work)
{
    *found = false;
    if ((target.kind != LITRYN_EDITOR_VISUAL_BLOCK_BOUNDARY &&
         target.kind != LITRYN_EDITOR_VISUAL_EMPTY_BLOCK) ||
        target.display_byte_offset >
            (target.kind == LITRYN_EDITOR_VISUAL_BLOCK_BOUNDARY ? 1u : 0u) ||
        target.index >= litryn_editor_view_block_count(view))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_editor_view_block block;
    litryn_result status = measured_block(view, target.index, &block, &work->query);
    ++work->block_records_probed;
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!block.has_whole_origin || block.whole_origin.source_entry != 0 ||
        block.whole_origin.start > source_length ||
        block.whole_origin.length > source_length - block.whole_origin.start)
    {
        return LITRYN_OK;
    }
    if (target.kind == LITRYN_EDITOR_VISUAL_EMPTY_BLOCK &&
        (!block.empty || !block.has_empty_insertion ||
         block.kind != LITRYN_EDITOR_VIEW_BLOCK_BLANKLINE))
    {
        return LITRYN_OK;
    }
    const bool after =
        target.kind == LITRYN_EDITOR_VISUAL_BLOCK_BOUNDARY && target.display_byte_offset == 1;
    *out = (litryn_editor_selection_endpoint){
        .view = view,
        .result = result,
        .source_identity = source,
        .source_length = source_length,
        .source = {source_id, revision,
                   block.whole_origin.start + (after ? block.whole_origin.length : 0),
                   after ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
        .target = target};
    *found = true;
    return LITRYN_OK;
}

static litryn_authored_selection_role selection_role(litryn_editor_visual_target target)
{
    return target.kind == LITRYN_EDITOR_VISUAL_EMPTY_BLOCK ? LITRYN_AUTHORED_SELECTION_EMPTY_BLOCK
           : target.kind == LITRYN_EDITOR_VISUAL_BLOCK_BOUNDARY
               ? (target.display_byte_offset == 0 ? LITRYN_AUTHORED_SELECTION_BEFORE_BLOCK
                                                  : LITRYN_AUTHORED_SELECTION_AFTER_BLOCK)
               : LITRYN_AUTHORED_SELECTION_TEXT;
}

static litryn_result locate_structure(const litryn_editor_view *view,
                                      const litryn_authored_result *result,
                                      const litryn_source *source, size_t source_length,
                                      litryn_authored_edit_caret caret,
                                      litryn_authored_selection_role role,
                                      litryn_editor_selection_endpoint *out, bool *found,
                                      litryn_editor_caret_location_measurement *work)
{
    *found = false;
    if (role < LITRYN_AUTHORED_SELECTION_BEFORE_BLOCK ||
        role > LITRYN_AUTHORED_SELECTION_EMPTY_BLOCK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t low = 0;
    size_t high = litryn_editor_view_block_count(view);
    const bool after = role == LITRYN_AUTHORED_SELECTION_AFTER_BLOCK;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        litryn_editor_view_block block;
        litryn_result status = measured_block(view, mid, &block, &work->query);
        ++work->block_records_probed;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!block.has_whole_origin || block.whole_origin.start > source_length ||
            block.whole_origin.length > source_length - block.whole_origin.start)
        {
            return LITRYN_OK;
        }
        const size_t position = block.whole_origin.start + (after ? block.whole_origin.length : 0);
        if (position < caret.position)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    if (low == litryn_editor_view_block_count(view))
    {
        return LITRYN_OK;
    }
    litryn_editor_selection_endpoint endpoint;
    litryn_result status = selection_structure(
        view, result, source, caret.source_id, caret.revision, source_length,
        (litryn_editor_visual_target){role == LITRYN_AUTHORED_SELECTION_EMPTY_BLOCK
                                          ? LITRYN_EDITOR_VISUAL_EMPTY_BLOCK
                                          : LITRYN_EDITOR_VISUAL_BLOCK_BOUNDARY,
                                      low, after ? 1u : 0u},
        &endpoint, found, work);
    if (status == LITRYN_OK && *found)
    {
        *found = endpoint.source.position == caret.position &&
                 endpoint.source.affinity == caret.affinity;
        if (*found)
        {
            *out = endpoint;
        }
    }
    return status;
}

static litryn_result selection_order(const litryn_editor_view *view,
                                     const litryn_editor_selection_range *mapped,
                                     litryn_editor_selection_measurement *measurement,
                                     bool *ordered)
{
    if (mapped->endpoints[0].target.kind == LITRYN_EDITOR_VISUAL_RUN &&
        mapped->endpoints[1].target.kind == LITRYN_EDITOR_VISUAL_RUN)
    {
        *ordered = mapped->endpoints[0].target.index <= mapped->endpoints[1].target.index &&
                   mapped->endpoints[0].source.position < mapped->endpoints[1].source.position;
        return LITRYN_OK;
    }
    litryn_result status;
    size_t blocks[2];
    size_t ranks[2];
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_editor_visual_target t = mapped->endpoints[i].target;
        if (t.kind == LITRYN_EDITOR_VISUAL_RUN)
        {
            litryn_editor_view_run run;
            status = measured_run(view, t.index, &run, &measurement->endpoints[i].query);
            if (status != LITRYN_OK)
            {
                return status;
            }
            blocks[i] = run.block;
            ranks[i] = 1;
        }
        else
        {
            blocks[i] = t.index;
            ranks[i] = t.kind == LITRYN_EDITOR_VISUAL_EMPTY_BLOCK ? 1 : t.display_byte_offset * 2;
        }
    }
    if (blocks[0] > blocks[1] ||
        (blocks[0] == blocks[1] &&
         (ranks[0] > ranks[1] ||
          (ranks[0] == ranks[1] &&
           (mapped->endpoints[0].target.kind != LITRYN_EDITOR_VISUAL_RUN ||
            mapped->endpoints[1].target.kind != LITRYN_EDITOR_VISUAL_RUN ||
            mapped->endpoints[0].source.position >= mapped->endpoints[1].source.position)))) ||
        mapped->endpoints[0].source.position > mapped->endpoints[1].source.position)
    {
        *ordered = false;
        return LITRYN_OK;
    }
    *ordered = true;
    return LITRYN_OK;
}

litryn_result litryn_editor_selection_map_range(
    const litryn_editor_view *view, const litryn_authored_result *result,
    const litryn_source *source, size_t source_length,
    litryn_authored_edit_post_selection selection,
    litryn_editor_selection_disposition *out_disposition,
    litryn_editor_selection_reason *out_reason, litryn_editor_selection_range *out_range,
    litryn_editor_selection_measurement *out_measurement)
{
    if (out_disposition == NULL || out_reason == NULL || out_range == NULL ||
        (selection.length == 0 && selection.roles[0] == LITRYN_AUTHORED_SELECTION_TEXT &&
         selection.roles[1] == LITRYN_AUTHORED_SELECTION_TEXT) ||
        selection.start > source_length || selection.length > source_length - selection.start ||
        selection.start_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        selection.start_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS ||
        selection.end_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        selection.end_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (view == NULL || view->source_identity != source ||
        litryn_editor_view_validate_result(view, result) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result association = litryn_editor_view_validate_source(
        view, source, selection.source_id, selection.revision, source_length);
    if (association != LITRYN_OK)
    {
        return association;
    }
    litryn_editor_selection_range mapped = {.selection = selection};
    litryn_editor_selection_measurement measurement = {0};
    litryn_editor_selection_reason reason = LITRYN_EDITOR_SELECTION_NONE;
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_authored_edit_caret caret = {
            .source_id = selection.source_id,
            .revision = selection.revision,
            .position = selection.start + (i == 0 ? 0 : selection.length),
            .affinity = i == 0 ? selection.start_affinity : selection.end_affinity};
        if (selection.roles[i] != LITRYN_AUTHORED_SELECTION_TEXT)
        {
            bool found;
            litryn_result status =
                locate_structure(view, result, source, source_length, caret, selection.roles[i],
                                 &mapped.endpoints[i], &found, &measurement.endpoints[i]);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!found)
            {
                reason = i == 0 ? LITRYN_EDITOR_SELECTION_START : LITRYN_EDITOR_SELECTION_END;
                break;
            }
            continue;
        }
        litryn_editor_caret_location_disposition disposition;
        litryn_editor_caret_location_reason endpoint_reason;
        const litryn_result status = litryn_editor_selection_locate_endpoint(
            view, result, source, selection.source_id, selection.revision, source_length, caret,
            &disposition, &endpoint_reason, &mapped.endpoints[i], &measurement.endpoints[i]);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (disposition != LITRYN_EDITOR_CARET_LOCATION_FOUND)
        {
            reason = i == 0 ? LITRYN_EDITOR_SELECTION_START : LITRYN_EDITOR_SELECTION_END;
            break;
        }
    }
    if (reason == LITRYN_EDITOR_SELECTION_NONE)
    {
        bool ordered;
        litryn_result status = selection_order(view, &mapped, &measurement, &ordered);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!ordered)
        {
            reason = LITRYN_EDITOR_SELECTION_SHAPE;
        }
    }
    if (reason == LITRYN_EDITOR_SELECTION_NONE)
    {
        *out_range = mapped;
    }
    *out_disposition = reason == LITRYN_EDITOR_SELECTION_NONE ? LITRYN_EDITOR_SELECTION_MAPPED
                                                              : LITRYN_EDITOR_SELECTION_UNSUPPORTED;
    *out_reason = reason;
    if (out_measurement != NULL)
    {
        *out_measurement = measurement;
    }
    return LITRYN_OK;
}

litryn_result litryn_editor_selection_resolve_display(
    const litryn_editor_view *view, const litryn_authored_result *result,
    const litryn_source *source, litryn_source_id source_id, litryn_u64 revision,
    size_t source_length, litryn_editor_visual_range visual,
    litryn_editor_selection_disposition *out_disposition, litryn_editor_selection_range *out_range,
    litryn_editor_selection_measurement *out_measurement)
{
    if (view == NULL || source == NULL || out_disposition == NULL || out_range == NULL ||
        view->source_identity != source ||
        litryn_editor_view_validate_result(view, result) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status =
        litryn_editor_view_validate_source(view, source, source_id, revision, source_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_editor_selection_measurement measurement = {0};
    litryn_editor_selection_range mapped = {0};
    litryn_editor_selection_disposition disposition = LITRYN_EDITOR_SELECTION_UNSUPPORTED;
    if ((visual.start.kind == LITRYN_EDITOR_VISUAL_RUN &&
         visual.start.index >= litryn_editor_view_run_count(view)) ||
        (visual.end.kind == LITRYN_EDITOR_VISUAL_RUN &&
         visual.end.index >= litryn_editor_view_run_count(view)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_editor_visual_target target = i == 0 ? visual.start : visual.end;
        if (target.kind != LITRYN_EDITOR_VISUAL_RUN)
        {
            bool found;
            status = selection_structure(view, result, source, source_id, revision, source_length,
                                         target, &mapped.endpoints[i], &found,
                                         &measurement.endpoints[i]);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!found)
            {
                goto done;
            }
            continue;
        }
        if (target.index >= litryn_editor_view_run_count(view))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_authored_edit_caret requested = {
            .affinity =
                i == 0 ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
        litryn_editor_caret_query_disposition query;
        litryn_editor_caret_reason reason;
        litryn_editor_caret_candidate candidate;
        status = query_run(view, target.index, source, source_id, revision, source_length, false,
                           true, target.display_byte_offset, requested, &query, &reason, &candidate,
                           &measurement.endpoints[i].query);
        ++measurement.endpoints[i].run_records_probed;
        if (status != LITRYN_OK)
        {
            return status;
        }
        /* A DOM boundary may use either adjoining run. Only transfer to the
         * requested side when both runs prove the identical same-Text source
         * boundary. This is not snapping or an alternate source-affinity query. */
        if (query == LITRYN_EDITOR_CARET_QUERY_NO_EXACT_BOUNDARY)
        {
            litryn_editor_view_run current;
            litryn_editor_view_run adjacent;
            status = measured_run(view, target.index, &current, &measurement.endpoints[i].query);
            if (status != LITRYN_OK)
            {
                return status;
            }
            const size_t width = current.fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES
                                     ? current.fragment.origin.length - current.suppressed_prefix -
                                           current.suppressed_suffix
                                     : 1;
            const bool next = i == 0;
            if ((next && (target.display_byte_offset != width ||
                          target.index + 1 >= litryn_editor_view_run_count(view))) ||
                (!next && (target.display_byte_offset != 0 || target.index == 0)))
            {
                goto endpoint_edge;
            }
            const size_t adjacent_index = next ? target.index + 1 : target.index - 1;
            status = measured_run(view, adjacent_index, &adjacent, &measurement.endpoints[i].query);
            measurement.endpoints[i].run_records_probed += 2;
            if (status != LITRYN_OK)
            {
                return status;
            }
            const litryn_editor_view_run left = next ? current : adjacent;
            const litryn_editor_view_run right = next ? adjacent : current;
            size_t end;
            if (!valid_run_projection(&left) || !valid_run_projection(&right) ||
                left.block != right.block || !litryn_authored_handle_equal(left.text, right.text) ||
                left.fragment_index == SIZE_MAX ||
                left.ordinary_fragments > SIZE_MAX - left.fragment_index - 1 ||
                right.line_prefix_fragments > right.fragment_index ||
                right.fragment_index - right.line_prefix_fragments !=
                    left.fragment_index + left.ordinary_fragments + 1 ||
                left.fragment.origin.source_entry != right.fragment.origin.source_entry ||
                !add_size(left.fragment.origin.start, left.fragment.origin.length, &end) ||
                !add_size(end, left.ordinary_extension, &end) ||
                end - left.suppressed_suffix !=
                    right.fragment.origin.start - right.line_prefix + right.suppressed_prefix)
            {
                goto endpoint_edge;
            }
            target.index = adjacent_index;
            target.display_byte_offset =
                next ? 0
                     : (adjacent.fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES
                            ? adjacent.fragment.origin.length - adjacent.suppressed_prefix -
                                  adjacent.suppressed_suffix
                            : 1);
            litryn_editor_caret_query_measurement extra;
            status = query_run(view, target.index, source, source_id, revision, source_length,
                               false, true, target.display_byte_offset, requested, &query, &reason,
                               &candidate, &extra);
            if (status != LITRYN_OK)
            {
                return status;
            }
            add_query_measurement(&measurement.endpoints[i].query, extra);
        }
    endpoint_edge:
        /* At a document/owner edge, the endpoint retains its actual content
         * side even when that is the range's empty endpoint slice. This exact
         * run edge is not a guessed source position or a collapsed caret move. */
        if (query == LITRYN_EDITOR_CARET_QUERY_NO_EXACT_BOUNDARY)
        {
            litryn_editor_view_run edge;
            status = measured_run(view, target.index, &edge, &measurement.endpoints[i].query);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!valid_run_projection(&edge))
            {
                goto done;
            }
            const size_t width =
                edge.fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES
                    ? edge.fragment.origin.length - edge.suppressed_prefix - edge.suppressed_suffix
                    : 1;
            if (target.display_byte_offset != 0 && target.display_byte_offset != width)
            {
                goto done;
            }
            const litryn_authored_edit_caret side = {
                .affinity = target.display_byte_offset == 0 ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                                            : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
            litryn_editor_caret_query_measurement extra;
            status = query_run(view, target.index, source, source_id, revision, source_length,
                               false, true, target.display_byte_offset, side, &query, &reason,
                               &candidate, &extra);
            if (status != LITRYN_OK)
            {
                return status;
            }
            add_query_measurement(&measurement.endpoints[i].query, extra);
        }
        if (query != LITRYN_EDITOR_CARET_QUERY_FOUND)
        {
            goto done;
        }
        mapped.endpoints[i] = (litryn_editor_selection_endpoint){.view = view,
                                                                 .result = result,
                                                                 .source_identity = source,
                                                                 .source_length = source_length,
                                                                 .source = candidate.source,
                                                                 .target = target};
    }
    bool ordered;
    status = selection_order(view, &mapped, &measurement, &ordered);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!ordered)
    {
        goto done;
    }
    mapped.selection = (litryn_authored_edit_post_selection){
        .source_id = source_id,
        .revision = revision,
        .start = mapped.endpoints[0].source.position,
        .length = mapped.endpoints[1].source.position - mapped.endpoints[0].source.position,
        .start_affinity = mapped.endpoints[0].source.affinity,
        .end_affinity = mapped.endpoints[1].source.affinity,
        .roles = {selection_role(mapped.endpoints[0].target),
                  selection_role(mapped.endpoints[1].target)}};
    disposition = LITRYN_EDITOR_SELECTION_MAPPED;
    *out_range = mapped;
done:
    *out_disposition = disposition;
    if (out_measurement != NULL)
    {
        *out_measurement = measurement;
    }
    return LITRYN_OK;
}

litryn_result litryn_editor_paragraph_clear_resolve_display(
    const litryn_editor_view *view, const litryn_authored_result *result,
    const litryn_source *source, litryn_source_id source_id, litryn_u64 revision,
    size_t source_length, litryn_editor_visual_range visual,
    litryn_editor_selection_disposition *out_disposition,
    litryn_editor_paragraph_clear_selection *out_selection,
    litryn_editor_selection_measurement *out_measurement)
{
    if (view == NULL || source == NULL || out_disposition == NULL || out_selection == NULL ||
        view->source_identity != source ||
        litryn_editor_view_validate_result(view, result) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status =
        litryn_editor_view_validate_source(view, source, source_id, revision, source_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_editor_selection_measurement work = {0};
    litryn_editor_selection_disposition disposition = LITRYN_EDITOR_SELECTION_UNSUPPORTED;
    litryn_editor_paragraph_clear_selection selected = {0};
    if (visual.start.kind != LITRYN_EDITOR_VISUAL_RUN ||
        visual.end.kind != LITRYN_EDITOR_VISUAL_RUN || visual.start.index > visual.end.index)
    {
        goto done;
    }
    if (visual.end.index >= litryn_editor_view_run_count(view))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_editor_view_run first;
    litryn_editor_view_run last;
    status = measured_run(view, visual.start.index, &first, &work.extent.query);
    if (status == LITRYN_OK)
    {
        status = measured_run(view, visual.end.index, &last, &work.extent.query);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    work.extent.run_records_probed = 2;
    if (first.block != last.block)
    {
        goto done;
    }
    litryn_editor_view_block block;
    status = measured_block(view, first.block, &block, &work.extent.query);
    if (status != LITRYN_OK)
    {
        return status;
    }
    ++work.extent.block_records_probed;
    if (block.kind != LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH || block.empty || block.run_count == 0 ||
        visual.start.index != block.first_run ||
        visual.end.index - block.first_run != block.run_count - 1 ||
        visual.start.display_byte_offset != 0 || !valid_run_projection(&last))
    {
        goto done;
    }
    const size_t width =
        last.fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES
            ? last.fragment.origin.length - last.suppressed_prefix - last.suppressed_suffix
            : 1;
    if (visual.end.display_byte_offset != width)
    {
        goto done;
    }
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_editor_visual_target target = i == 0 ? visual.start : visual.end;
        const litryn_authored_edit_caret requested = {
            .affinity =
                i == 0 ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
        litryn_editor_caret_query_disposition query;
        litryn_editor_caret_reason reason;
        litryn_editor_caret_candidate candidate;
        status = query_run(view, target.index, source, source_id, revision, source_length, false,
                           true, target.display_byte_offset, requested, &query, &reason, &candidate,
                           &work.endpoints[i].query);
        ++work.endpoints[i].run_records_probed;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (query != LITRYN_EDITOR_CARET_QUERY_FOUND)
        {
            goto done;
        }
        selected.endpoints[i] = (litryn_editor_selection_endpoint){.view = view,
                                                                   .result = result,
                                                                   .source_identity = source,
                                                                   .source_length = source_length,
                                                                   .source = candidate.source,
                                                                   .target = target};
    }
    if (selected.endpoints[0].source.position >= selected.endpoints[1].source.position)
    {
        goto done;
    }
    selected.paragraph = block.owner;
    *out_selection = selected;
    disposition = LITRYN_EDITOR_SELECTION_MAPPED;
done:
    *out_disposition = disposition;
    if (out_measurement != NULL)
    {
        *out_measurement = work;
    }
    return LITRYN_OK;
}
