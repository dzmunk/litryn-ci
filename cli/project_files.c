#include "project_files.h"
#include "preview_policy.h"
#include "publication_compile.h"
#include <string.h>

litryn_project_root litryn_project_root_of(const char *document)
{
    const char *slash = litryn_platform_last_separator(document);
    return slash ? (litryn_project_root){document, (size_t)(slash - document)}
                 : (litryn_project_root){".", 1};
}

/* Whether every part of `path` before its last is a folder and the last a thing of `kind`, none a
 * link, from the segment at `from` on: *status is the last one looked at. */
static bool plain_way(char *path, size_t from, litryn_platform_kind kind,
                      litryn_platform_status *status)
{
    char *segment = path + from;
    for (;;)
    {
        char *end = strchr(segment, '/');
        if (end)
        {
            *end = 0;
        }
        const bool plain = litryn_platform_link_status(path, status) &&
                           status->kind == (end ? LITRYN_PLATFORM_DIRECTORY : kind);
        if (end)
        {
            *end = '/';
        }
        if (!plain || !end)
        {
            return plain;
        }
        segment = end + 1;
    }
}

litryn_result litryn_project_file_read(litryn_allocator allocator, litryn_project_root root,
                                       const char *path, litryn_project_file *out)
{
    out->bytes = (litryn_vector){0};
    out->status = (litryn_platform_status){0};
    out->present = false;
    litryn_spelling_init(&out->path, allocator);
    litryn_result r = litryn_spelling_append(&out->path, root.path, root.length);
    r = r == LITRYN_OK ? litryn_spelling_add(&out->path, "/") : r;
    const size_t from = out->path.length;
    r = r == LITRYN_OK ? litryn_spelling_add(&out->path, path) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    r = plain_way(out->path.bytes, from, LITRYN_PLATFORM_REGULAR, &out->status)
            ? litryn_platform_read_file(allocator, out->path.bytes, SIZE_MAX, &out->bytes,
                                        &out->status)
            : LITRYN_ERROR_INVALID_ARGUMENT;
    out->present = r == LITRYN_OK || litryn_platform_status_of(out->path.bytes, &out->status);
    /* LIMIT: no regular file by the time it was opened. */
    return r == LITRYN_ERROR_LIMIT ? LITRYN_ERROR_INVALID_ARGUMENT : r;
}

void litryn_project_file_release(litryn_project_file *file)
{
    litryn_vector_destroy(&file->bytes);
    litryn_spelling_destroy(&file->path);
}

/* Whether a path can go through the folder `path` ends with, from the segment at `from` on: each
 * part spelled as one may be. */
static litryn_result can_lead(litryn_spelling *path, size_t from, bool *out)
{
    const size_t length = path->length;
    const litryn_result r = litryn_spelling_add(path, "a.litryn");
    *out = r == LITRYN_OK && litryn_library_path_valid((const unsigned char *)path->bytes + from,
                                                       path->length - from);
    litryn_spelling_cut(path, length);
    return r;
}

/* Adds the name at the end of `path`, from `base` on, unless it is hidden, a link, or a folder no
 * path can spell. */
static litryn_result list_name(litryn_spelling *path, size_t from, size_t base, litryn_vector *out)
{
    litryn_platform_status status;
    bool leads = true;
    if (path->bytes[base] == '.' || !litryn_platform_link_status(path->bytes, &status) ||
        status.kind == LITRYN_PLATFORM_LINK)
    {
        return LITRYN_OK;
    }
    litryn_result r = LITRYN_OK;
    if (status.kind == LITRYN_PLATFORM_DIRECTORY)
    {
        r = litryn_spelling_add(path, "/");
        r = r == LITRYN_OK ? can_lead(path, from, &leads) : r;
    }
    return r == LITRYN_OK && leads
               ? litryn_vector_append(out, path->bytes + base, path->length - base + 1)
               : r;
}

