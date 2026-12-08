#include "editor_view_store.h"

#include "litryn/vector.h"

#include <stdalign.h>

static bool add_size(size_t left, size_t right, size_t *out)
{
    if (left > SIZE_MAX - right)
    {
        return false;
    }
    *out = left + right;
    return true;
}

static litryn_result origin_with_role(const litryn_authored_result *result,
                                      litryn_authored_handle owner,
                                      litryn_authored_origin_role role,
                                      litryn_authored_origin *out_origin)
{
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, owner, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        status = litryn_authored_result_origin(result, owner, i, &origin);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (origin.role == role)
        {
            *out_origin = origin;
            return LITRYN_OK;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result append_record(litryn_editor_view *view, litryn_vector *vector,
                                   const void *record, bool requested_bytes)
{
    const size_t old_capacity = vector->capacity;
    litryn_result status = litryn_vector_append(vector, record, 1);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (vector->capacity != old_capacity)
    {
        /* Preserve canonical construction counters; local scratch accounts
         * every replacement allocation as requested bytes, including growth. */
        const size_t capacity_added =
            requested_bytes ? vector->capacity : vector->capacity - old_capacity;
        if (vector->element_size != 0 && capacity_added > SIZE_MAX / vector->element_size)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        const size_t added = capacity_added * vector->element_size;
        if (!add_size(view->measurement.allocated_bytes, added, &view->measurement.allocated_bytes))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        ++view->measurement.allocation_calls;
    }
    return LITRYN_OK;
}

bool litryn_editor_view_owner_is_nonrendering(const litryn_authored_result *result,
                                              litryn_authored_handle owner,
                                              const litryn_authored_node_info *info,
                                              litryn_result *out_status)
{
    switch (info->kind)
    {
        case LITRYN_AUTHORED_BINDING:
            return true;
        case LITRYN_AUTHORED_CONSTRUCT_INVOCATION:
        {
            litryn_authored_construct_info construct;
            *out_status = litryn_authored_result_construct(result, owner, &construct);
            if (*out_status == LITRYN_OK && construct.core_form == LITRYN_AUTHORED_CORE_DOCUMENT)
            {
                litryn_authored_configuration_info configuration;
                *out_status = litryn_authored_result_configuration(
                    result, litryn_authored_result_root(result), &configuration);
                if (*out_status != LITRYN_OK || !configuration.structurally_valid)
                {
                    return false;
                }
                litryn_authored_reference reference;
                *out_status = litryn_authored_result_reference(
                    result, litryn_authored_result_root(result), 1, &reference);
                return *out_status == LITRYN_OK &&
                       reference.kind == LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION &&
                       litryn_authored_handle_equal(reference.target, owner);
            }
            return false;
        }
        default:
            return false;
    }
}

static litryn_editor_view_unsupported_reason
unsupported_reason(litryn_authored_profile_disposition disposition)
{
    switch (disposition)
    {
        case LITRYN_AUTHORED_PROFILE_NOT_APPLICABLE:
            return LITRYN_EDITOR_VIEW_UNSUPPORTED_PROFILE_NOT_APPLICABLE;
        case LITRYN_AUTHORED_PROFILE_UNSUPPORTED:
            return LITRYN_EDITOR_VIEW_UNSUPPORTED_PROFILE_FEATURE;
        case LITRYN_AUTHORED_PROFILE_REJECTED:
            return LITRYN_EDITOR_VIEW_UNSUPPORTED_PROFILE_REJECTED;
        case LITRYN_AUTHORED_PROFILE_VALID:
            return LITRYN_EDITOR_VIEW_UNSUPPORTED_AUTHORED_KIND;
    }
    return LITRYN_EDITOR_VIEW_UNSUPPORTED_AUTHORED_KIND;
}

static litryn_result append_unsupported(litryn_editor_view *view, litryn_authored_handle owner,
                                        litryn_authored_profile_disposition disposition,
                                        litryn_authored_profile_reason profile_reason)
{
    litryn_editor_view_block block = {0};
    block.kind = LITRYN_EDITOR_VIEW_BLOCK_UNSUPPORTED;
    block.owner = owner;
    block.paragraph = litryn_authored_handle_null();
    block.first_run = view->runs.length;
    block.unsupported_reason = unsupported_reason(disposition);
    block.profile_reason = profile_reason;
    block.has_whole_origin = origin_with_role(view->result, owner, LITRYN_AUTHORED_ORIGIN_WHOLE,
                                              &block.whole_origin) == LITRYN_OK;
    litryn_result status = append_record(view, &view->blocks, &block, false);
    if (status == LITRYN_OK)
    {
        ++view->measurement.unsupported_blocks;
        ++view->measurement.blocks_emitted;
    }
    return status;
}

static litryn_result accumulate_profile_measurement(litryn_editor_view *view,
                                                    litryn_authored_profile_measurement profile)
{
    const size_t values[] = {
        profile.authored_records_inspected,
        profile.syntax_records_inspected,
        profile.source_bytes_inspected,
        profile.contexts_created,
        profile.events_created,
        profile.fragments_projected,
        profile.allocation_calls,
        profile.allocated_bytes,
    };
    size_t *destinations[] = {
        &view->measurement.authored_records_inspected,
        &view->measurement.syntax_records_inspected,
        &view->measurement.source_bytes_inspected,
        &view->measurement.profile_contexts_consumed,
        &view->measurement.profile_events_consumed,
        &view->measurement.profile_fragments_consumed,
        &view->measurement.transient_profile_allocation_calls,
        &view->measurement.transient_profile_allocated_bytes,
    };
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i)
    {
        if (!add_size(*destinations[i], values[i], destinations[i]))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
    }
    return LITRYN_OK;
}

static litryn_result append_supported_block(litryn_editor_view *view,
                                            const litryn_authored_profile_projection *projection,
                                            bool requested_bytes, size_t index)
{
    litryn_authored_profile_block profile_block;
    litryn_authored_profile_context root_context;
    litryn_result status =
        litryn_authored_profile_projection_block(projection, index, &profile_block);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_authored_profile_projection_context(projection, profile_block.root_context,
                                                        &root_context);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_editor_view_block block = {0};
    switch (profile_block.kind)
    {
        case LITRYN_AUTHORED_PROFILE_ROOT_PARAGRAPH:
            block.kind = LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH;
            break;
        case LITRYN_AUTHORED_PROFILE_ROOT_BLANKLINE:
            block.kind = LITRYN_EDITOR_VIEW_BLOCK_BLANKLINE;
            break;
        case LITRYN_AUTHORED_PROFILE_ROOT_CONTENT:
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Explicit planner query only. */
        case LITRYN_AUTHORED_PROFILE_ROOT_STYLE:
            block.kind = LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH;
            break;
    }
    block.owner = profile_block.owner;
    block.paragraph = profile_block.paragraph;
    block.has_whole_origin = root_context.has_whole_origin;
    block.whole_origin = root_context.whole_origin;
    block.first_run = view->runs.length;
    block.has_empty_insertion = profile_block.has_empty_insertion;
    block.empty_insertion = profile_block.empty_insertion;

    const size_t block_index = view->blocks.length;
    for (size_t i = 0; i < profile_block.event_count; ++i)
    {
        const size_t event_index = profile_block.first_event + i;
        litryn_authored_profile_event event;
        status = litryn_authored_profile_projection_event(projection, event_index, &event);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (event.kind != LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
        {
            continue;
        }
        litryn_authored_profile_context context;
        litryn_editor_view_run run = {0};
        status = litryn_authored_profile_projection_context(projection, event.context, &context);
        if (status == LITRYN_OK)
        {
            status =
                litryn_authored_profile_projection_fragment(projection, event_index, &run.fragment);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (run.fragment.kind == LITRYN_AUTHORED_TEXT_INVALID)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (event.suppressed_prefix > run.fragment.origin.length ||
            event.suppressed_suffix > run.fragment.origin.length - event.suppressed_prefix)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (event.suppressed_prefix + event.suppressed_suffix == run.fragment.origin.length)
        {
            continue;
        }
        run.line_prefix = event.line_prefix;
        run.line_prefix_fragments = event.line_prefix_fragments;
        run.suppressed_prefix = event.suppressed_prefix;
        run.suppressed_suffix = event.suppressed_suffix;
        run.ordinary_extension = event.suppressed_suffix == 0 ? event.ordinary_extension : 0;
        run.ordinary_fragments = event.suppressed_suffix == 0 ? event.ordinary_fragments : 0;
        run.block = block_index;
        run.text = event.owner;
        run.fragment_index = event.fragment;
        run.strong = context.effective_strong;
        run.emphasis = context.effective_emphasis;
        run.strike = context.effective_strike;
        status = append_record(view, &view->runs, &run, requested_bytes);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    block.run_count = view->runs.length - block.first_run;
    block.empty = block.run_count == 0;
    status = append_record(view, &view->blocks, &block, requested_bytes);
    if (status == LITRYN_OK)
    {
        ++view->measurement.supported_blocks;
        ++view->measurement.blocks_emitted;
        view->measurement.runs_emitted += block.run_count;
    }
    return status;
}

static litryn_result append_supported(litryn_editor_view *view,
                                      const litryn_authored_profile_projection *projection,
                                      bool requested_bytes)
{
    for (size_t i = 0; i < litryn_authored_profile_projection_block_count(projection); ++i)
    {
        litryn_result status = append_supported_block(view, projection, requested_bytes, i);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    return LITRYN_OK;
}

static size_t live_bytes(const litryn_editor_view *view)
{
    size_t bytes = sizeof(*view);
    const litryn_vector *vectors[] = {&view->blocks, &view->runs, &view->recovery};
    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); ++i)
    {
        if (vectors[i]->element_size != 0 &&
            vectors[i]->capacity > SIZE_MAX / vectors[i]->element_size)
        {
            return SIZE_MAX;
        }
        const size_t allocation = vectors[i]->capacity * vectors[i]->element_size;
        if (!add_size(bytes, allocation, &bytes))
        {
            return SIZE_MAX;
        }
    }
    return bytes;
}

litryn_result litryn_editor_view_create(litryn_allocator allocator,
                                        const litryn_editor_view_request *request,
                                        litryn_editor_view **out_view)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_view == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_authored_profile_validate_association(
        request->source, request->syntax, request->result, request->source_id,
        request->expected_revision, request->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_handle body;
    litryn_authored_origin body_origin;
    status = litryn_authored_profile_root_content(request->result, &body, &body_origin);
    if (status != LITRYN_OK)
    {
        return status == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : status;
    }
    litryn_authored_node_info body_info;
    status = litryn_authored_result_node(request->result, body, &body_info);
    if (status != LITRYN_OK || body_info.kind != LITRYN_AUTHORED_CONTENT ||
        body_origin.source_entry != 0)
    {
        return status == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : status;
    }

    litryn_editor_view *view = NULL;
    status = litryn_allocate(allocator, sizeof(*view), alignof(litryn_editor_view), (void **)&view);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *view = (litryn_editor_view){0};
    view->allocator = allocator;
    view->result = request->result;
    view->source_identity = request->source;
    view->source_id = request->source_id;
    view->revision = request->expected_revision;
    view->source_length = request->expected_length;
    view->measurement.allocation_calls = 1;
    view->measurement.allocated_bytes = sizeof(*view);
    status = litryn_vector_init(&view->blocks, allocator, sizeof(litryn_editor_view_block),
                                alignof(litryn_editor_view_block));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&view->runs, allocator, sizeof(litryn_editor_view_run),
                                    alignof(litryn_editor_view_run));
    }
    if (status != LITRYN_OK)
    {
        litryn_editor_view_destroy(view);
        return status;
    }

    status = litryn_vector_init(&view->recovery, allocator, sizeof(litryn_editor_recovery_item),
                                alignof(litryn_editor_recovery_item));
    if (status != LITRYN_OK)
    {
        litryn_editor_view_destroy(view);
        return status;
    }

    ++view->measurement.authored_records_inspected;
    for (size_t i = 0; status == LITRYN_OK && i < body_info.child_count; ++i)
    {
        litryn_authored_handle owner;
        litryn_authored_node_info info;
        status = litryn_authored_result_child(request->result, body, i, &owner);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(request->result, owner, &info);
        }
        ++view->measurement.active_children_inspected;
        view->measurement.authored_records_inspected += 2;
        if (status != LITRYN_OK)
        {
            break;
        }
        litryn_result declaration_status = LITRYN_OK;
        const bool declaration = litryn_editor_view_owner_is_nonrendering(
            request->result, owner, &info, &declaration_status);
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            ++view->measurement.authored_records_inspected;
        }
        if (declaration)
        {
            continue;
        }
        if (declaration_status != LITRYN_OK)
        {
            status = declaration_status;
            break;
        }
        litryn_authored_profile_projection *projection = NULL;
        const litryn_authored_profile_request profile_request = {
            .source = request->source,
            .syntax = request->syntax,
            .result = request->result,
            .source_id = request->source_id,
            .expected_revision = request->expected_revision,
            .expected_length = request->expected_length,
            .root = owner,
        };
        ++view->measurement.profile_projections_attempted;
        status = litryn_authored_profile_project(allocator, &profile_request, &projection);
        if (status == LITRYN_OK)
        {
            status = accumulate_profile_measurement(
                view, litryn_authored_profile_projection_measurement(projection));
        }
        if (status == LITRYN_OK)
        {
            const litryn_authored_profile_disposition disposition =
                litryn_authored_profile_projection_disposition(projection);
            if (disposition == LITRYN_AUTHORED_PROFILE_VALID &&
                litryn_authored_profile_projection_block_count(projection) != 0)
            {
                status = append_supported(view, projection, false);
            }
            else if (disposition != LITRYN_AUTHORED_PROFILE_VALID)
            {
                status = append_unsupported(view, owner, disposition,
                                            litryn_authored_profile_projection_reason(projection));
                if (status == LITRYN_OK)
                {
                    status =
                        litryn_editor_view_recover(view, request->source, request->syntax, owner);
                }
            }
            /* Valid empty presentation flow contributes no visible block. */
        }
        litryn_authored_profile_projection_destroy(projection);
    }
    if (status != LITRYN_OK)
    {
        litryn_editor_view_destroy(view);
        return status;
    }
    view->measurement.live_bytes = live_bytes(view);
    if (view->measurement.live_bytes == SIZE_MAX)
    {
        litryn_editor_view_destroy(view);
        return LITRYN_ERROR_OVERFLOW;
    }
    *out_view = view;
    return LITRYN_OK;
}

