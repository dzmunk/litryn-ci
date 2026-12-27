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

/* Whether every part of `path` before its last is a folder and the last a regular file, none a
 * link, from the segment at `from` on: *status is the last one looked at. */
static bool plain_way(char *path, size_t from, litryn_platform_status *status)
{
    char *segment = path + from;
    for (;;)
    {
        char *end = strchr(segment, '/');
        if (end)
        {
            *end = 0;
        }
        const bool plain =
            litryn_platform_link_status(path, status) &&
            status->kind == (end ? LITRYN_PLATFORM_DIRECTORY : LITRYN_PLATFORM_REGULAR);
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
    r = plain_way(out->path.bytes, from, &out->status)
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
    for (size_t i = 0; files->read && i < count; ++i)
    {
        const litryn_publishing_dependency *wanted = missing + i;
        if (wanted->kind != LITRYN_PUBLISHING_DEPENDENCY_MISSING)
        {
            continue;
        }
        files->stage = wanted->asset ? "reading a project file" : "reading a library";
        const size_t asked = files->asked.count;
        const char *path = NULL;
        litryn_result r = litryn_held_names_copy(&files->asked, wanted->path, &path);
        if (r == LITRYN_OK && files->asked.count == asked)
        {
            continue;
        }
        litryn_vector bytes = {0};
        r = r == LITRYN_OK ? files->read(files->user, wanted, &bytes) : r;
        if (r == LITRYN_ERROR_INVALID_ARGUMENT)
        {
            continue; /* It stays missing. */
        }
        if (r == LITRYN_OK)
        {
            r = litryn_project_supply(files->bank, path, bytes.data, bytes.length, wanted->asset);
        }
        litryn_vector_destroy(&bytes);
        if (r != LITRYN_OK)
        {
            return r;
        }
        *more = true;
    }
    return LITRYN_OK;
}

/* One round: the book, then the graph unless the book was refused, then what is missing. */
static litryn_result compose_round(litryn_project_files *files,
                                   const litryn_project_document *document,
                                   litryn_library_book *book, bool *composed,
                                   litryn_publishing_report *graph, bool *more)
{
    files->stage = "composing the included files";
    litryn_library_book_destroy(book);
    litryn_result r = litryn_library_book_compose(files->allocator, document->source,
                                                  document->syntax, document->id, document->lowered,
                                                  files->bank, NULL, NULL, book, graph);
    *composed = r == LITRYN_OK && graph->outcome == LITRYN_PUBLISHING_READY;
    if (*composed)
    {
        litryn_publishing_report_destroy(graph); /* Its texts: the build writes it anew. */
        files->stage = "the publication graph";
        r = litryn_preview_graph(files->allocator, document->source, document->id,
                                 book->authored ? book->authored : document->lowered, files->bank,
                                 document->trusted, document->lua_values, graph);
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
