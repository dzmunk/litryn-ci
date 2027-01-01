/* The language service over the session's own text: a request `litryn lsp` answers about an open
 * file (app/language_service.h), answered from what the session has read of it already. */
#include "editor_session_internal.h"
#include "language_service.h"
#include "library.h"

/* The library the session's file is (EDITOR_APP "Library sessions"), as its last book has it, all
 * zero for any other file. */
static litryn_library_view own_library(const litryn_editor_session *s)
{
    const litryn_library_book *book = litryn_live_book(s->live);
    const char *main = NULL;
    const char *own = NULL;
    litryn_live_book_paths(s->live, &main, &own);
    const litryn_library_module *module =
        book && book->library ? litryn_library_bank_find(litryn_live_libraries(s->live), own)
                              : NULL;
    return module ? litryn_library_module_view(module) : (litryn_library_view){0};
}

/* What the session's file names in its declarations, and in a book what the other files do: a
 * library is no part of one. `graph` is that of either, NULL for none, made of `authored`. */
static litryn_result read_written(litryn_editor_session *s, const litryn_library_book *book,
                                  const litryn_authored_result *authored,
                                  const litryn_publishing *graph)
{
    litryn_language_names names = {0};
    const litryn_result r = litryn_language_names_write_book(
        s->allocator, litryn_live_source(s->live), litryn_live_syntax(s->live), book, authored,
        graph, &names);
    if (r != LITRYN_OK)
    {
        litryn_language_names_destroy(&names);
        return r;
    }
    litryn_language_scope_written(&s->names, &names);
    return LITRYN_OK;
}

/* Reads what the file can name: in a library its own names, in any other the document's. One that
 * has no graph now keeps the names it had of one. */
static litryn_result read_names(litryn_editor_session *s)
{
    litryn_authored_source_entry entry;
    litryn_publishing_report report = {0};
    litryn_language_names names;
    litryn_result r = litryn_authored_result_source(litryn_live_authored(s->live), 0, &entry);
    r = r == LITRYN_OK ? litryn_live_publishing(s->live, &report) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_library_view library = own_library(s);
    const litryn_publishing *graph =
        report.outcome == LITRYN_PUBLISHING_READY ? report.result : NULL;
    const bool whole = !litryn_syntax_tree_diagnostic_count(litryn_live_syntax(s->live));
    r = library.source
            ? read_written(s, NULL, library.authored, library.graph)
            : read_written(s, litryn_live_book(s->live), litryn_live_authored(s->live), graph);
    if (r == LITRYN_OK && library.graph)
    {
        r = litryn_language_names_make(s->allocator, library.source, library.source_id,
                                       library.authored, library.graph, &names);
    }
    else if (r == LITRYN_OK && !library.source && graph)
    {
        r = litryn_language_names_make(s->allocator, litryn_live_source(s->live), entry.id,
                                       litryn_live_authored(s->live), graph, &names);
    }
    else
    {
        litryn_publishing_report_destroy(&report);
        return r;
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        litryn_language_scope_read(&s->names, &names, whole);
    }
    return r;
}

static litryn_result names_of(void *user, const litryn_language_scope **out)
{
    litryn_editor_session *s = user;
    const litryn_u64 revision = litryn_live_get(s->live).revision;
    const litryn_library_bank *files = litryn_live_libraries(s->live);
    litryn_result r = LITRYN_OK;
    if (s->names_revision != revision || s->names_files != litryn_library_bank_generation(files))
    {
        s->names_revision = 0;
        r = read_names(s);
        s->names_revision = r == LITRYN_OK ? revision : 0;
        s->names_files = litryn_library_bank_generation(files);
    }
    *out = &s->names;
    return r;
}