void litryn_editor_view_destroy(litryn_editor_view *view)
{
    if (view == NULL)
    {
        return;
    }
    const litryn_allocator allocator = view->allocator;
    litryn_editor_view_store_destroy(view->store);
    litryn_vector_destroy(&view->recovery);
    litryn_vector_destroy(&view->runs);
    litryn_vector_destroy(&view->blocks);
    litryn_deallocate(allocator, view, sizeof(*view), alignof(litryn_editor_view));
}

litryn_result litryn_editor_view_create_owner_region(litryn_allocator allocator,
                                                     const litryn_editor_view_request *request,
                                                     const litryn_authored_handle *owners,
                                                     size_t count, litryn_editor_view **out_view)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || owners == NULL || count == 0 ||
        count > 2 || out_view == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_editor_view *scratch = NULL;
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; status == LITRYN_OK && i < count; ++i)
    {
        litryn_authored_profile_projection *projection = NULL;
        const litryn_authored_profile_request profile = {
            .source = request->source,
            .syntax = request->syntax,
            .result = request->result,
            .source_id = request->source_id,
            .expected_revision = request->expected_revision,
            .expected_length = request->expected_length,
            .root = owners[i]};
        status = litryn_authored_profile_project(allocator, &profile, &projection);
        if (status == LITRYN_OK && scratch == NULL)
        {
            status = litryn_allocate(allocator, sizeof(*scratch), alignof(litryn_editor_view),
                                     (void **)&scratch);
            if (status == LITRYN_OK)
            {
                *scratch = (litryn_editor_view){.allocator = allocator,
                                                .result = request->result,
                                                .source_id = request->source_id,
                                                .revision = request->expected_revision,
                                                .source_length = request->expected_length};
                scratch->measurement.allocation_calls = 1;
                scratch->measurement.allocated_bytes = sizeof(*scratch);
                status = litryn_vector_init(&scratch->blocks, allocator,
                                            sizeof(litryn_editor_view_block),
                                            alignof(litryn_editor_view_block));
                if (status == LITRYN_OK)
                {
                    status = litryn_vector_init(&scratch->runs, allocator,
                                                sizeof(litryn_editor_view_run),
                                                alignof(litryn_editor_view_run));
                }
            }
        }
        bool supported = false;
        if (status == LITRYN_OK)
        {
            ++scratch->measurement.profile_projections_attempted;
            status = accumulate_profile_measurement(
                scratch, litryn_authored_profile_projection_measurement(projection));
            supported = litryn_authored_profile_projection_disposition(projection) ==
                            LITRYN_AUTHORED_PROFILE_VALID &&
                        litryn_authored_profile_projection_block_count(projection) != 0;
            if (status == LITRYN_OK && supported)
            {
                status = append_supported(scratch, projection, true);
            }
        }
        litryn_authored_profile_projection_destroy(projection);
        if (!supported)
        {
            break; /* Partial scratch count makes caller choose full fallback. */
        }
    }
    if (status != LITRYN_OK)
    {
        litryn_editor_view_destroy(scratch);
        return status;
    }
    *out_view = scratch;
    return LITRYN_OK;
}