litryn_result litryn_project_folder_list(litryn_allocator allocator, litryn_project_root root,
                                         const char *folder, litryn_vector *out)
{
    litryn_spelling path;
    litryn_vector names = {0};
    litryn_platform_status status;
    bool leads = false;
    litryn_spelling_init(&path, allocator);
    litryn_result r = litryn_spelling_append(&path, root.path, root.length);
    r = r == LITRYN_OK ? litryn_spelling_add(&path, "/") : r;
    const size_t from = path.length;
    r = r == LITRYN_OK ? litryn_spelling_add(&path, folder) : r;
    const size_t base = path.length;
    r = r == LITRYN_OK ? can_lead(&path, from, &leads) : r;
    if (r == LITRYN_OK && leads && base > from)
    {
        litryn_spelling_cut(&path, base - 1);
        leads = plain_way(path.bytes, from, LITRYN_PLATFORM_DIRECTORY, &status);
        r = litryn_spelling_add(&path, "/");
    }
    if (r == LITRYN_OK && leads)
    {
        r = litryn_platform_list_directory(allocator, path.bytes, &names);
        r = r == LITRYN_ERROR_OUT_OF_MEMORY ? r : LITRYN_OK;
    }
    const char *name = names.data;
    for (const char *end = names.length ? name + names.length : name; r == LITRYN_OK && name != end;
         name += strlen(name) + 1)
    {
        litryn_spelling_cut(&path, base);
        r = litryn_spelling_add(&path, name);
        r = r == LITRYN_OK ? list_name(&path, from, base, out) : r;
    }
    litryn_vector_destroy(&names);
    litryn_spelling_destroy(&path);
    return r;
}

litryn_result litryn_project_supply(litryn_library_bank *bank, const char *path, const void *bytes,
                                    size_t length, bool asset)
{
    if (!asset)
    {
        return litryn_library_bank_supply(bank, path, bytes, length);
    }
    litryn_publishing_hint problem = LITRYN_PUBLISHING_HINT_NONE;
    if (litryn_font_path_valid((const unsigned char *)path, strlen(path)))
    {
        const litryn_result read = litryn_publication_font_hint(bytes, length, &problem);
        if (read != LITRYN_OK)
        {
            return read;
        }
    }
    return litryn_library_bank_hold_asset(bank, path, bytes, length, problem);
}

#if LITRYN_NATIVE_RASTER
/* The problem a reader's refusal of an image file is: a PDF's and an SVG's refusals are their
 * problems in the readers' order. NONE for a refusal with no problem of its own. */
static litryn_publishing_hint image_problem(litryn_raster_refusal refusal, litryn_result r)
{
    if (refusal.svg != LITRYN_SVG_ADMITTED && refusal.svg <= LITRYN_SVG_BOUND)
    {
        return LITRYN_PUBLISHING_HINT_SVG_STRUCTURE + (refusal.svg - 1);
    }
    if (refusal.pdf != LITRYN_PDF_ADMITTED && refusal.pdf <= LITRYN_PDF_UNSUPPORTED)
    {
        return LITRYN_PUBLISHING_HINT_PDF_STRUCTURE + (refusal.pdf - 1);
    }
    return litryn_publication_image_hint(refusal, r);
}

litryn_result litryn_project_image(litryn_allocator allocator, const void *bytes, size_t length,
                                   litryn_raster_image **out, litryn_publishing_hint *problem)
{
    litryn_raster_refusal why = {.jpeg = LITRYN_JPEG_ADMITTED,
                                 .pdf = LITRYN_PDF_ADMITTED,
                                 .svg = LITRYN_SVG_ADMITTED,
                                 .png = LITRYN_PNG_ADMITTED,
                                 .tiff = LITRYN_TIFF_ADMITTED,
                                 .colour = LITRYN_IMAGE_COLOUR_ADMITTED};
    const litryn_result r = litryn_raster_image_create(
        allocator, bytes, length, litryn_publication_resource_limits(), NULL, out, &why);
    *problem = r == LITRYN_OK ? LITRYN_PUBLISHING_HINT_NONE : image_problem(why, r);
    return r;
}
#endif

void litryn_project_files_init(litryn_project_files *files, litryn_allocator allocator,
                               litryn_library_bank *bank, litryn_project_reader read, void *user)
{
    *files = (litryn_project_files){
        .allocator = allocator, .bank = bank, .read = read, .user = user, .stage = ""};
    litryn_held_names_init(&files->asked, allocator);
}

void litryn_project_files_destroy(litryn_project_files *files)
{
    litryn_held_names_destroy(&files->asked);
}