/* What `path` begins with after `folder`, once: a file's name, or a folder's with its "/". */
static litryn_result list_path(const char *folder, const char *path, litryn_vector *out)
{
    const size_t within = strlen(folder);
    const char *name = path + within;
    if (strncmp(path, folder, within))
    {
        return LITRYN_OK;
    }
    const size_t part = strcspn(name, "/");
    const size_t length = part + (name[part] == '/');
    const char *known = out->data;
    for (size_t at = 0; name[part] && at < out->length; at += strlen(known + at) + 1)
    {
        if (strlen(known + at) == length && !memcmp(known + at, name, length))
        {
            return LITRYN_OK;
        }
    }
    const litryn_result r = litryn_vector_append(out, name, length);
    return r == LITRYN_OK ? litryn_vector_append(out, "", 1) : r;
}

/* The project's files are those the session was given. */
static litryn_result list_folder(void *user, const char *folder, litryn_vector *out)
{
    const litryn_editor_session *s = user;
    const litryn_library_bank *files = litryn_live_libraries(s->live);
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < litryn_library_bank_count(files); ++i)
    {
        const char *path = NULL;
        const litryn_library_module *module = NULL;
        r = litryn_library_bank_at(files, i, &path, &module);
        r = r == LITRYN_OK ? list_path(folder, path, out) : r;
    }
    for (size_t i = 0; r == LITRYN_OK && i < litryn_library_bank_asset_count(files); ++i)
    {
        r = list_path(folder, litryn_library_bank_asset_at(files, i).path, out);
    }
    return r;
}

static litryn_result own_text(const litryn_editor_session *s, litryn_language_text *out)
{
    litryn_authored_source_entry entry = {0};
    const litryn_authored_result *authored = litryn_live_authored_alone(s->live);
    const litryn_result r = litryn_authored_result_source(authored, 0, &entry);
    *out = (litryn_language_text){.uri = "",
                                  .source = litryn_live_source(s->live),
                                  .syntax = litryn_live_syntax(s->live),
                                  .authored = authored,
                                  .source_id = entry.id};
    return r;
}

/* The session's own text, which is named "", and the book's others, each by its path. */
static litryn_result text_at(void *user, const char *path, litryn_language_text *out)
{
    const litryn_editor_session *s = user;
    const litryn_library_bank *files = litryn_live_libraries(s->live);
    const char *main = NULL;
    const char *own = NULL;
    litryn_live_book_paths(s->live, &main, &own);
    path = path[0] || own_library(s).source ? path : main ? main : "";
    if (!path[0] || (own && !strcmp(path, own)))
    {
        return own_text(s, out);
    }
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && !out->source && i < litryn_library_bank_count(files); ++i)
    {
        const char *at = NULL;
        const litryn_library_module *module = NULL;
        r = litryn_library_bank_at(files, i, &at, &module);
        const litryn_library_view file = r == LITRYN_OK && !strcmp(at, path)
                                             ? litryn_library_module_view(module)
                                             : (litryn_library_view){0};
        *out = file.syntax ? (litryn_language_text){.uri = at,
                                                    .source = file.source,
                                                    .syntax = file.syntax,
                                                    .authored = file.authored,
                                                    .source_id = file.source_id}
                           : *out;
    }
    return r;
}

static litryn_result graph_of(void *user, litryn_language_text *of, const litryn_publishing **out)
{
    litryn_editor_session *s = user;
    const litryn_language_scope *names;
    /* The names are read of it, which is what makes it. */
    const litryn_result r = names_of(s, &names);
    *out = r == LITRYN_OK ? litryn_live_graph(s->live) : NULL;
    return r == LITRYN_OK ? own_text(s, of) : r;
}

/* What a host shows of one of its problems, `asked` by its code and its place, beyond what it was
 * told with it: where the command it is about begins, what the pages show in its place and its
 * note. `null` for one that is no more. */
