#include "language_files.h"
#include "language_syntax.h"
#include <string.h>

litryn_result litryn_language_files_init(litryn_language_files *files, litryn_allocator allocator)
{
    *files = (litryn_language_files){.allocator = allocator};
    litryn_held_names_init(&files->names, allocator);
    return litryn_vector_init(&files->all, allocator, sizeof(litryn_language_file *),
                              _Alignof(litryn_language_file *));
}

static void file_destroy(litryn_allocator allocator, litryn_language_file *file)
{
    litryn_language_file_close(file);
    litryn_vector_destroy(&file->told);
    litryn_deallocate(allocator, file, sizeof(*file), _Alignof(litryn_language_file));
}

void litryn_language_files_destroy(litryn_language_files *files)
{
    litryn_language_file **all = files->all.data;
    for (size_t i = 0; i < files->all.length; ++i)
    {
        file_destroy(files->allocator, all[i]);
    }
    litryn_vector_destroy(&files->all);
    litryn_held_names_destroy(&files->names);
}

static int hexadecimal(char c)
{
    return c >= '0' && c <= '9'   ? c - '0'
           : c >= 'a' && c <= 'f' ? c - 'a' + 10
           : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                  : -1;
}

/* Whether a path begins with a drive, `c:`, as Windows' do. */
static bool drive(const char *path)
{
    return ((path[0] >= 'a' && path[0] <= 'z') || (path[0] >= 'A' && path[0] <= 'Z')) &&
           path[1] == ':';
}