litryn_u32 litryn_editor_view_version(const litryn_editor_view *view)
{
    return view == NULL ? 0 : LITRYN_EDITOR_VIEW_VERSION;
}

size_t litryn_editor_view_block_count(const litryn_editor_view *view)
{
    return view == NULL ? 0
                        : (view->store == NULL ? view->blocks.length
                                               : litryn_editor_view_store_block_count(view->store));
}

size_t litryn_editor_view_run_count(const litryn_editor_view *view)
{
    return view == NULL ? 0
                        : (view->store == NULL ? view->runs.length
                                               : litryn_editor_view_store_run_count(view->store));
}

litryn_result litryn_editor_view_block_at(const litryn_editor_view *view, size_t index,
                                          litryn_editor_view_block *out_block)
{
    if (view == NULL || out_block == NULL || index >= litryn_editor_view_block_count(view))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (view->store != NULL)
    {
        return litryn_editor_view_store_block(view->store, index, out_block);
    }
    *out_block = ((const litryn_editor_view_block *)view->blocks.data)[index];
    return LITRYN_OK;
}

litryn_result litryn_editor_view_run_at(const litryn_editor_view *view, size_t index,
                                        litryn_editor_view_run *out_run)
{
    if (view == NULL || out_run == NULL || index >= litryn_editor_view_run_count(view))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (view->store != NULL)
    {
        return litryn_editor_view_store_run(view->store, index, out_run);
    }
    *out_run = ((const litryn_editor_view_run *)view->runs.data)[index];
    return LITRYN_OK;
}

