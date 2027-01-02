/* What `litryn lsp` answers about a file, without its messages. */
#ifndef LITRYN_TEST_LANGUAGE_DESK_H
#define LITRYN_TEST_LANGUAGE_DESK_H
#include "file_uri.h"
#include "json.h"
#include "language_service.h"
#include "language_workspace.h"
#include "test.h"

/* A file open in an editor, as `litryn lsp` holds it. */
typedef struct desk
{
    litryn_language_workspace workspace;
    litryn_language_file *file;
    litryn_language_client client;
    litryn_line_unit unit;
} desk;

static inline litryn_language_project *document_of(desk *d)
{
    litryn_language_project *project = NULL;
    bool news = false;
    CHECK(litryn_language_workspace_document(&d->workspace, d->file, &project, &news) == LITRYN_OK);
    return project;
}

static inline litryn_result names_of(void *user, const litryn_language_scope **out)
{
    desk *d = user;
    *out = litryn_language_project_names(document_of(d), d->file);
    return LITRYN_OK;
}

static inline litryn_result list_folder(void *user, const char *folder, litryn_vector *out)
{
    return litryn_language_project_list(document_of(user), folder, out);
}

static inline litryn_result text_at(void *user, const char *path, litryn_language_text *out)
{
    desk *d = user;
    *out = litryn_language_project_text(document_of(d), d->file, path);
    return LITRYN_OK;
}

static inline litryn_result graph_of(void *user, litryn_language_text *of,
                                     const litryn_publishing **out)
{
    *out = litryn_language_project_graph(document_of(user), of);
    return LITRYN_OK;
}

/* The file at `path` of the examples opened with this text, "" for one that is none. */
static inline void sit_down(desk *d, const char *path, const void *text, size_t length)
{
    char uri[4200];
    *d = (desk){.unit = LITRYN_LINE_UTF8,
                .client = {.nested = true, .replaces = true, .described = true}};
    (void)snprintf(uri, sizeof(uri), "%s%s", path[0] ? FILE_URI : "untitled:a", path);
    CHECK(litryn_language_workspace_init(&d->workspace, litryn_allocator_system()) == LITRYN_OK);
    CHECK(litryn_language_workspace_open(&d->workspace, uri, text, length, 1) == LITRYN_OK);
    CHECK(litryn_language_file_named(&d->workspace.files, uri, &d->file) == LITRYN_OK);
}

/* The bytes [start, start + length) of the open file replaced. */
static inline void write_over(desk *d, size_t start, size_t length, const char *bytes, size_t count)
{
    bool made = false;
    const litryn_source_edit edit = {start, length, bytes, count};
    CHECK(litryn_language_workspace_edit(&d->workspace, d->file, &edit, 1, &made) == LITRYN_OK &&
          made);
}

/* What the URI at `node` of an answer names, for the caller to destroy: the path of a file on this
 * machine, or as it is written (false). */
static inline bool file_told(const litryn_json *json, size_t node, litryn_spelling *out)
{
    litryn_vector uri;
    litryn_result r;
    CHECK(litryn_vector_init(&uri, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    CHECK(litryn_json_text(json, node, &uri) == LITRYN_OK);
    CHECK(litryn_vector_append(&uri, "", 1) == LITRYN_OK);
    litryn_spelling_init(out, litryn_allocator_system());
    const bool path = litryn_language_uri_path(uri.data, out, &r);
    CHECK(r == LITRYN_OK && (path || litryn_spelling_add(out, uri.data) == LITRYN_OK));
    litryn_vector_destroy(&uri);
    return path;
}

static inline void stand_up(desk *d)
{
    litryn_language_workspace_destroy(&d->workspace);
}

static inline litryn_language_view view_of(desk *d)
{
    const litryn_language_document *text = &d->file->text;
    return (litryn_language_view){
        .allocator = litryn_allocator_system(),
        .uri = d->file->uri,
        .source = text->source,
        .syntax = text->syntax,
        .authored = text->authored,
        .source_id = LITRYN_LANGUAGE_SOURCE,
        .lines = &text->lines,
        .unit = d->unit,
        .client = d->client,
        .host = {
            .user = d, .names = names_of, .list = list_folder, .text = text_at, .graph = graph_of}};
}

/* The answer to a request with these parameters, read; its text in `body`. */
static inline litryn_json ask_with(desk *d, const char *method, const char *params,
                                   litryn_vector *body)
{
    litryn_json json;
    litryn_json answer;
    const litryn_language_view view = view_of(d);
    CHECK(litryn_json_read(litryn_allocator_system(), params, strlen(params), &json) == LITRYN_OK);
    CHECK(litryn_vector_init(body, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    litryn_json_writer w = {.out = body, .limit = SIZE_MAX};
    CHECK(litryn_language_method(method)(&view, &json, 0, &w) == LITRYN_OK);
    CHECK(litryn_json_read(litryn_allocator_system(), body->data, body->length, &answer) ==
          LITRYN_OK);
    litryn_json_destroy(&json);
    return answer;
}

/* The answer at byte `at`. */
static inline litryn_json ask(desk *d, const char *method, size_t at, litryn_vector *body)
{
    char params[128];
    litryn_line_place place;
    const litryn_language_view view = view_of(d);
    CHECK(litryn_line_index_place(view.lines, view.source, view.unit, at, &place) == LITRYN_OK);
    (void)snprintf(params, sizeof(params), "{\"position\":{\"line\":%zu,\"character\":%zu}}",
                   place.line, place.character);
    return ask_with(d, method, params, body);
}

/* `marked` without its first bar, whose place is returned. */
static inline size_t cut_bar(const char *marked, char *text, size_t capacity)
{
    const size_t at = strcspn(marked, "|");
    CHECK(marked[at] && strlen(marked) <= capacity);
    memcpy(text, marked, at);
    strcpy(text + at, marked + at + 1);
    return at;
}

#endif