bool litryn_language_uri_path(const char *uri, litryn_spelling *out, litryn_result *status)
{
    static const char scheme[] = "file://";
    *status = LITRYN_OK;
    if (strncmp(uri, scheme, sizeof(scheme) - 1))
    {
        return false;
    }
    const size_t from = out->length;
    const char *at = uri + sizeof(scheme) - 1;
    /* A host's name stands before the path, as Windows spells a shared folder. */
    *status = *at != '/' ? litryn_spelling_add(out, "//") : LITRYN_OK;
    for (; *at && *at != '?' && *at != '#' && *status == LITRYN_OK; ++at)
    {
        const int high = *at == '%' ? hexadecimal(at[1]) : -1;
        const int low = high >= 0 ? hexadecimal(at[2]) : -1;
        const char byte = low >= 0 ? (char)(high * 16 + low) : *at;
        at += low >= 0 ? 2 : 0;
        *status = byte ? litryn_spelling_append(out, &byte, 1) : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char *path = out->bytes + from;
    if (*status == LITRYN_OK && path[0] == '/' && drive(path + 1))
    {
        memmove(path, path + 1, strlen(path));
        litryn_spelling_cut(out, out->length - 1);
    }
    return *status == LITRYN_OK;
}

/* The URI of the file at `path`. */
static litryn_result put_uri(litryn_spelling *out, const char *path)
{
    static const char digits[] = "0123456789ABCDEF";
    litryn_result r = litryn_spelling_add(out, drive(path)               ? "file:///"
                                               : !strncmp(path, "//", 2) ? "file:"
                                                                         : "file://");
    for (; *path && r == LITRYN_OK; ++path)
    {
        const unsigned char c = (unsigned char)*path;
        const bool plain = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
                           (c >= 'a' && c <= 'z') || strchr("-._~/", c);
        const char escaped[3] = {'%', digits[c >> 4], digits[c & 15]};
        r = litryn_spelling_append(out, plain ? path : escaped, plain ? 1 : 3);
    }
    return r;
}

/* The file whose path, or with none whose URI, is that; NULL for none. */
static litryn_language_file *find(const litryn_language_files *files, const char *path,
                                  const char *uri)
{
    litryn_language_file *const *all = files->all.data;
    for (size_t i = 0; i < files->all.length; ++i)
    {
        if (path[0] ? !strcmp(all[i]->path, path) : !strcmp(all[i]->uri, uri))
        {
            return all[i];
        }
    }
    return NULL;
}

static litryn_result add(litryn_language_files *files, const char *path, const char *uri,
                         litryn_language_file **out)
{
    void *memory = NULL;
    litryn_result r = litryn_allocate(files->allocator, sizeof(litryn_language_file),
                                      _Alignof(litryn_language_file), &memory);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_language_file *file = memory;
    *file = (litryn_language_file){0};
    r = litryn_vector_init(&file->told, files->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_held_names_copy(&files->names, path, &file->path) : r;
    r = r == LITRYN_OK ? litryn_held_names_copy(&files->names, uri, &file->uri) : r;
    r = r == LITRYN_OK ? litryn_vector_append(&files->all, &file, 1) : r;
    if (r != LITRYN_OK)
    {
        file_destroy(files->allocator, file);
        return r;
    }
    *out = file;
    return LITRYN_OK;
}

litryn_result litryn_language_file_named(litryn_language_files *files, const char *uri,
                                         litryn_language_file **out)
{
    litryn_spelling path;
    litryn_spelling_init(&path, files->allocator);
    litryn_result r;
    if (!litryn_language_uri_path(uri, &path, &r) && r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        litryn_spelling_cut(&path, 0); /* No path holds a zero byte: a text that is no file. */
        r = LITRYN_OK;
    }
    if (r == LITRYN_OK)
    {
        *out = find(files, path.bytes, uri);
        r = *out ? r : add(files, path.bytes, uri, out);
    }
    litryn_spelling_destroy(&path);
    return r;
}

litryn_result litryn_language_file_at(litryn_language_files *files, const char *path,
                                      litryn_language_file **out)
{
    *out = find(files, path, "");
    if (*out)
    {
        return LITRYN_OK;
    }
    litryn_spelling uri;
    litryn_spelling_init(&uri, files->allocator);
    litryn_result r = put_uri(&uri, path);
    r = r == LITRYN_OK ? add(files, path, uri.bytes, out) : r;
    litryn_spelling_destroy(&uri);
    return r;
}

/* One visit of a call's bytes, into a mark of them (litryn_source_visit_fn; FNV-1a). */
static litryn_result mark_bytes(void *user, const unsigned char *bytes, size_t length)
{
    litryn_u64 *mark = user;
    for (size_t i = 0; i < length; ++i)
    {
        *mark = (*mark ^ bytes[i]) * UINT64_C(1099511628211);
    }
    return LITRYN_OK;
}

/* What the text says of the document it is part of. */
static void read_naming(litryn_language_file *file)
{
    const litryn_source *source = file->text.source;
    const litryn_syntax_tree *syntax = file->text.syntax;
    if (!syntax)
    {
        return; /* No memory for it: as it was. */
    }
    file->whole = file->names_files = false;
    file->naming = UINT64_C(14695981039346656037);
    litryn_language_calls calls = litryn_language_calls_in(syntax, litryn_syntax_tree_root(syntax));
    for (litryn_language_call call; litryn_language_next_call(&calls, &call);)
    {
        const bool names = litryn_language_spells(source, call.name, "include") ||
                           litryn_language_spells(source, call.name, "use");
        const bool whole = !names && litryn_language_spells(source, call.name, "document");
        const litryn_language_bytes said = names ? call.whole : call.name;
        file->whole |= whole;
        file->names_files |= names;
        if (names || whole)
        {
            (void)litryn_source_visit(source, litryn_source_revision(source), said.start,
                                      said.length, mark_bytes, &file->naming);
        }
    }
}

litryn_result litryn_language_file_open(litryn_language_files *files, litryn_language_file *file,
                                        const char *uri, const void *bytes, size_t length)
{
    litryn_language_file_close(file);
    litryn_result r = litryn_held_names_copy(&files->names, uri, &file->uri);
    r = r == LITRYN_OK ? litryn_language_document_open(files->allocator, bytes, length, &file->text)
                       : r;
    file->open = r == LITRYN_OK;
    if (file->open)
    {
        read_naming(file);
    }
    return r;
}

litryn_result litryn_language_file_edit(litryn_language_file *file, const litryn_source_edit *edits,
                                        size_t count, bool *made)
{
    const litryn_result r = litryn_language_document_edit(&file->text, edits, count, made);
    if (*made)
    {
        read_naming(file);
    }
    return r;
}

void litryn_language_file_close(litryn_language_file *file)
{
    if (file->open)
    {
        litryn_language_document_close(&file->text);
    }
    file->open = false;
    file->main = NULL;
}