static litryn_result tell_more(const litryn_editor_session *s, const litryn_json *json,
                               size_t asked, litryn_json_writer *w)
{
    size_t code;
    size_t at;
    litryn_editor_problem problem;
    if (!litryn_json_whole(json, litryn_json_member(json, asked, "code"), &code) ||
        !litryn_json_whole(json, litryn_json_member(json, asked, "at"), &at))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!litryn_editor_session_problems_from(s, litryn_editor_session_problem_at(s, code, at),
                                             &problem, 1))
    {
        return litryn_json_put(w, "null");
    }
    litryn_spelling note;
    litryn_spelling_init(&note, s->allocator);
    const litryn_result r = litryn_editor_session_problem_note(s, &problem, &note);
    (void)litryn_json_put(w, "{\"stands\":%d", (int)problem.stands);
    if (problem.command != SIZE_MAX)
    {
        (void)litryn_json_put(w, ",\"command\":%zu", problem.command);
    }
    if (note.length)
    {
        (void)litryn_json_put(w, ",\"note\":");
        (void)litryn_json_quoted(w, note.bytes);
    }
    (void)litryn_json_put(w, "}");
    litryn_spelling_destroy(&note);
    return r;
}

/* The same of each of `params.problems`, in their order. */
static litryn_result tell_more_of_each(const litryn_editor_session *s, const litryn_json *json,
                                       size_t params, litryn_json_writer *w)
{
    const size_t problems = litryn_json_member(json, params, "problems");
    if (litryn_json_kind_of(json, problems) != LITRYN_JSON_ARRAY)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r = LITRYN_OK;
    const size_t first = litryn_json_first(json, problems);
    (void)litryn_json_put(w, "[");
    for (size_t asked = first; r == LITRYN_OK && asked != LITRYN_JSON_NONE;
         asked = litryn_json_next(json, problems, asked))
    {
        (void)litryn_json_put(w, "%s", asked == first ? "" : ",");
        r = tell_more(s, json, asked, w);
    }
    (void)litryn_json_put(w, "]");
    return r == LITRYN_OK ? w->status : r;
}

/* The answer to a request that was read, about the text as the session has it. */
static litryn_result answer(litryn_editor_session *s, const litryn_json *request,
                            litryn_json_writer *w)
{
    litryn_vector method = {0};
    litryn_language_text own;
    litryn_result r = own_text(s, &own);
    r = r == LITRYN_OK ? litryn_vector_init(&method, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK
            ? litryn_json_text(request, litryn_json_member(request, 0, "method"), &method)
            : r;
    r = r == LITRYN_OK ? litryn_vector_append(&method, "", 1) : r;
    const size_t params = litryn_json_member(request, 0, "params");
    const bool about_problems = r == LITRYN_OK && !strcmp(method.data, "litryn/problems");
    const litryn_language_answer answered =
        r == LITRYN_OK ? litryn_language_method(method.data) : NULL;
    litryn_vector_destroy(&method);
    if (about_problems)
    {
        return tell_more_of_each(s, request, params, w);
    }
    if (r != LITRYN_OK || !answered)
    {
        return r == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    }
    const litryn_language_view view = {
        .allocator = s->allocator,
        .uri = own.uri,
        .source = own.source,
        .syntax = own.syntax,
        .authored = own.authored,
        .source_id = own.source_id,
        .projection = s->projection,
        .client = {.nested = true,
                   .described = true,
                   .linked = true,
                   .marked_offer = true,
                   .marked_name = true},
        .host = {
            .user = s, .names = names_of, .list = list_folder, .text = text_at, .graph = graph_of}};
    return answered(&view, request, params, w);
}

litryn_result litryn_editor_session_language(litryn_editor_session *s, litryn_u64 revision,
                                             const void *request, size_t length, size_t cap,
                                             litryn_vector *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_live_get(s->live).revision != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_json json;
    litryn_vector v = {0};
    litryn_json_writer w = {.out = &v, .limit = cap};
    litryn_result r = litryn_json_read(s->allocator, request, length, &json);
    if (r != LITRYN_OK)
    {
        return r;
    }
    r = litryn_live_frontend_prepare(s->live);
    r = r == LITRYN_OK ? litryn_vector_init(&v, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? answer(s, &json, &w) : r;
    litryn_json_destroy(&json);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&v);
        return r;
    }
    *out = v;
    return LITRYN_OK;
}
