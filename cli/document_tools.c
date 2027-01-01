#include "document_tools.h"
#include "language_document.h"
#include "language_service.h"
#include "library.h"
#include "lookup.h"
#include "project_files.h"
#include "utf8.h"
#include <string.h>

/* Read through no final link. Do not lose the old revision on a failed refresh or advance it
 * merely because a file was touched. */
bool litryn_tool_refresh(litryn_tool_document *d)
{
    litryn_platform_status before;
    litryn_platform_status read;
    litryn_vector bytes = {0};
    if (!litryn_platform_link_status(d->path, &before) || before.kind != LITRYN_PLATFORM_REGULAR ||
        litryn_platform_read_file(d->allocator, d->path, SIZE_MAX, &bytes, &read) != LITRYN_OK)
    {
        return false;
    }
    const bool changed = !d->revision || bytes.length != d->bytes.length ||
                         (bytes.length && memcmp(bytes.data, d->bytes.data, bytes.length));
    const bool ok =
        litryn_platform_same_status(&before, &read) && (!changed || d->revision < SIZE_MAX);
    if (ok)
    {
        d->status = read;
    }
    if (ok && changed)
    {
        if (d->pending.trial && d->pending.revision == d->revision)
        {
            d->pending.original = d->bytes;
        }
        else
        {
            litryn_vector_destroy(&d->bytes);
        }
        d->bytes = bytes;
        ++d->revision;
    }
    else
    {
        litryn_vector_destroy(&bytes);
    }
    return ok;
}

bool litryn_tool_open(litryn_tool_document *d, const char *path, litryn_allocator allocator,
                      bool evaluate)
{
    *d = (litryn_tool_document){.allocator = allocator, .path = path};
    const char *extension = strrchr(path, '.');
    if ((extension && !strcmp(extension, ".litryn-project")) || !litryn_tool_refresh(d) ||
        !litryn_compile_scope_open(&d->scope, allocator, evaluate))
    {
        litryn_tool_close(d);
        return false;
    }
    litryn_tool_baseline(d);
    return true;
}

void litryn_tool_close(litryn_tool_document *d)
{
    litryn_proposal_destroy(&d->pending);
    litryn_vector_destroy(&d->pages);
    litryn_compile_scope_close(&d->scope);
    litryn_vector_destroy(&d->bytes);
    *d = (litryn_tool_document){0};
}

static bool word(const litryn_json *json, size_t at, litryn_vector *out)
{
    return litryn_json_text(json, at, out) == LITRYN_OK && out->length &&
           !memchr(out->data, 0, out->length) && litryn_vector_append(out, "", 1) == LITRYN_OK;
}

bool litryn_tool_lookup(litryn_tool_document *d, const litryn_json *json, size_t args,
                        litryn_json_writer *w)
{
    const size_t command = litryn_json_member(json, args, "name");
    const size_t field = litryn_json_member(json, args, "option");
    litryn_vector name = {0};
    litryn_vector option = {0};
    bool found = false;
    if (litryn_vector_init(&name, d->allocator, 1, 1) == LITRYN_OK &&
        litryn_vector_init(&option, d->allocator, 1, 1) == LITRYN_OK &&
        (command == LITRYN_JSON_NONE || word(json, command, &name)) &&
        (field == LITRYN_JSON_NONE || word(json, field, &option)))
    {
        found = litryn_lookup(w, name.data, option.data);
    }
    else
    {
        litryn_json_put(w, "Give the command name and optionally an option name.");
    }
    litryn_vector_destroy(&name);
    litryn_vector_destroy(&option);
    return found;
}

/* An included file, whose title may be the document's; no other file is read for an outline. */
static litryn_result included_read(void *user, const litryn_publishing_dependency *wanted,
                                   litryn_vector *out)
{
    const litryn_tool_document *d = user;
    if (!wanted->include)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_project_file file;
    const litryn_result r = litryn_project_file_read(d->allocator, litryn_project_root_of(d->path),
                                                     wanted->path, &file);
    if (r == LITRYN_OK)
    {
        *out = file.bytes;
        file.bytes = (litryn_vector){0};
    }
    litryn_project_file_release(&file);
    return r;
}

/* Whether a file the document includes supplies its title; `*known` is false where one of them
 * cannot be read or composed. */