litryn_result litryn_project_files_supply(litryn_project_files *files,
                                          const litryn_publishing_dependency *missing, size_t count,
                                          bool *more)
{
    *more = false;
    for (size_t i = 0; files->read && missing && i < count; ++i)
    {
        const litryn_publishing_dependency *wanted = missing + i;
        if (wanted->kind != LITRYN_PUBLISHING_DEPENDENCY_MISSING)
        {
            continue;
        }
        files->stage = wanted->asset ? "reading a project file" : "reading a library";
        if (litryn_held_names_find(&files->asked, wanted->path))
        {
            continue;
        }
        litryn_vector bytes = {0};
        litryn_result r = files->read(files->user, wanted, &bytes);
        const bool missing_still = r == LITRYN_ERROR_INVALID_ARGUMENT;
        if (r == LITRYN_OK)
        {
            r = litryn_project_supply(files->bank, wanted->path, bytes.data, bytes.length,
                                      wanted->asset);
        }
        litryn_vector_destroy(&bytes);
        /* One not read for want of memory is asked for again. */
        const char *asked = NULL;
        r = r == LITRYN_OK || missing_still
                ? litryn_held_names_copy(&files->asked, wanted->path, &asked)
                : r;
        if (r != LITRYN_OK)
        {
            return r;
        }
        *more |= !missing_still;
    }
    return LITRYN_OK;
}

litryn_result litryn_project_files_supply_included(litryn_project_files *files,
                                                   const litryn_library_book *book, bool *more)
{
    const litryn_library_unread *unread = book->unread.data;
    bool any = false;
    for (size_t i = 0; i < book->unread.length; ++i)
    {
        bool read = false;
        const litryn_result r = litryn_project_files_supply(files, &unread[i].dependency, 1, &read);
        if (r != LITRYN_OK)
        {
            return r;
        }
        any |= read;
    }
    *more = any;
    return LITRYN_OK;
}

/* One round: the book, then the graph unless the book was refused or has files still to read, then
 * what is missing. */
static litryn_result compose_round(litryn_project_files *files,
                                   const litryn_project_document *document,
                                   litryn_library_book *book, bool *composed,
                                   litryn_publishing_report *graph, bool *more)
{
    files->stage = "composing the included files";
    litryn_library_book_destroy(book);
    litryn_result r = litryn_library_book_compose(
        files->allocator, document->source, document->syntax, document->id, document->lowered,
        files->bank, document->main, document->own, NULL, book, graph);
    *composed = r == LITRYN_OK && graph->outcome == LITRYN_PUBLISHING_READY;
    r = *composed ? litryn_project_files_supply_included(files, book, more) : r;
    if (r == LITRYN_OK && *more)
    {
        return LITRYN_OK;
    }
    if (*composed && r == LITRYN_OK)
    {
        litryn_publishing_report_destroy(graph); /* Its texts: the build writes it anew. */
        const litryn_authored_result *authored = book->authored ? book->authored
                                                 : book->own    ? book->own
                                                                : document->lowered;
        files->stage = "the publication graph";
        r = document->stand_ins
                ? litryn_preview_graph_composing(
                      files->allocator, document->source, document->id, authored, NULL, files->bank,
                      book, document->trusted, document->lua_values, NULL, document->from, graph)
                : litryn_preview_graph(files->allocator, document->source, document->id, authored,
                                       files->bank, book, document->trusted, document->lua_values,
                                       graph);
    }
    if (r != LITRYN_OK || graph->outcome == LITRYN_PUBLISHING_DEPENDENCY)
    {
        return r == LITRYN_OK ? litryn_project_files_supply(files, &graph->dependency, 1, more) : r;
    }
    litryn_publishing_view view = {0};
    if (graph->outcome == LITRYN_PUBLISHING_READY)
    {
        r = litryn_publishing_get(graph->result, &view);
    }
    return r == LITRYN_OK
               ? litryn_project_files_supply(files, view.missing, view.missing_count, more)
               : r;
}

litryn_result litryn_project_files_compose(litryn_project_files *files,
                                           const litryn_project_document *document,
                                           litryn_library_book *book, bool *composed,
                                           litryn_publishing_report *graph)
{
    *graph = (litryn_publishing_report){0};
    for (;;)
    {
        bool more = false;
        const litryn_result r = compose_round(files, document, book, composed, graph, &more);
        if (r == LITRYN_OK && !more)
        {
            return LITRYN_OK;
        }
        litryn_publishing_report_destroy(graph);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
}