litryn_editor_view_measurement litryn_editor_view_measure(const litryn_editor_view *view)
{
    return view == NULL ? (litryn_editor_view_measurement){0} : view->measurement;
}

litryn_result litryn_editor_view_validate_source(const litryn_editor_view *view,
                                                 const litryn_source *source,
                                                 litryn_source_id source_id, litryn_u64 revision,
                                                 size_t source_length)
{
    if (view == NULL || source == NULL || !litryn_source_id_is_valid(source_id) ||
        source_id.value != view->source_id.value)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != view->revision || litryn_source_revision(source) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (source_length != view->source_length || litryn_source_length(source) != source_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_authored_result_validate_source(view->result, 0, source_id, source);
}

litryn_result litryn_editor_view_validate_result(const litryn_editor_view *view,
                                                 const litryn_authored_result *result)
{
    return view != NULL && result != NULL && view->result == result ? LITRYN_OK
                                                                    : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result scalar_length(litryn_u32 value, size_t *out_length)
{
    if ((value >= UINT32_C(0xd800) && value <= UINT32_C(0xdfff)) || value > UINT32_C(0x10ffff))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (value <= UINT32_C(0x7f))
    {
        *out_length = 1;
    }
    else if (value <= UINT32_C(0x7ff))
    {
        *out_length = 2;
    }
    else if (value <= UINT32_C(0xffff))
    {
        *out_length = 3;
    }
    else if (value <= UINT32_C(0x10ffff))
    {
        *out_length = 4;
    }
    return LITRYN_OK;
}

static void encode_scalar(litryn_u32 value, unsigned char *output, size_t length)
{
    if (length == 1)
    {
        output[0] = (unsigned char)value;
    }
    else if (length == 2)
    {
        output[0] = (unsigned char)(UINT32_C(0xc0) | (value >> 6));
        output[1] = (unsigned char)(UINT32_C(0x80) | (value & UINT32_C(0x3f)));
    }
    else if (length == 3)
    {
        output[0] = (unsigned char)(UINT32_C(0xe0) | (value >> 12));
        output[1] = (unsigned char)(UINT32_C(0x80) | ((value >> 6) & UINT32_C(0x3f)));
        output[2] = (unsigned char)(UINT32_C(0x80) | (value & UINT32_C(0x3f)));
    }
    else
    {
        output[0] = (unsigned char)(UINT32_C(0xf0) | (value >> 18));
        output[1] = (unsigned char)(UINT32_C(0x80) | ((value >> 12) & UINT32_C(0x3f)));
        output[2] = (unsigned char)(UINT32_C(0x80) | ((value >> 6) & UINT32_C(0x3f)));
        output[3] = (unsigned char)(UINT32_C(0x80) | (value & UINT32_C(0x3f)));
    }
}

litryn_result litryn_editor_view_copy_run_text(const litryn_editor_view *view, size_t run_index,
                                               const litryn_source *source,
                                               litryn_source_id source_id, litryn_u64 revision,
                                               size_t source_length, unsigned char *output,
                                               size_t capacity, size_t *out_length,
                                               litryn_editor_view_text_measurement *out_measurement)
{
    if (view == NULL || source == NULL || out_length == NULL || (capacity != 0 && output == NULL) ||
        run_index >= litryn_editor_view_run_count(view))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status =
        litryn_editor_view_validate_source(view, source, source_id, revision, source_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_editor_view_run record;
    status = litryn_editor_view_run_at(view, run_index, &record);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_editor_view_run *run = &record;
    if (run->suppressed_prefix > run->fragment.origin.length ||
        run->suppressed_suffix > run->fragment.origin.length - run->suppressed_prefix ||
        ((run->suppressed_prefix != 0 || run->suppressed_suffix != 0) &&
         run->fragment.kind != LITRYN_AUTHORED_TEXT_LITERAL_BYTES))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t length = 0;
    litryn_editor_view_text_measurement measurement = {0};
    switch (run->fragment.kind)
    {
        case LITRYN_AUTHORED_TEXT_LITERAL_BYTES:
            length = run->fragment.origin.length - run->suppressed_prefix - run->suppressed_suffix;
            break;
        case LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION:
        case LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE: /* ' ' or a `\\space(kind)` scalar. */
            status = scalar_length(run->fragment.value, &length);
            break;
        case LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE:
        case LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE:
        case LITRYN_AUTHORED_TEXT_HARD_BREAK:
            length = 1;
            break;
        case LITRYN_AUTHORED_TEXT_INVALID:
        case LITRYN_AUTHORED_TEXT_VERBATIM:
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_length = length;
    measurement.output_bytes = length;
    if (out_measurement != NULL)
    {
        *out_measurement = measurement;
    }
    if (capacity == 0 && output == NULL)
    {
        return LITRYN_OK;
    }
    if (capacity < length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (run->fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
    {
        measurement.source_bytes_read = length;
        if (out_measurement != NULL)
        {
            *out_measurement = measurement;
        }
    }
    if (length == 0)
    {
        return LITRYN_OK;
    }
    switch (run->fragment.kind)
    {
        case LITRYN_AUTHORED_TEXT_LITERAL_BYTES:
            if (run->fragment.origin.source_entry != 0)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            return litryn_source_copy(source, revision,
                                      run->fragment.origin.start + run->suppressed_prefix, length,
                                      output);
        case LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION:
        case LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE:
            encode_scalar(run->fragment.value, output, length);
            return LITRYN_OK;
        case LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE:
        case LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE:
            output[0] = (unsigned char)' ';
            return LITRYN_OK;
        case LITRYN_AUTHORED_TEXT_HARD_BREAK:
            output[0] = (unsigned char)'\n';
            return LITRYN_OK;
        case LITRYN_AUTHORED_TEXT_INVALID:
        case LITRYN_AUTHORED_TEXT_VERBATIM:
            break;
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result prepare(litryn_allocator allocator, const litryn_editor_view *full_view,
                             const litryn_editor_view_request *current, size_t fail_retain,
                             litryn_editor_view **out_view,
                             litryn_editor_view_preparation_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || full_view == NULL || current == NULL ||
        out_view == NULL || out_measurement == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_editor_view_validate_result(full_view, current->result);
    if (status == LITRYN_OK)
    {
        status = litryn_editor_view_validate_source(full_view, current->source, current->source_id,
                                                    current->expected_revision,
                                                    current->expected_length);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_authored_profile_validate_association(
            current->source, current->syntax, current->result, current->source_id,
            current->expected_revision, current->expected_length);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_editor_view_store *store = NULL;
    litryn_editor_view_preparation_measurement measure;
    status = litryn_editor_view_store_prepare(allocator, full_view, fail_retain, &store, &measure);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (measure.disposition == LITRYN_EDITOR_VIEW_NOT_PREPARED)
    {
        *out_measurement = measure;
        return LITRYN_OK;
    }
    if (measure.live_bytes > SIZE_MAX - sizeof(litryn_editor_view) ||
        measure.allocated_bytes > SIZE_MAX - sizeof(litryn_editor_view) ||
        measure.allocation_calls == SIZE_MAX)
    {
        litryn_editor_view_store_destroy(store);
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_editor_view *view = NULL;
    status = litryn_allocate(allocator, sizeof(*view), alignof(litryn_editor_view), (void **)&view);
    if (status != LITRYN_OK)
    {
        litryn_editor_view_store_destroy(store);
        return status;
    }
    ++measure.allocation_calls;
    measure.allocated_bytes += sizeof(*view);
    measure.live_bytes += sizeof(*view);
    *view = (litryn_editor_view){.allocator = allocator,
                                 .result = current->result,
                                 .source_identity = full_view->source_identity,
                                 .source_id = current->source_id,
                                 .revision = current->expected_revision,
                                 .source_length = current->expected_length,
                                 .store = store};
    view->measurement =
        (litryn_editor_view_measurement){.active_children_inspected = measure.owners_enumerated,
                                         .blocks_emitted = measure.blocks_consumed,
                                         .runs_emitted = measure.runs_consumed,
                                         .allocation_calls = measure.allocation_calls,
                                         .allocated_bytes = measure.allocated_bytes,
                                         .live_bytes = measure.live_bytes};
    /* Store construction measurements are immutable and exclude the outer
     * dispatch header; expose the complete preparation measurement below. */
    *out_measurement = measure;
    *out_view = view;
    return LITRYN_OK;
}

litryn_result litryn_editor_view_prepare_persistent(
    litryn_allocator allocator, const litryn_editor_view *full_view,
    const litryn_editor_view_request *current, litryn_editor_view **out_view,
    litryn_editor_view_preparation_measurement *out_measurement)
{
    return prepare(allocator, full_view, current, 0, out_view, out_measurement);
}

litryn_result litryn_editor_view_test_prepare_retain(litryn_allocator allocator,
                                                     const litryn_editor_view *full_view,
                                                     const litryn_editor_view_request *current,
                                                     size_t ordinal, litryn_editor_view **out_view)
{
    litryn_editor_view_preparation_measurement measure;
    return prepare(allocator, full_view, current, ordinal, out_view, &measure);
}