static litryn_result included_title(litryn_tool_document *d, const litryn_language_document *doc,
                                    bool *has_title, bool *known)
{
    litryn_library_bank *bank = NULL;
    litryn_library_book book = {0};
    litryn_project_files files;
    litryn_result r = litryn_library_bank_create(d->allocator, &bank);
    litryn_project_files_init(&files, d->allocator, bank, included_read, d);
    for (bool more = true; r == LITRYN_OK && more;)
    {
        litryn_publishing_report report = {0};
        litryn_library_book_destroy(&book);
        r = litryn_library_book_compose(d->allocator, doc->source, doc->syntax,
                                        LITRYN_LANGUAGE_SOURCE, doc->authored, bank, NULL, NULL,
                                        NULL, &book, &report);
        *known = r == LITRYN_OK && report.outcome == LITRYN_PUBLISHING_READY;
        more = false;
        if (r == LITRYN_OK && report.outcome == LITRYN_PUBLISHING_DEPENDENCY)
        {
            r = litryn_project_files_supply(&files, &report.dependency, 1, &more);
        }
        litryn_publishing_report_destroy(&report);
    }
    for (size_t i = 0; r == LITRYN_OK && *known && !*has_title && i < book.count; ++i)
    {
        const litryn_library_view file = litryn_library_module_view(book.files[i].module);
        const litryn_language_view view = {.allocator = d->allocator,
                                           .source = file.source,
                                           .syntax = file.syntax,
                                           .authored = file.authored,
                                           .source_id = file.source_id};
        r = book.files[i].used ? LITRYN_OK : litryn_language_titled(&view, has_title);
    }
    litryn_library_book_destroy(&book);
    litryn_project_files_destroy(&files);
    litryn_library_bank_destroy(bank);
    return r;
}

bool litryn_tool_outline(litryn_tool_document *d, const litryn_json *json, size_t args,
                         litryn_json_writer *w)
{
    (void)json;
    (void)args;
    litryn_language_document doc;
    if (litryn_language_document_open(d->allocator, d->bytes.data, d->bytes.length, &doc) !=
        LITRYN_OK)
    {
        litryn_json_put(w, "The document could not be opened for its outline.");
        return false;
    }
    const litryn_language_view view = {.allocator = d->allocator,
                                       .source = doc.source,
                                       .syntax = doc.syntax,
                                       .authored = doc.authored,
                                       .source_id = LITRYN_LANGUAGE_SOURCE,
                                       .lines = &doc.lines,
                                       .unit = LITRYN_LINE_UTF8};
    litryn_json_put(w, "{\"revision\":%zu,\"bytes\":%zu,\"sections\":", d->revision,
                    d->bytes.length);
    bool has_title = false;
    bool known = true;
    litryn_result r = litryn_language_sections(&view, w, &has_title);
    r = r == LITRYN_OK && !has_title ? included_title(d, &doc, &has_title, &known) : r;
    w->status = r;
    litryn_json_put(w, ",\"hasTitle\":%s", !known ? "null" : has_title ? "true" : "false");
    if (known && !has_title && d->bytes.length)
    {
        litryn_json_put(w, ",\"note\":\"This document has no title. Tell the writer and leave it "
                           "untitled when editing.\"");
    }
    litryn_json_put(w, "}");
    litryn_language_document_close(&doc);
    return w->status == LITRYN_OK;
}

bool litryn_tool_read(litryn_tool_document *d, const litryn_json *json, size_t args,
                      litryn_json_writer *w)
{
    size_t start = 0;
    size_t end = d->bytes.length;
    size_t revision = d->revision;
    const size_t from = litryn_json_member(json, args, "start");
    const size_t to = litryn_json_member(json, args, "end");
    const size_t at = litryn_json_member(json, args, "revision");
    if (at != LITRYN_JSON_NONE &&
        (!litryn_json_whole(json, at, &revision) || revision != d->revision))
    {
        litryn_json_put(w, "The revision changed. Read the outline again.");
        return false;
    }
    if ((from != LITRYN_JSON_NONE && !litryn_json_whole(json, from, &start)) ||
        (to != LITRYN_JSON_NONE && !litryn_json_whole(json, to, &end)) || start > end ||
        end > d->bytes.length)
    {
        litryn_json_put(w, "Give an ordered byte range within 0..%zu.", d->bytes.length);
        return false;
    }
    const unsigned char *bytes = d->bytes.data;
    /* A page of source is bounded in Unicode scalars. The next request still uses the
     * document's own byte coordinates and original revision. */
    size_t cursor = start;
    for (size_t count = 0; cursor < end && count < 20000; ++count)
    {
        const size_t n = litryn_utf8_scalar_at(bytes + cursor, end - cursor);
        if (!n)
        {
            litryn_json_put(w, "This range splits a character or contains malformed UTF-8.");
            return false;
        }
        cursor += n;
    }
    if ((start < d->bytes.length && (bytes[start] & 0xc0u) == 0x80u) ||
        (end < d->bytes.length && (bytes[end] & 0xc0u) == 0x80u))
    {
        litryn_json_put(w, "This range splits a character or contains malformed UTF-8.");
        return false;
    }
    const size_t length = cursor - start;
    litryn_json_put(w, "{\"revision\":%zu,\"start\":%zu,\"end\":%zu,\"text\":", d->revision, start,
                    cursor);
    litryn_json_string(w, length ? bytes + start : (const unsigned char *)"", length);
    if (cursor < end)
    {
        litryn_json_put(w, ",\"next\":{\"revision\":%zu,\"start\":%zu,\"end\":%zu}", d->revision,
                        cursor, end);
    }
    litryn_json_put(w, "}");
    return w->status == LITRYN_OK;
}
