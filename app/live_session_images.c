/* One acquisition path for project images, on a page or in a text. */
#include "held_text.h"
#include "live_session_internal.h"
#include "source_form.h"
#if LITRYN_NATIVE_RASTER
#include "page_geometry.h"
#include "resource_digest.h"
#endif
#include <string.h>

#if LITRYN_NATIVE_RASTER
/* One admission path for detached project creation and checked image edits.
 * The caller either transfers staged after its commit point or destroys it. */
static litryn_result resource_stage(litryn_live_session *s, const unsigned char digest[32],
                                    const void *bytes, size_t length, litryn_raster_image **staged,
                                    litryn_raster_image **resolved)
{
    *staged = NULL;
    *resolved = NULL;
    if (length)
    {
        litryn_result r =
            litryn_raster_image_create(s->allocator, bytes, length,
                                       litryn_publication_resource_limits(), digest, staged, NULL);
        if (r != LITRYN_OK)
        {
            return r;
        }
        *resolved = *staged;
    }
    for (size_t i = 0; i < s->resource_count; ++i)
    {
        const litryn_raster_view present = litryn_raster_image_view(s->resources[i]);
        if (!memcmp(present.digest, digest, sizeof(present.digest)))
        {
            if (length &&
                (present.encoded_bytes != length || memcmp(present.encoded, bytes, length)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_raster_image_destroy(*staged);
            *staged = NULL;
            *resolved = s->resources[i];
            break;
        }
    }
    if (!*resolved)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A new resource's slot is reserved here, before any commitment, so the transfer after it
     * cannot fail. */
    if (*staged && s->resource_count == s->resource_capacity)
    {
        const size_t grown = s->resource_capacity ? s->resource_capacity * 2 : 8;
        if (s->resource_capacity > SIZE_MAX / 2 / sizeof(*s->resources))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        litryn_raster_image **next = NULL;
        litryn_result r = litryn_allocate(s->allocator, grown * sizeof(*next),
                                          _Alignof(litryn_raster_image *), (void **)&next);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (s->resource_count)
        {
            memcpy(next, s->resources, s->resource_count * sizeof(*next));
        }
        /* Kept until the transaction decides (inventory_finish): a refusal restores it, so a
         * failed transaction leaves no trace, not even a larger inventory. */
        s->resources_before = s->resources;
        s->capacity_before = s->resource_capacity;
        s->growing = true;
        s->resources = next;
        s->resource_capacity = grown;
    }
    return LITRYN_OK;
}

/* Settles a staged resource's reservation: kept when it was transferred, else undone. */
static void inventory_finish(litryn_live_session *s, bool transferred)
{
    if (!s->growing)
    {
        return;
    }
    litryn_raster_image **dropped = transferred ? s->resources_before : s->resources;
    const size_t dropped_capacity = transferred ? s->capacity_before : s->resource_capacity;
    if (!transferred)
    {
        s->resources = s->resources_before;
        s->resource_capacity = s->capacity_before;
    }
    if (dropped)
    {
        litryn_deallocate(s->allocator, dropped, dropped_capacity * sizeof(*dropped),
                          _Alignof(litryn_raster_image *));
    }
    s->resources_before = NULL;
    s->capacity_before = 0;
    s->growing = false;
}

static void resource_finish(litryn_live_session *s, litryn_raster_image *staged, bool committed)
{
    const bool transferred = committed && staged;
    if (transferred)
    {
        /* The slot was reserved before the edit so this transfer cannot fail. */
        s->resources[s->resource_count++] = staged;
    }
    else
    {
        litryn_raster_image_destroy(staged);
    }
    inventory_finish(s, transferred);
}

litryn_result litryn_live_image_supply(litryn_live_session *s, const char *path, const void *bytes,
                                       size_t length, bool hold)
{
    /* Decoded first, so a refused file changes neither the bank nor the inventory. */
    unsigned char digest[32];
    litryn_result r = litryn_resource_digest(bytes, length, digest);
    litryn_raster_image *staged = NULL;
    litryn_raster_image *resolved = NULL;
    if (r == LITRYN_OK)
    {
        r = resource_stage(s, digest, bytes, length, &staged, &resolved);
    }
    if (r == LITRYN_OK)
    {
        size_t rows = 0;
        const uint32_t *outline = litryn_publication_outline(resolved, &rows);
        r = litryn_library_bank_supply_image(s->libraries, path, bytes, length, outline, rows);
    }
    else if (hold && r == LITRYN_ERROR_INVALID_ARGUMENT && !staged)
    {
        const unsigned problem = litryn_live_file_problem(s->allocator, path, bytes, length);
        /* Held only when its header reads (its size and resolution are known, so a repair
         * can keep its placed size); bytes that are no image at all still refuse Open. */
        if (problem > LITRYN_PUBLISHING_HINT_PROBLEM_BASE &&
            problem != LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_IMAGE_MEMORY &&
            problem != LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_IMAGE_HEADER)
        {
            r = litryn_library_bank_hold_asset(
                s->libraries, path, bytes, length,
                (litryn_publishing_hint)(problem - LITRYN_PUBLISHING_HINT_PROBLEM_BASE));
        }
    }
    resource_finish(s, staged, r == LITRYN_OK);
    return r;
}

/* The page and box an existing image `#N` shows of its PDF (its `pdf-page:` and `pdf-box:`, which
 * an update keeps), so its new placement is checked at that page's size. */
static void placed_page(const litryn_publishing *graph, const litryn_publishing_image *request,
                        litryn_publishing_resource *file)
{
    litryn_publishing_view view;
    if (request->id[0] != '#' || litryn_publishing_get(graph, &view) != LITRYN_OK)
    {
        return;
    }
    size_t node = 0;
    for (const char *c = request->id + 1; *c >= '0' && *c <= '9' && node < SIZE_MAX / 10; ++c)
    {
        node = node * 10 + (size_t)(*c - '0');
    }
    for (size_t i = 0; i < view.image_count; ++i)
    {
        if (view.images[i].node == node && view.images[i].resource < view.resource_count)
        {
            file->pdf_page = view.resources[view.images[i].resource].pdf_page;
            file->pdf_box = view.resources[view.images[i].resource].pdf_box;
        }
    }
}
#endif

typedef struct image_insert
{
    litryn_live_format_selection selected;
    litryn_live_insert_place where;
    litryn_authored_edit_post_selection *post;
    unsigned *problem;
} image_insert;

static litryn_result image_call(const char *path, litryn_live_insert_place where,
                                litryn_spelling *call)
{
    const bool figure = where == LITRYN_LIVE_INSERT_BLOCK;
    litryn_result r = litryn_spelling_add(
        call,
        figure ? "\\figure{\n  \\group(width: 3in, height: 2in, fit: contain, alt: \"\"){\\image("
               : "\\image(");
    r = r == LITRYN_OK ? litryn_form_string(call, path, strlen(path)) : r;
    return r == LITRYN_OK ? litryn_spelling_add(call, figure ? ")}\n  \\caption{Caption}\n}" : ")")
                          : r;
}

static litryn_result image_apply(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                 litryn_publishing_image_operation operation,
                                 const litryn_publishing_image *request, const void *png,
                                 size_t length, litryn_live_update *out, bool compact_source,
                                 litryn_form_given given, size_t *call_at,
                                 const image_insert *insert)
{
    if (call_at)
    {
        *call_at = SIZE_MAX;
    }
    litryn_result r = association(s, epoch, revision);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!request || !out || !s->policy.editable || (!png != !length) ||
        operation < LITRYN_PUBLISHING_IMAGE_CREATE ||
        (operation > LITRYN_PUBLISHING_IMAGE_UPDATE && !insert))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (length > s->policy.edit_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    s->limited = false;
    r = litryn_live_frontend_prepare(s);
    litryn_publishing_report graph = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_live_publishing(s, &graph);
    }
    if (r == LITRYN_OK && graph.outcome != LITRYN_PUBLISHING_READY)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_image image = *request;
#if LITRYN_NATIVE_RASTER
    litryn_raster_image *staged = NULL;
    litryn_raster_image *resolved = NULL;
    if (r == LITRYN_OK)
    {
        r = resource_stage(s, image.digest, png, length, &staged, &resolved);
        if (r == LITRYN_OK)
        {
            /* A placement that cannot be materialized refuses before anything commits: the
             * file's header gives its natural size, as the graph will read it. */
            const litryn_raster_view resource = litryn_raster_image_view(resolved);
            /* Its acquired path's ending; a PDF places its first page's crop box. */
            image.format = resource.format == LITRYN_RASTER_JPEG   ? LITRYN_PUBLISHING_JPEG
                           : resource.format == LITRYN_RASTER_PDF  ? LITRYN_PUBLISHING_PDF
                           : resource.format == LITRYN_RASTER_SVG  ? LITRYN_PUBLISHING_SVG
                           : resource.format == LITRYN_RASTER_TIFF ? LITRYN_PUBLISHING_TIFF
                                                                   : LITRYN_PUBLISHING_PNG;
            litryn_publishing_resource file = {0};
            if (r == LITRYN_OK && operation == LITRYN_PUBLISHING_IMAGE_UPDATE)
            {
                placed_page(graph.result, request, &file);
            }
            r = litryn_publishing_resource_read(s->allocator, resource.encoded,
                                                resource.encoded_bytes, &file);
            /* A drawing's text is set in the document's declared faces: one they do not set
             * would be refused at the image (3115), so it is refused here, nothing committed. */
            litryn_publishing_view placing;
            r = r == LITRYN_OK && resource.format == LITRYN_RASTER_SVG
                    ? litryn_publishing_get(graph.result, &placing)
                    : r;
            r = r == LITRYN_OK && resource.format == LITRYN_RASTER_SVG &&
                        !litryn_publishing_svg_text_set(placing.fonts, placing.font_count,
                                                        resource.drawing)
                    ? LITRYN_ERROR_INVALID_ARGUMENT
                    : r;
            litryn_publishing_image_box box;
            r = r == LITRYN_OK ? litryn_publishing_image_materialize(&image, &file, &box) : r;
        }
    }
#else
    if (r == LITRYN_OK)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
#endif
    /* A new picture on a paginate's page goes into its text, free beside a line, as a shape
     * drawn there does. */
    const size_t page = r == LITRYN_OK && operation == LITRYN_PUBLISHING_IMAGE_CREATE
                            ? litryn_live_free_page(graph.result, image.page_id)
                            : SIZE_MAX;
    litryn_live_free_place place = {0};
    size_t start = SIZE_MAX;
    if (page != SIZE_MAX)
    {
        r = litryn_live_free_anchor(s, revision, graph.result, page, image.lengths, &place);
        image.lengths[0] = place.x;
        image.lengths[1] = place.y;
    }
    char bytes[8192];
    litryn_publishing_image_plan plan;
    litryn_spelling call;
    litryn_spelling_init(&call, s->allocator);
    if (r == LITRYN_OK && insert)
    {
        const char *path = litryn_publishing_image_path(graph.result, &image, plan.acquired);
        r = image_call(path, insert->where, &call);
    }
    else if (r == LITRYN_OK)
    {
        r = page != SIZE_MAX
                ? litryn_publishing_free_image(graph.result, s->source, (litryn_source_id){11103},
                                               revision, &image, &place.spot, bytes, sizeof(bytes),
                                               &plan, given, &start)
                : litryn_publishing_image_edit(graph.result, s->source, (litryn_source_id){11103},
                                               revision, operation, &image, bytes, sizeof(bytes),
                                               &plan, compact_source, given);
    }
    litryn_publishing_report_destroy(&graph);
#if LITRYN_NATIVE_RASTER
    /* Only a newly named file needs supplying. A user may already have put a different
     * file at that exact path. Never bind its bytes to this edit or overwrite them. */
    if (r == LITRYN_OK && plan.acquired[0])
    {
        const litryn_raster_view file = litryn_raster_image_view(resolved);
        litryn_library_asset present;
        if (litryn_library_bank_asset(s->libraries, plan.acquired, &present))
        {
            if (present.refusal || present.length != file.encoded_bytes ||
                memcmp(present.bytes, file.encoded, file.encoded_bytes))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        else
        {
            size_t rows = 0;
            const uint32_t *outline = litryn_publication_outline(resolved, &rows);
            r = litryn_library_bank_stage_image(s->libraries, plan.acquired, file.encoded,
                                                file.encoded_bytes, outline, rows,
                                                &s->planned_image);
        }
    }
#endif
    litryn_live_update update;
    if (r == LITRYN_OK)
    {
        r = insert
                ? litryn_live_insert(s, insert->selected, insert->where, call.bytes, call.length,
                                     NULL, compact_source, &update, insert->post, insert->problem)
                : litryn_live_apply_structural(s, epoch, revision, plan.edits, plan.count, &update);
    }
    litryn_spelling_destroy(&call);
#if LITRYN_NATIVE_RASTER
    litryn_library_bank_finish_image(s->libraries, s->planned_image, r == LITRYN_OK);
    s->planned_image = NULL;
    resource_finish(s, staged, r == LITRYN_OK);
#endif
    if (r == LITRYN_OK)
    {
        *out = update;
    }
    if (call_at && r == LITRYN_OK)
    {
        *call_at = start;
    }
    return s->limited && r != LITRYN_OK ? LITRYN_ERROR_LIMIT : r;
}

litryn_result litryn_live_image_apply(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                      litryn_publishing_image_operation operation,
                                      const litryn_publishing_image *request, const void *png,
                                      size_t length, litryn_live_update *out, bool compact_source,
                                      litryn_form_given given, size_t *call_at)
{
    return image_apply(s, epoch, revision, operation, request, png, length, out, compact_source,
                       given, call_at, NULL);
}

litryn_result litryn_live_insert_image(litryn_live_session *s,
                                       litryn_live_format_selection selected,
                                       litryn_live_insert_place where,
                                       const unsigned char digest[32], const void *file,
                                       size_t length, bool compact, litryn_live_update *out,
                                       litryn_authored_edit_post_selection *post, unsigned *problem)
{
    if (!s || !digest || !file || !length || !post || !problem ||
        (where != LITRYN_LIVE_INSERT_LINE && where != LITRYN_LIVE_INSERT_BLOCK))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *problem = 0;
    s->refusal = LITRYN_LIVE_EDIT_REFUSAL_NONE;
    const image_insert at = {selected, where, post, problem};
    litryn_publishing_image request = {.id = "", .page_id = ""};
    memcpy(request.digest, digest, sizeof(request.digest));
    for (size_t i = 0; i < 4; ++i)
    {
        request.lengths[i] =
            (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
    }
    return image_apply(s, selected.target.epoch, selected.target.revision,
                       LITRYN_PUBLISHING_IMAGE_INSERT, &request, file, length, out, compact,
                       LITRYN_FORM_EXACT, NULL, &at);
}
